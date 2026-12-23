/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// Run back on foot (DungeonLeadKernels.h, "Run back on foot"): a dead bot of the party is brought
// back in place by a resurrecter of the party when one can, otherwise it releases, walks as a ghost
// from the graveyard to the dungeon's portal and steps in (the instance revives a ghost whose
// corpse lies inside), then walks to the party. A living straggler gets the same walk order to the
// leader. A teleport is only the fallback of a walk that failed within its bound, and every one
// writes a member_teleport event with its reason. A real player is never released, walked or moved.

#include "DungeonRunBack.h"

#include "DungeonDrownGuard.h"
#include "DungeonDryGroundLive.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonPartyState.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "Log.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "SpellHistory.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "GridDefines.h"
#include "Map.h"
#include "MapCollisionData.h"
#include "MapDefines.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

using DungeonLeadKernel::GhostFallback;
using DungeonLeadKernel::RunBackPhase;
using DungeonLeadKernel::WalkFallback;

namespace
{
    // Resurrection spells usable out of combat, every rank (a bot knows the ranks of its level).
    constexpr uint32 kResurrectionSpells[] = {
        2006,  2010,  10880, 10881, 20770, 25435, 48171,  // Resurrection (priest)
        7328,  10322, 10324, 20772, 20773, 48949, 48950,  // Redemption (paladin)
        2008,  20609, 20610, 20776, 20777, 25590, 49277,  // Ancestral Spirit (shaman)
    };
    // What a real player can bring a dead bot back with: the same spells and the druid's Rebirth (every rank). A bot's
    // list stays the list above, so that bots alone behave as they always did.
    constexpr uint32 kPlayerRebirthSpells[] = {20484, 20739, 20742, 20747, 20748, 26994, 48477};
    // Retries of a release or of a teleport that did not happen, at most this often.
    constexpr uint32 kRetryMs = 5000;
    // A leg toward a target the search could not reach: this far along the straight line.
    constexpr float kLegAheadYd = 50.0f;
    // Marks a short leg / a leg over the ground in the `path_type` diagnostics.
    constexpr uint32 kAheadLegFlag = 0x10000;
    constexpr uint32 kGroundLegFlag = 0x20000;
    constexpr uint32 kOwnPathFlag = 0x40000;

    // Whether a path search can start where `u` stands: a one-yard probe from it (diagnostics).
    uint32 ProbeType(Unit* u)
    {
        PathGenerator probe(u);
        probe.CalculatePath(u->GetPositionX() + 1.0f, u->GetPositionY(), u->GetPositionZ());
        return uint32(probe.GetPathType());
    }

    bool CanResurrect(Player* p)
    {
        for (uint32 id : kResurrectionSpells)
            if (p->HasSpell(id))
                return true;
        return false;
    }

    // A real player who knows a resurrection spell that is off cooldown (the spell history says).
    bool PlayerCanResurrectNow(Player* p)
    {
        auto const usable = [p](uint32 id) { return p->HasSpell(id) && !p->GetSpellHistory()->HasCooldown(id); };
        for (uint32 id : kResurrectionSpells)
            if (usable(id))
                return true;
        for (uint32 id : kPlayerRebirthSpells)
            if (usable(id))
                return true;
        return false;
    }

    bool IsSessionBot(Player* p)
    {
        return p && DungeonLead::IsBotActor(p);
    }

    // The gate the bots' own AI reads (their dead-state and follow multiplier). It is written here,
    // on the world thread, and read from the bot's map thread - a copy under a lock, never the
    // leader's session state itself. A gate not refreshed for kGateStaleMs belongs to no session.
    constexpr uint32 kGateStaleMs = 10000;
    std::mutex g_gateMtx;
    std::unordered_map<uint64, std::pair<DungeonLead::RunBackGate, uint32>> g_gates;

    void PublishGate(uint64 key, DungeonLead::RunBackGate const& gate, uint32 now)
    {
        std::lock_guard<std::mutex> lock(g_gateMtx);
        g_gates[key] = {gate, now};
        static uint32 lastPrune = 0;
        if (!lastPrune || getMSTimeDiff(lastPrune, now) > 60000)
        {
            lastPrune = now;
            for (auto it = g_gates.begin(); it != g_gates.end();)
                if (getMSTimeDiff(it->second.second, now) > kGateStaleMs)
                    it = g_gates.erase(it);
                else
                    ++it;
        }
    }

    // The members in the air on the authored jump: when they were sent and where the landing is. Read from the bots'
    // own threads (their multipliers); an entry ends at the landing, at the member's death and at the flight's bound
    // (DungeonLeadKernel::JumpFlightLive), whoever asks - or is purged here after the bound.
    std::mutex g_flightMtx;
    std::unordered_map<uint64, std::pair<uint32, float>> g_flights;
    std::atomic<uint32> g_flightCount{0};

    struct Portal
    {
        float x = 0.f, y = 0.f, z = 0.f;
        float reach = DungeonLeadKernel::kPortalReachYd;
    };

    // The dungeon's portals on one outdoor map: the area triggers that teleport into the instance
    // map, by the map they stand on. Built once per (instance map, outdoor map), on the world thread.
    std::vector<Portal> const& PortalsOn(uint32 instanceMap, uint32 onMap)
    {
        static std::map<std::pair<uint32, uint32>, std::vector<Portal>> cache;
        auto const key = std::make_pair(instanceMap, onMap);
        auto it = cache.find(key);
        if (it != cache.end())
            return it->second;
        std::vector<Portal> out;
        for (uint32 id = 1; id < 20000; ++id)
        {
            AreaTriggerTeleport const* t = sObjectMgr->GetAreaTriggerTeleport(id);
            if (!t || t->target_mapId != instanceMap)
                continue;
            AreaTrigger const* at = sObjectMgr->GetAreaTrigger(id);
            if (!at || at->map != onMap)
                continue;
            Portal p;
            p.x = at->x;
            p.y = at->y;
            p.z = at->z;
            float const size = at->radius > 0.f ? at->radius : std::max(at->length, at->width) / 2.f;
            p.reach = DungeonLeadKernel::kPortalReachYd + std::max(0.f, size);
            out.push_back(p);
        }
        return cache.emplace(key, std::move(out)).first->second;
    }

    Portal const* NearestPortal(uint32 instanceMap, Player* ghost)
    {
        Portal const* best = nullptr;
        float bestDist = 0.f;
        for (Portal const& p : PortalsOn(instanceMap, ghost->GetMapId()))
        {
            float const d = ghost->GetExactDist(p.x, p.y, p.z);
            if (!best || d < bestDist)
            {
                best = &p;
                bestDist = d;
            }
        }
        return best;
    }

    // The run back's own path search on the map's navmesh. The core's search for bots leaves out
    // steep ground (and lava), so some ways a player walks - down into a cleft, into a mine - do not
    // exist for a bot; a party member walking back may use them: steep ground for everyone, lava
    // and slime for a ghost only (a ghost takes no damage). Coordinates in Detour order (y, z, x).
    // Fills `out` with the corner points of the way (to the target, or as far as it goes); false =
    // no polygon at either end or no way at all. `reached`: the way ends at the target's polygon.
    constexpr int kMaxPolys = 1024;
    // The map's shared query searches at most 1024 nodes - too few for a long way down a mine or a
    // cleft, which then ends at the nearest point above. The run back keeps its own query with a
    // larger node pool for the outdoor maps (world thread only); their navmesh lives as long as the
    // server. Inside an instance - small, and unloaded with the instance - the map's query is used.
    constexpr int kOwnQueryNodes = 16384;
    dtNavMeshQuery const* OwnQuery(dtNavMesh const* mesh)
    {
        static std::map<dtNavMesh const*, dtNavMeshQuery*> queries;
        auto it = queries.find(mesh);
        if (it != queries.end())
            return it->second;
        dtNavMeshQuery* q = dtAllocNavMeshQuery();
        if (q && dtStatusFailed(q->init(mesh, kOwnQueryNodes)))
        {
            dtFreeNavMeshQuery(q);
            q = nullptr;
        }
        queries[mesh] = q;
        return q;
    }
    constexpr int kMaxCorners = 256;
    constexpr float kLegStepYd = 4.0f;
    constexpr float kMaxLegYd = 200.0f;
    constexpr size_t kMaxLegPoints = 74;
    bool OwnPath(Player* walker, float x, float y, float z, bool ghost, Movement::PointsArray& out, bool& reached)
    {
        Map* map = walker->GetMap();
        if (!map)
            return false;
        MMapData& mmap = map->GetMapCollisionData().GetMMapData();
        dtNavMesh const* mesh = mmap.GetNavMesh();
        dtNavMeshQuery const* query = !mesh ? nullptr : map->Instanceable() ? mmap.GetNavMeshQuery() : OwnQuery(mesh);
        if (!mesh || !query)
            return false;
        dtQueryFilter filter;
        uint16 include = NAV_GROUND | NAV_GROUND_STEEP | NAV_WATER;
        if (ghost)
            include |= NAV_MAGMA | NAV_SLIME;
        filter.setIncludeFlags(include);
        filter.setExcludeFlags(ghost ? 0 : (NAV_MAGMA | NAV_SLIME));

        float const start[3] = {walker->GetPositionY(), walker->GetPositionZ(), walker->GetPositionX()};
        float const end[3] = {y, z, x};
        float const nearExt[3] = {3.0f, 5.0f, 3.0f};
        float const farExt[3] = {10.0f, 20.0f, 10.0f};
        dtPolyRef startRef = 0, endRef = 0;
        float startPt[3], endPt[3];
        query->findNearestPoly(start, nearExt, &filter, &startRef, startPt);
        if (!startRef)
            query->findNearestPoly(start, farExt, &filter, &startRef, startPt);
        query->findNearestPoly(end, nearExt, &filter, &endRef, endPt);
        if (!endRef)
            query->findNearestPoly(end, farExt, &filter, &endRef, endPt);
        if (!startRef || !endRef)
            return false;

        dtPolyRef polys[kMaxPolys];
        int polyCount = 0;
        if (dtStatusFailed(query->findPath(startRef, endRef, startPt, endPt, &filter, polys, &polyCount, kMaxPolys)) ||
            polyCount <= 0)
            return false;
        reached = polys[polyCount - 1] == endRef;
        float target[3] = {endPt[0], endPt[1], endPt[2]};
        if (!reached && dtStatusFailed(query->closestPointOnPoly(polys[polyCount - 1], endPt, target, nullptr)))
            return false;

        float corners[kMaxCorners * 3];
        int cornerCount = 0;
        if (dtStatusFailed(query->findStraightPath(startPt, target, polys, polyCount, corners, nullptr, nullptr,
                                                   &cornerCount, kMaxCorners)) ||
            cornerCount < 2)
            return false;
        // Corners can be far apart outside: walk between them in short steps with each point's height
        // from the navmesh polygon under it, so a leg neither cuts through a hill nor floats; and keep
        // a leg short enough for the movement packets (kMaxLegYd, kMaxLegPoints).
        out.clear();
        G3D::Vector3 prev(walker->GetPositionX(), walker->GetPositionY(), walker->GetPositionZ());
        out.push_back(prev);
        float legLength = 0.f;
        for (int i = 1; i < cornerCount && out.size() < kMaxLegPoints && legLength < kMaxLegYd; ++i)
        {
            G3D::Vector3 const corner(corners[i * 3 + 2], corners[i * 3 + 0], corners[i * 3 + 1]);
            float const segment = (corner - prev).length();
            int const steps = std::max(1, int(std::ceil(segment / kLegStepYd)));
            for (int s = 1; s <= steps && out.size() < kMaxLegPoints && legLength < kMaxLegYd; ++s)
            {
                G3D::Vector3 p = prev + (corner - prev) * (float(s) / steps);
                float const pt[3] = {p.y, p.z, p.x};
                dtPolyRef ref = 0;
                float onPoly[3];
                float h = 0.f;
                if (dtStatusSucceed(query->findNearestPoly(pt, nearExt, &filter, &ref, onPoly)) && ref &&
                    dtStatusSucceed(query->getPolyHeight(ref, onPoly, &h)))
                    p.z = h;
                legLength += (p - out.back()).length();
                out.push_back(p);
            }
            prev = corner;
        }
        if (out.size() < kMaxLegPoints && legLength < kMaxLegYd)
            return true;
        reached = false;  // the leg was cut: the next one goes on from its end
        return true;
    }

    // A navmesh tile of an outdoor map loaded for a walk, at most once per kTileRetryMs (loading reads
    // the tile file; a grid that unloads later may take its tile with it), and at most
    // kTilesPerPass tile files per guard pass - the rest follow on the next passes. A tile loaded for
    // a grid that never loads stays in memory (a few tiles per dungeon portal's surroundings).
    constexpr uint32 kTileRetryMs = 5 * MINUTE * IN_MILLISECONDS;
    constexpr uint32 kTilesPerPass = 4;
    uint32 g_tileBudget = kTilesPerPass;
    void EnsureTile(Map* map, uint32 gx, uint32 gy)
    {
        static std::map<uint64, uint32> loaded;
        uint64 const key = (uint64(map->GetId()) << 16) | (gx << 8) | gy;
        uint32 const now = getMSTime();
        auto it = loaded.find(key);
        if ((it != loaded.end() && getMSTimeDiff(it->second, now) < kTileRetryMs) || !g_tileBudget)
            return;
        --g_tileBudget;
        loaded[key] = now;
        map->GetMapCollisionData().LoadMMapTile(gx, gy);
    }

    // One leg of a walk along the navmesh: the computed points, not a straight line. A long way
    // comes back as a partial path; the next leg starts when this one ends. False = no path at all.
    // Outside a dungeon only the navmesh tiles of loaded grids exist: the tiles between the walker
    // and its target are loaded first (EnsureTile, a few per pass), or the search ends at the point
    // nearest the target as the crow flies.
    bool WalkLeg(Player* walker, float x, float y, float z, DungeonRunBackEntry& e)
    {
        Map* map = walker->GetMap();
        if (map && !map->Instanceable())
        {
            // Every navmesh tile between the walker and its target (and one around): a search
            // through tiles that are not loaded ends at the point nearest the target as the crow
            // flies - on a hill above a cave mouth - instead of finding the way in.
            GridCoord const a = Acore::ComputeGridCoord(walker->GetPositionX(), walker->GetPositionY());
            GridCoord const b = Acore::ComputeGridCoord(x, y);
            uint32 const x0 = std::min(a.x_coord, b.x_coord), x1 = std::max(a.x_coord, b.x_coord);
            uint32 const y0 = std::min(a.y_coord, b.y_coord), y1 = std::max(a.y_coord, b.y_coord);
            for (uint32 gx = x0 ? x0 - 1 : 0; gx <= std::min(x1 + 1, uint32(MAX_NUMBER_OF_GRIDS - 1)); ++gx)
                for (uint32 gy = y0 ? y0 - 1 : 0; gy <= std::min(y1 + 1, uint32(MAX_NUMBER_OF_GRIDS - 1)); ++gy)
                    EnsureTile(map, gx, gy);
        }
        // The run back's own search first (steep ground included); the core's search below is the
        // fallback when it finds nothing.
        {
            Movement::PointsArray own;
            bool reached = false;
            if (OwnPath(walker, x, y, z, walker->HasPlayerFlag(PLAYER_FLAGS_GHOST), own, reached))
            {
                G3D::Vector3 const& last = own.back();
                if (walker->GetExactDist(last.x, last.y, last.z) >= 1.5f)
                {
                    e.lastPathType = reached ? kOwnPathFlag : (kOwnPathFlag | PATHFIND_INCOMPLETE);
                    ++e.legs;
                    walker->GetMotionMaster()->Clear();
                    walker->GetMotionMaster()->MoveSplinePath(&own);
                    return true;
                }
            }
        }
        PathGenerator path(walker);
        path.CalculatePath(x, y, z);
        // No polygon at a far target (a tile not loaded, or a target just off the mesh): walk toward
        // it in a shorter leg - a point on the ground kLegAheadYd along the straight line.
        float const dist = walker->GetExactDist(x, y, z);
        if ((path.GetPathType() & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH)) && dist > kLegAheadYd && map)
        {
            float const t = kLegAheadYd / dist;
            float const ax = walker->GetPositionX() + (x - walker->GetPositionX()) * t;
            float const ay = walker->GetPositionY() + (y - walker->GetPositionY()) * t;
            float const az = map->GetHeight(walker->GetPhaseMask(), ax, ay, std::max(walker->GetPositionZ(), z) + 30.f);
            if (!map->Instanceable())
            {
                GridCoord const agc = Acore::ComputeGridCoord(ax, ay);
                EnsureTile(map, agc.x_coord, agc.y_coord);
            }
            if (az > INVALID_HEIGHT + 1.f)
            {
                PathGenerator ahead(walker);
                ahead.CalculatePath(ax, ay, az);
                if (!(ahead.GetPathType() & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH)))
                {
                    e.lastPathType = uint32(ahead.GetPathType()) | kAheadLegFlag;
                    ++e.legs;
                    if (ahead.GetPathType() & ~(PATHFIND_NORMAL | PATHFIND_INCOMPLETE | PATHFIND_SHORT | PATHFIND_FARFROMPOLY_END) ||
                        ahead.GetPath().size() < 2 ||
                        DungeonLead::PathHangsInAir(walker, ahead.GetPathType(), ahead.GetPath().size(),
                                                    ahead.GetActualEndPosition(), ax, ay, az))
                        return false;
                    Movement::PointsArray points = ahead.GetPath();
                    walker->GetMotionMaster()->Clear();
                    walker->GetMotionMaster()->MoveSplinePath(&points);
                    return true;
                }
            }
        }
        e.lastPathType = uint32(path.GetPathType());
        ++e.legs;
        if (path.GetPathType() & ~(PATHFIND_NORMAL | PATHFIND_INCOMPLETE | PATHFIND_SHORT | PATHFIND_FARFROMPOLY_END))
            return false;
        if (path.GetPath().size() < 2)
            return walker->GetExactDist(x, y, z) < 5.0f;
        G3D::Vector3 const& end = path.GetActualEndPosition();
        if (walker->GetExactDist(end.x, end.y, end.z) < 1.5f)
            return walker->GetExactDist(x, y, z) < 5.0f;  // the mesh ends here: no way on
        // a partial path that is only a straight line to the target is the mesh ending here too
        if (DungeonLead::PathHangsInAir(walker, path.GetPathType(), path.GetPath().size(), end, x, y, z))
            return false;
        Movement::PointsArray points = path.GetPath();
        walker->GetMotionMaster()->Clear();
        walker->GetMotionMaster()->MoveSplinePath(&points);
        return true;
    }

    // A ghost outside a dungeon whose navmesh search finds no way (bots may not path over steep
    // ground or lava): a leg over the ground itself - points every kGroundStepYd along the straight
    // line, each on the floor found below the last one, as far as the ground goes on without a drop.
    // A ghost is not seen or attacked, so it may cross what a bot's navmesh filter leaves out.
    constexpr float kGroundStepYd = 5.0f;
    constexpr float kGroundLegYd = 60.0f;
    constexpr float kGroundMaxStepZ = 6.0f;
    bool GroundLeg(Player* ghost, float x, float y)
    {
        Map* map = ghost->GetMap();
        if (!map || map->Instanceable())
            return false;
        float const dx = x - ghost->GetPositionX(), dy = y - ghost->GetPositionY();
        float const len = std::sqrt(dx * dx + dy * dy);
        if (len < 1.0f)
            return false;
        Movement::PointsArray points;
        points.push_back(G3D::Vector3(ghost->GetPositionX(), ghost->GetPositionY(), ghost->GetPositionZ()));
        float lastZ = ghost->GetPositionZ();
        for (float d = kGroundStepYd; d <= std::min(len, kGroundLegYd); d += kGroundStepYd)
        {
            float const px = ghost->GetPositionX() + dx / len * d, py = ghost->GetPositionY() + dy / len * d;
            float const pz = map->GetHeight(ghost->GetPhaseMask(), px, py, lastZ + kGroundMaxStepZ);
            if (pz <= INVALID_HEIGHT + 1.f || std::fabs(pz - lastZ) > kGroundMaxStepZ)
                break;
            // no step through a wall or the rock: the last point must see the next one
            G3D::Vector3 const& last = points.back();
            if (!map->isInLineOfSight(last.x, last.y, last.z + 1.5f, px, py, pz + 1.5f, ghost->GetPhaseMask(),
                                      LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::M2))
                break;
            points.push_back(G3D::Vector3(px, py, pz));
            lastZ = pz;
        }
        if (points.size() < 2)
            return false;
        ghost->GetMotionMaster()->Clear();
        ghost->GetMotionMaster()->MoveSplinePath(&points);
        return true;
    }

    // The walk's own leg is still running (a spline path); anything else - standing, or another
    // movement that took over - gets a new leg.
    bool OnWalkLeg(Player* walker)
    {
        return walker->isMoving() && walker->GetMotionMaster()->GetCurrentMovementGeneratorType() == ESCORT_MOTION_TYPE;
    }

    std::string Role(Player* p)
    {
        return PlayerbotAI::IsTank(p) ? "tank" : PlayerbotAI::IsHeal(p) ? "healer" : "dps";
    }

    void RunBackEvent(PlayerbotAI* leaderAI, Player* m, DungeonRunBackEntry const& e, char const* phase,
                      DungeonLeadKernel::JsonLine extra = DungeonLeadKernel::JsonLine())
    {
        uint32 const ms = e.diedTs ? GetMSTimeDiffToNow(e.diedTs) : 0;
        std::string const payload = extra.Str("phase", phase)
                                        .Str("who", m->GetName())
                                        .Str("role", Role(m))
                                        .Bool("straggler", e.straggler)
                                        .Num("ms", ms)
                                        .Num("map", m->GetMapId())
                                        .Num("x", m->GetPositionX())
                                        .Num("y", m->GetPositionY())
                                        .Num("z", m->GetPositionZ())
                                        .Done();
        DungeonLead::RecordEvent(leaderAI, "run_back", std::string(phase) + " " + m->GetName() + " ms=" + std::to_string(ms),
                                 payload);
    }

    // A far fight of a bot walking back ends (it is over, spent its time, or the bot died, got back,
    // was brought or left): once, with how.
    void EndApart(PlayerbotAI* leaderAI, Player* m, DungeonRunBackEntry& e, char const* how)
    {
        if (!e.apartOn)
            return;
        e.apartOn = false;
        Player* leader = leaderAI->GetBot();
        DungeonLeadKernel::JsonLine extra;
        if (leader && leader->GetMap() == m->GetMap())
            extra.Num("leader_dist", m->GetDistance(leader));
        extra.Str("how", how);
        RunBackEvent(leaderAI, m, e, "fight_apart_end", extra);
    }

    // The class's resurrection action in mod-playerbots' action context (its own target: the dead
    // party member to resurrect); null for a class that has none out of combat.
    char const* ResurrectionAction(Player* p)
    {
        switch (p->getClass())
        {
            case CLASS_PRIEST:  return "resurrection";
            case CLASS_PALADIN: return "redemption";
            case CLASS_SHAMAN:  return "ancestral spirit";
            default:            return nullptr;
        }
    }

    // The highest rank of its resurrection the bot knows (the ranks above are listed in rising order).
    SpellInfo const* ResurrectionSpell(Player* p)
    {
        for (size_t i = std::size(kResurrectionSpells); i-- > 0;)
            if (p->HasSpell(kResurrectionSpells[i]))
                return sSpellMgr->GetSpellInfo(kResurrectionSpells[i]);
        return nullptr;
    }

    // The fight is over: the leader tells a resurrecter of the party to cast on the dead bot now. The
    // action runs the spell cast itself (not the "reach" step before it), so only a resurrecter that
    // is in reach, not walking, out of combat, not casting and with the mana for it is asked; one that is
    // drinking without the mana is left to drink. Every resurrecter is looked at: the first one whose
    // own "party member to resurrect" is this bot gets the order. The first order is recorded.
    void OrderResurrection(PlayerbotAI* leaderAI, Group* group, Player* m, DungeonRunBackEntry& e, uint32 mapId,
                           bool partyInCombat, uint32 now)
    {
        using DungeonLeadKernel::RezOrderWhy;
        if (partyInCombat)
            return;
        RezOrderWhy best = RezOrderWhy::NotItsTarget;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* p = ref->GetSource();
            if (!p || p == m || !p->IsInWorld() || !p->IsAlive() || p->GetMapId() != mapId || !IsSessionBot(p) ||
                !CanResurrect(p))
                continue;
            PlayerbotAI* ai = GET_PLAYERBOT_AI(p);
            char const* action = ResurrectionAction(p);
            SpellInfo const* spell = ResurrectionSpell(p);
            if (!ai || !action || !spell)
                continue;
            DungeonLeadKernel::RezOrderFacts f;
            f.partyInCombat = partyInCombat;
            // Only the resurrecter's own target: with two dead, one at a time, and a dead real player,
            // whom the party's healers choose first, is never put behind a bot.
            f.ownTarget = ai->GetAiObjectContext()->GetValue<Unit*>("party member to resurrect")->Get() == m;
            f.resurrecterInCombat = p->IsInCombat();
            f.casting = p->IsNonMeleeSpellCast(false);
            f.moving = p->isMoving();
            f.orderedBefore = e.rezOrderTs != 0;
            f.msSinceOrder = e.rezOrderTs ? getMSTimeDiff(e.rezOrderTs, now) : 0;
            f.dist = p->GetDistance(m);
            f.range = spell->GetMaxRange(true, p);
            Powers const power = Powers(spell->PowerType);
            f.manaEnough = int32(p->GetPower(power)) >= spell->CalcPowerCost(p, spell->GetSchoolMask());
            RezOrderWhy const why = DungeonLeadKernel::RezOrderBlocked(f);
            if (why != RezOrderWhy::None)
            {
                if (why > best)
                    best = why;
                continue;
            }
            bool const sitting = p->IsSitState();
            e.rezOrderTs = now;
            bool const accepted = ai->DoSpecificAction(action, Event(), /*silent*/ true);
            if (!e.rezOrdered)
            {
                e.rezOrdered = true;
                e.rezNoted = true;
                RunBackEvent(leaderAI, m, e, "rez_order",
                             DungeonLeadKernel::JsonLine()
                                 .Str("resurrecter", p->GetName())
                                 .Bool("ordered", true)
                                 .Bool("accepted", accepted)
                                 .Num("dist", f.dist)
                                 .Bool("los", p->IsWithinLOSInMap(m))
                                 .Num("mana_pct", p->GetPowerPct(power))
                                 .Bool("sitting", sitting));
            }
            return;
        }
        e.rezWhy = best;
    }

    // The hold of a dead bot ends (released, revived by someone else, or a ghost) and no order was
    // given: the one `rez_order` event of this death says why.
    void NoteNoRezOrder(PlayerbotAI* leaderAI, Player* m, DungeonRunBackEntry& e)
    {
        if (!sDungeonLeadConfig.dungeonLeadRezOrder || e.rezNoted || e.phase != DungeonLeadKernel::RunBackPhase::Held)
            return;
        e.rezNoted = true;
        RunBackEvent(leaderAI, m, e, "rez_order",
                     DungeonLeadKernel::JsonLine().Bool("ordered", false).Str("why", DungeonLeadKernel::ToString(e.rezWhy)));
    }

    // Progress bookkeeping of a walk toward a target `dist` away; returns the fallback verdict. A walk
    // is making progress when it gets closer, or (`explores`, a ghost's walk to a portal) when it
    // enters ground it has not covered: the way to a portal first leads away from it.
    WalkFallback Advance(DungeonRunBackEntry& e, float dist, uint32 now, bool explores = false)
    {
        if (e.bestDist < 0.f || e.bestDist - dist >= DungeonLeadKernel::kWalkProgressYd)
        {
            e.bestDist = dist;
            e.progressTs = now;
        }
        if (explores)
            e.progressTs = now;
        DungeonLeadKernel::WalkFacts f;
        f.pathFound = e.pathFound;
        f.msWalking = getMSTimeDiff(e.walkTs, now);
        f.limitMs = e.limitMs;
        f.msSinceProgress = getMSTimeDiff(e.progressTs, now);
        return DungeonLeadKernel::DecideWalk(f);
    }

    void StartWalk(DungeonRunBackEntry& e, Player* walker, float dist, uint32 maxMs, uint32 now,
                   float detourFactor = DungeonLeadKernel::kWalkDetourFactor)
    {
        e.walkTs = now;
        e.progressTs = now;
        e.bestDist = -1.f;
        e.pathFound = true;
        e.legs = 0;
        e.lastPathType = 0;
        e.explored.clear();
        e.limitMs = DungeonLeadKernel::WalkLimitMs(dist, walker->GetSpeed(MOVE_RUN), maxMs, detourFactor);
    }

    // A fight pauses a walk: its clocks start again when the fight is over.
    void PauseWalk(DungeonRunBackEntry& e, uint32 now)
    {
        e.walkTs = now;
        e.progressTs = now;
        e.bestDist = -1.f;
    }

    void Release(Player* m)
    {
        m->DurabilityRepairAll(false, 1.0f, false);  // as upstream's own release does for bots
        WorldPacket packet(CMSG_REPOP_REQUEST);
        packet << uint8(0);
        m->GetSession()->HandleRepopRequestOpcode(packet);
    }

    bool RetryDue(uint32& ts, uint32 now)
    {
        if (ts && getMSTimeDiff(ts, now) < kRetryMs)
            return false;
        ts = now;
        return true;
    }
}

void DungeonLead::NoteStragglerBrought(DungeonLeadState& st, uint64_t key)
{
    DungeonLeadKernel::CountStragglerBrought(st.stragglerBrought[key], st.stepIndex);
}

DungeonLeadKernel::StragglerLimit DungeonLead::StragglerLimitOf(DungeonLeadState const& st, uint64_t key)
{
    auto const it = st.stragglerBrought.find(key);
    return it == st.stragglerBrought.end() ? DungeonLeadKernel::StragglerLimit::None
                                           : DungeonLeadKernel::StragglerLimitHit(it->second, st.stepIndex);
}

bool DungeonLead::TeleportMember(PlayerbotAI* leaderAI, Player* m, uint32_t mapId, float x, float y, float z, float o,
                                 std::string const& reason, char const* context)
{
    if (!IsSessionBot(m))
        return false;  // a real player is never moved
    float const dist = m->GetMapId() == mapId ? m->GetExactDist(x, y, z) : -1.f;
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} teleported ({} {}): map {} ({:.0f},{:.0f},{:.0f}) -> map {} "
             "({:.0f},{:.0f},{:.0f})", m->GetName(), context, reason, m->GetMapId(), m->GetPositionX(), m->GetPositionY(),
             m->GetPositionZ(), mapId, x, y, z);
    DungeonLead::RecordEvent(leaderAI, "member_teleport", m->GetName() + " " + context + " " + reason,
                             DungeonLeadKernel::JsonLine()
                                 .Str("who", m->GetName())
                                 .Str("role", Role(m))
                                 .Str("context", context)
                                 .Str("reason", reason)
                                 .Num("from_map", m->GetMapId())
                                 .Num("from_x", m->GetPositionX())
                                 .Num("from_y", m->GetPositionY())
                                 .Num("from_z", m->GetPositionZ())
                                 .Num("to_map", mapId)
                                 .Num("to_x", x)
                                 .Num("to_y", y)
                                 .Num("to_z", z)
                                 .Num("distance", dist)
                                 .Done());
    m->GetMotionMaster()->Clear();
    return m->TeleportTo(mapId, x, y, z, o);
}

namespace
{
    // Whether a bot stands on the ground: a floor within a few yards of its feet, or - where the
    // height lookup has holes, in some tunnels - a navmesh polygon under it. A bot sunk far below the
    // world has neither. The navmesh probe is only made when the height says no.
    bool StandsOnGround(Player* m)
    {
        float const floorZ = m->GetMapHeight(m->GetPositionX(), m->GetPositionY(), m->GetPositionZ() + 2.0f);
        if (floorZ > INVALID_HEIGHT + 1.0f && std::fabs(m->GetPositionZ() - floorZ) <= DungeonLeadKernel::kFallGroundYd)
            return true;
        return !(ProbeType(m) & (PATHFIND_FARFROMPOLY_START | PATHFIND_NOPATH));
    }

    // Where a fall is not one: in water, on a transport (a boat, an elevator), on a flight path, flying
    // or levitating, in the middle of a jump this module ordered (a drop from a ledge).
    bool FallExempt(DungeonLeadState const& st, Player* leader, Player* m, uint32 now)
    {
        if (m->IsInWater() || m->IsUnderWater() || m->GetTransport() || m->IsInFlight() || m->IsFlying() ||
            m->IsLevitating() || m->IsBeingTeleported() || m->GetVehicle())
            return true;
        if (m == leader && st.dropJumping)
            return true;
        if (DungeonLead::JumpInFlight(st, m, now))
            return true;  // sent down the authored jump: a fall of 350 yd is its way, not a fall through the world
        for (auto const& sent : st.dropMembersSent)
            if (sent.first == m->GetGUID() && sent.second &&
                getMSTimeDiff(sent.second, now) < DungeonLeadKernel::kDropJumpMaxMs + 2000)
                return true;
        return false;
    }
}

void DungeonLead::RescueFallenMembers(PlayerbotAI* leaderAI, DungeonLeadState& st)
{
    Player* leader = leaderAI ? leaderAI->GetBot() : nullptr;
    Group* group = leader ? leader->GetGroup() : nullptr;
    if (!group || !st.mapId)
        return;
    uint32 const now = getMSTime();
    DungeonRoute const* route = sDungeonRouteMgr.GetByLfgId(st.lfgId);
    DungeonRouteMgr::Entrance entrance;
    bool const haveEntrance = route && sDungeonRouteMgr.GetEntrance(*route, entrance);

    // The leader first: the members are put back next to it when it stands on the ground.
    std::vector<Player*> watched;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !IsSessionBot(m))
            continue;
        if (m == leader)
            watched.insert(watched.begin(), m);
        else
            watched.push_back(m);
    }

    for (Player* m : watched)
    {
        uint64 const key = m->GetGUID().GetRawValue();
        DungeonLeadKernel::FallWatch& w = st.fallWatch[key];
        if (m->GetMapId() != st.mapId)
        {
            w = DungeonLeadKernel::FallWatch();  // outside the dungeon: nothing to watch
            continue;
        }
        DungeonLeadKernel::FallLook look;
        look.mapId = m->GetMapId();
        look.x = m->GetPositionX();
        look.y = m->GetPositionY();
        look.z = m->GetPositionZ();
        look.alive = m->IsAlive();
        look.inCombat = m->IsInCombat();
        look.exempt = look.alive && FallExempt(st, leader, m, now);
        look.grounded = look.alive && !look.exempt && StandsOnGround(m);
        if (!DungeonLeadKernel::ObserveFall(w, look, now))
            continue;

        bool const isLeader = m == leader;
        auto const lit = st.fallWatch.find(leader->GetGUID().GetRawValue());
        bool const leaderGrounded = !isLeader && leader->IsAlive() && leader->GetMapId() == m->GetMapId() &&
                                    lit != st.fallWatch.end() && lit->second.seen && !lit->second.offGround;
        DungeonLeadKernel::FallTarget const target = DungeonLeadKernel::DecideFallTarget(
            isLeader, leaderGrounded, w.refValid, haveEntrance, w.rescues);
        float const depth = w.refValid ? w.refZ - look.z : w.offGroundZ - look.z;
        DungeonLeadKernel::JsonLine line;
        line.Str("who", m->GetName())
            .Str("role", Role(m))
            .Bool("leader", isLeader)
            .Str("target", DungeonLeadKernel::ToString(target))
            .Num("x", look.x)
            .Num("y", look.y)
            .Num("z", look.z)
            .Num("off_ground_ms", getMSTimeDiff(w.offGroundTs, now))
            .Num("descent", w.offGroundZ - look.z)
            .Num("depth", depth)
            .Bool("last_valid", w.refValid)
            .Num("rescues", uint32_t(w.rescues));
        if (w.refValid)
            line.Num("last_valid_x", w.refX).Num("last_valid_y", w.refY).Num("last_valid_z", w.refZ);

        if (target == DungeonLeadKernel::FallTarget::GiveUp)
        {
            if (!w.gaveUp)
            {
                w.gaveUp = true;  // told once per window
                DungeonLead::RecordEvent(leaderAI, "fall_rescue", m->GetName() + " give_up", line.Done());
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} keeps falling through the world ({:.0f} yd below its last "
                          "valid position) - not put back again", m->GetName(), depth);
            }
            continue;
        }

        float tx = 0.f, ty = 0.f, tz = 0.f, to = m->GetOrientation();
        uint32 tmap = m->GetMapId();
        switch (target)
        {
            case DungeonLeadKernel::FallTarget::Leader:
                tx = leader->GetPositionX();
                ty = leader->GetPositionY();
                tz = leader->GetPositionZ();
                to = leader->GetOrientation();
                break;
            case DungeonLeadKernel::FallTarget::LastValid:
                tx = w.refX;
                ty = w.refY;
                tz = w.refZ + 0.5f;
                break;
            default:
                tmap = st.mapId;
                tx = entrance.x;
                ty = entrance.y;
                tz = entrance.z;
                to = entrance.o;
                break;
        }
        line.Num("to_x", tx).Num("to_y", ty).Num("to_z", tz);
        DungeonLead::RecordEvent(leaderAI, "fall_rescue",
                                 m->GetName() + " " + DungeonLeadKernel::ToString(target) + " z=" +
                                     std::to_string(int(look.z)) + " depth=" + std::to_string(int(depth)),
                                 line.Done());
        TeleportMember(leaderAI, m, tmap, tx, ty, tz, to, std::string("fall_") + DungeonLeadKernel::ToString(target),
                       "fall_rescue");
        DungeonLeadKernel::FallRescued(w, now);
    }
}

void DungeonLead::PublishJumpHold(Player* bot, bool hold)
{
    if (!bot)
        return;
    uint64 const key = bot->GetGUID().GetRawValue();
    uint32 const now = getMSTime();
    RunBackGate gate;
    bool fresh = false;
    {
        std::lock_guard<std::mutex> lock(g_gateMtx);
        auto const it = g_gates.find(key);
        if (it != g_gates.end() && getMSTimeDiff(it->second.second, now) <= kGateStaleMs)
        {
            gate = it->second.first;
            fresh = true;
        }
    }
    if (!hold)
    {
        if (!gate.jumpHold)
            return;
        if (gate.jumpOnly)
        {
            // the gate was only the hold's: gone with it (a dead bot is released by its own AI again)
            std::lock_guard<std::mutex> lock(g_gateMtx);
            g_gates.erase(key);
            return;
        }
    }
    if (!fresh)
        gate.jumpOnly = true;
    gate.inSession = true;
    gate.onInstanceMap = true;
    gate.jumpHold = hold;
    PublishGate(key, gate, now);
}

void DungeonLead::PublishJumpFlight(Player* bot, uint32_t sentTs, float landingZ)
{
    if (!bot)
        return;
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> lock(g_flightMtx);
    for (auto it = g_flights.begin(); it != g_flights.end();)
        if (getMSTimeDiff(it->second.first, now) >=
            DungeonLeadKernel::kJumpFlightMaxMs + DungeonLeadKernel::kJumpFlightMarginMs)
            it = g_flights.erase(it);  // a member that left the world in its flight
        else
            ++it;
    g_flights[bot->GetGUID().GetRawValue()] = {sentTs, landingZ};
    g_flightCount = uint32(g_flights.size());
}

bool DungeonLead::InJumpFlight(Player* bot)
{
    if (!bot || !g_flightCount.load())
        return false;
    std::lock_guard<std::mutex> lock(g_flightMtx);
    auto const it = g_flights.find(bot->GetGUID().GetRawValue());
    if (it == g_flights.end())
        return false;
    if (DungeonLeadKernel::JumpFlightLive(bot->IsAlive(), getMSTimeDiff(it->second.first, getMSTime()), bot->GetPositionZ(),
                                          it->second.second))
        return true;
    g_flights.erase(it);
    g_flightCount = uint32(g_flights.size());
    return false;
}

DungeonLead::RunBackGate DungeonLead::RunBackGateFor(Player* bot)
{
    if (!bot)
        return RunBackGate();
    std::lock_guard<std::mutex> lock(g_gateMtx);
    auto const it = g_gates.find(bot->GetGUID().GetRawValue());
    if (it == g_gates.end() || getMSTimeDiff(it->second.second, getMSTime()) > kGateStaleMs)
        return RunBackGate();
    return it->second.first;
}

namespace
{
    bool EntryHolds(DungeonRunBackEntry const& e, uint32 now)
    {
        return DungeonLeadKernel::RunBackHolds(e.gaveUp, e.dead, getMSTimeDiff(e.diedTs, now));
    }

    // The fallback of a bot outside the dungeon (a ghost whose walk failed, a living bot revived at a
    // graveyard): next to the leader, where the way back from the entrance is not the bot's to walk
    // alone, or at the entrance when the leader is not there. The teleport is the straggler fallback's
    // (DungeonLead::TeleportMember): a ghost that enters the dungeon's map is revived by the instance,
    // wherever it enters.
    bool TeleportGhost(PlayerbotAI* leaderAI, Player* leader, Player* m, uint32 mapId,
                       DungeonRouteMgr::Entrance const& entrance, GhostFallback target, char const* reason)
    {
        if (target == GhostFallback::Leader)
            return DungeonLead::TeleportMember(leaderAI, m, leader->GetMapId(), leader->GetPositionX(),
                                               leader->GetPositionY(), leader->GetPositionZ(), leader->GetOrientation(),
                                               reason, "ghost");
        return DungeonLead::TeleportMember(leaderAI, m, mapId, entrance.x, entrance.y, entrance.z, entrance.o, reason,
                                           "run_back");
    }
}

bool DungeonLead::RunBackActive(DungeonLeadState const& st, Player* who)
{
    if (!who)
        return false;
    auto const it = st.runBack.find(who->GetGUID().GetRawValue());
    return it != st.runBack.end() && EntryHolds(it->second, getMSTime());
}

bool DungeonLead::RunBackAny(DungeonLeadState const& st)
{
    uint32 const now = getMSTime();
    for (auto const& entry : st.runBack)
        if (EntryHolds(entry.second, now))
            return true;
    return false;
}

bool DungeonLead::RunBackAnyHeld(DungeonLeadState const& st)
{
    for (auto const& entry : st.runBack)
        if (entry.second.dead && entry.second.phase == RunBackPhase::Held)
            return true;
    return false;
}

bool DungeonLead::RunBackReturning(DungeonLeadState const& st, Player* who)
{
    if (!who)
        return false;
    auto const it = st.runBack.find(who->GetGUID().GetRawValue());
    return it != st.runBack.end() && DungeonLeadKernel::ReturningAfterDeath(it->second.straggler, it->second.phase);
}

bool DungeonLead::RunBackFightExempt(DungeonLeadState const& st, Player* who)
{
    if (!who)
        return false;
    auto const it = st.runBack.find(who->GetGUID().GetRawValue());
    return it != st.runBack.end() &&
           DungeonLeadKernel::FightExemptReturning(it->second.straggler, it->second.apartSpent, it->second.phase);
}

bool DungeonLead::RunBackFightsApart(DungeonLeadState const& st, Player* leader, Player* who)
{
    return leader && who && who != leader && who->GetMap() == leader->GetMap() &&
           DungeonLeadKernel::RejoinerFightsApart(RunBackFightExempt(st, who), true, who->GetDistance(leader),
                                                  sDungeonLeadConfig.dungeonLeadPartyHardRange);
}

void DungeonLead::OrderStragglerWalk(PlayerbotAI* leaderAI, DungeonLeadState& st, Player* who, bool cutOff)
{
    Player* leader = leaderAI->GetBot();
    if (!IsSessionBot(who) || !who->IsAlive() || who == leader || who->GetMap() != leader->GetMap())
        return;
    // below the authored jump while the leader is above it: no way up to walk, none to bring it by
    if (DungeonRoute const* r = sDungeonRouteMgr.GetByLfgId(st.lfgId))
        if (DungeonRouteStep const* js = r->JumpStep())
            if (DungeonLeadKernel::MemberStaysBelow(who->GetPositionZ(), leader->GetPositionZ(), js->dropZ))
                return;
    uint64 const key = who->GetGUID().GetRawValue();
    if (auto const given = st.runBack.find(key); given != st.runBack.end())
    {
        if (cutOff && given->second.straggler)
            given->second.cutOff = true;
        return;
    }
    uint32 const now = getMSTime();
    DungeonRunBackEntry& e = st.runBack[key];
    e.straggler = true;
    e.cutOff = cutOff;
    e.phase = RunBackPhase::Rejoining;
    e.diedTs = now;
    StartWalk(e, who, who->GetDistance(leader), DungeonLeadKernel::kRejoinMaxMs, now);
    RunBackEvent(leaderAI, who, e, "walk_order",
                 DungeonLeadKernel::JsonLine().Num("leader_dist", who->GetDistance(leader)).Num("limit_ms", e.limitMs));
}

void DungeonLead::RunBackMembers(PlayerbotAI* leaderAI, DungeonLeadState& st)
{
    Player* leader = leaderAI ? leaderAI->GetBot() : nullptr;
    Group* group = leader ? leader->GetGroup() : nullptr;
    if (!group || !st.mapId)
        return;
    DungeonRoute const* route = sDungeonRouteMgr.GetByLfgId(st.lfgId);
    DungeonRouteMgr::Entrance entrance;
    bool const haveEntrance = route && sDungeonRouteMgr.GetEntrance(*route, entrance);
    DungeonRouteStep const* const jumpStep = route ? route->JumpStep() : nullptr;  // the route's authored jump
    uint32 const now = getMSTime();
    g_tileBudget = kTilesPerPass;

    if (!sDungeonLeadConfig.dungeonLeadRunBackOnFoot)
    {
        // The run back is switched off: no gates (upstream's release and corpse run work as they
        // do outside a session), and a dead bot released outside the dungeon is put back at the
        // entrance, from where its corpse run is a walk inside the dungeon.
        st.runBack.clear();
        if (!haveEntrance)
            return;
        // One gap for the session, checked once per pass: every dead bot outside goes back together
        // (a wipe), and a failed teleport is not retried before the gap is over either.
        bool const due = DungeonLeadKernel::TeleportReturnDue(false, true, st.teleportReturnTs != 0,
                                                              st.teleportReturnTs ? getMSTimeDiff(st.teleportReturnTs, now) : 0);
        if (!due)
            return;
        bool attempted = false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !IsSessionBot(m) || m->IsAlive() || m->GetMapId() == st.mapId)
                continue;
            attempted = true;
            TeleportMember(leaderAI, m, st.mapId, entrance.x, entrance.y, entrance.z, entrance.o, "teleport_return",
                           "run_back");
        }
        if (attempted)
            st.teleportReturnTs = now;
        return;
    }

    // The party's fight: a resurrecter casts only after it, and walks inside wait for it. A flag held
    // only by an enemy the session left out of its combat rule is no fight; `ruleInCombat` is the
    // brain's own rule (a flag with no enemy behind it stops counting after a while).
    bool partyInCombat = false;
    bool ruleInCombat = false;
    bool const pullUnderWay = DungeonLeadKernel::PullUnderWay(st.pullState, st.state);
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        if (Player* p = ref->GetSource())
            if (p->IsInWorld() && p->IsAlive() && p->GetMapId() == st.mapId && p->IsInCombat())
            {
                if (!DungeonPartyState::HeldOnlyByIgnored(leader, p) && !RunBackFightsApart(st, leader, p))
                    partyInCombat = true;
                if (DungeonPartyState::MemberFightsEnemy(leader, p))
                    ruleInCombat = true;
            }
    if (partyInCombat)
        st.partyOutOfCombatSince = 0;
    else if (!st.partyOutOfCombatSince)
        st.partyOutOfCombatSince = now;

    // Every member of the group - also one in the middle of a teleport, out of the world for a moment.
    std::set<uint64> members;
    for (Group::MemberSlot const& slot : group->GetMemberSlots())
        members.insert(slot.guid.GetRawValue());

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !IsSessionBot(m))
            continue;
        uint64 const key = m->GetGUID().GetRawValue();
        bool const onMap = m->GetMapId() == st.mapId;
        RunBackGate gate;
        gate.inSession = true;
        gate.onInstanceMap = onMap;

        if (!m->IsAlive())
        {
            DungeonRunBackEntry& e = st.runBack[key];
            if (e.straggler || !e.diedTs || e.phase == RunBackPhase::Rejoining)
            {
                if (e.phase == RunBackPhase::Rejoining && !e.straggler)
                {
                    // Dead on the way back to the party. Alone there - not in the party's fight, not
                    // beside it - it counts toward the walk that kills it again and again, which is
                    // not walked a third time (below, once it is back on its feet).
                    bool const sameMap = leader->GetMap() == m->GetMap();
                    bool const counts = DungeonLeadKernel::RejoinDeathCounts(
                        e.straggler, leader->IsAlive(), partyInCombat, sameMap, sameMap ? m->GetDistance(leader) : 0.f,
                        sDungeonLeadConfig.dungeonLeadPartySoftRange);
                    DungeonRejoinDeaths& deaths = st.rejoinDeaths[key];
                    if (counts)
                    {
                        deaths.count = DungeonLeadKernel::CountRejoinDeath(
                            deaths.count, deaths.lastTs ? getMSTimeDiff(deaths.lastTs, now) : 0);
                        deaths.lastTs = now;
                    }
                    EndApart(leaderAI, m, e, "died");
                    RunBackEvent(leaderAI, m, e, "died_rejoining",
                                 DungeonLeadKernel::JsonLine().Bool("counted", counts).Num("deaths", uint32_t(deaths.count)));
                }
                e = DungeonRunBackEntry();  // a new death
                e.diedTs = now;
            }
            uint32 const msDead = getMSTimeDiff(e.diedTs, now);
            bool const ghost = m->HasPlayerFlag(PLAYER_FLAGS_GHOST);
            e.dead = true;
            if (!DungeonLeadKernel::RunBackHolds(e.gaveUp, true, msDead))
            {
                // Far past every bound of its own: stop holding it, for as long as it stays dead (a
                // fresh entry would start the bound over); the recovery decides.
                if (!e.gaveUp)
                {
                    e.gaveUp = true;
                    e.phase = RunBackPhase::None;
                    RunBackEvent(leaderAI, m, e, "fallback", DungeonLeadKernel::JsonLine().Str("reason", "time_limit"));
                }
                PublishGate(key, gate, now);
                continue;
            }
            if (!ghost)
            {
                // The corpse where it fell: wait for a resurrecter of the party, or release.
                DungeonLeadKernel::RezFacts rez;
                rez.partyInCombat = partyInCombat;
                rez.msDead = msDead;
                uint32 const ooc = st.partyOutOfCombatSince ? getMSTimeDiff(st.partyOutOfCombatSince, now) : 0;
                rez.msOutOfCombat = std::min(ooc, msDead);  // the cast window starts at the death at the earliest
                std::string resurrecter;
                if (onMap)
                    for (GroupReference* r2 = group->GetFirstMember(); r2; r2 = r2->next())
                    {
                        Player* p = r2->GetSource();
                        if (p && p != m && p->IsInWorld() && p->IsAlive() && p->GetMapId() == st.mapId &&
                            IsSessionBot(p) && CanResurrect(p))
                        {
                            rez.resurrecterAlive = true;
                            resurrecter = p->GetName();
                            break;
                        }
                    }
                // A real player of the group who can resurrect holds the release too: the leader cannot order him, he
                // casts when he is out of the fight and in reach. Not in a run of bots alone.
                bool playerResurrecter = false;
                if (onMap && DungeonLeadKernel::PlayerRezHoldApplies(
                                 DungeonLeadKernel::SessionRequestedByPlayer(true, st.origin == DungeonLeadSessionOrigin::AutoCanary),
                                 st.testMode, !st.campaignId.empty()))
                    for (GroupReference* r3 = group->GetFirstMember(); r3; r3 = r3->next())
                    {
                        Player* p = r3->GetSource();
                        if (p && p != m && p->IsInWorld() && p->IsAlive() && p->GetMapId() == st.mapId && !IsSessionBot(p) &&
                            PlayerCanResurrectNow(p))
                        {
                            playerResurrecter = true;
                            if (resurrecter.empty())
                                resurrecter = p->GetName();
                            break;
                        }
                    }
                rez.playerResurrecter = playerResurrecter;
                rez.releaseWord = DungeonLeadKernel::ReleaseWordAfterDeath(st.rezReleaseTs, e.diedTs);
                if (DungeonLeadKernel::HoldRelease(rez))
                {
                    if (e.phase != RunBackPhase::Held)
                    {
                        e.phase = RunBackPhase::Held;
                        RunBackEvent(leaderAI, m, e, "held",
                                     DungeonLeadKernel::JsonLine().Str("resurrecter", resurrecter).Bool("player", playerResurrecter));
                    }
                    // said once per death, in the bot's own voice
                    if (playerResurrecter && !e.rezTold)
                    {
                        e.rezTold = true;
                        if (PlayerbotAI* deadAI = GET_PLAYERBOT_AI(m))
                            deadAI->SayToParty("Waiting for a resurrection - say release to let me release");
                    }
                    if (sDungeonLeadConfig.dungeonLeadRezOrder)
                        OrderResurrection(leaderAI, group, m, e, st.mapId, partyInCombat, now);
                }
                else
                {
                    NoteNoRezOrder(leaderAI, m, e);
                    if (e.phase == RunBackPhase::Held)
                        e.phase = RunBackPhase::None;
                    if (m->GetSession() && RetryDue(e.retryTs, now))
                        Release(m);
                }
                gate.phase = e.phase;
                PublishGate(key, gate, now);
                continue;
            }
            NoteNoRezOrder(leaderAI, m, e);  // a ghost, whatever held it
            if (!onMap)
            {
                // A ghost at an outdoor graveyard: walk to the dungeon's portal and step in.
                if (!haveEntrance)
                {
                    // Nowhere to bring it: upstream's own corpse run takes over.
                    e.phase = RunBackPhase::None;
                    gate.phase = e.phase;
                    PublishGate(key, gate, now);
                    continue;
                }
                Portal const* portal = NearestPortal(st.mapId, m);
                float const dist = portal ? m->GetExactDist(portal->x, portal->y, portal->z) : -1.f;
                if (e.phase != RunBackPhase::Released && e.phase != RunBackPhase::Entered)
                {
                    e.phase = RunBackPhase::Released;
                    StartWalk(e, m, dist > 0.f ? dist : 0.f, DungeonLeadKernel::kRunBackMaxMs, now,
                              DungeonLeadKernel::kGhostDetourFactor);
                    RunBackEvent(leaderAI, m, e, "released",
                                 DungeonLeadKernel::JsonLine()
                                     .Num("portal_dist", dist)
                                     .Num("limit_ms", e.limitMs)
                                     .Bool("portal", portal != nullptr));
                }
                if (e.phase == RunBackPhase::Entered)
                {
                    // Sent in, still outside: the teleport did not happen - try again, to where it was sent.
                    if (RetryDue(e.retryTs, now))
                    {
                        if (e.toLeader && leader->IsAlive() && leader->IsInWorld() && leader->GetMapId() == st.mapId)
                            m->TeleportTo(leader->GetMapId(), leader->GetPositionX(), leader->GetPositionY(),
                                          leader->GetPositionZ(), leader->GetOrientation());
                        else
                            m->TeleportTo(st.mapId, entrance.x, entrance.y, entrance.z, entrance.o);
                    }
                    gate.phase = e.phase;
                    PublishGate(key, gate, now);
                    continue;
                }
                WalkFallback verdict = WalkFallback::NoPortal;
                if (portal)
                {
                    if (dist <= portal->reach)
                    {
                        // Into the portal, as a player steps in; the instance revives the ghost.
                        RunBackEvent(leaderAI, m, e, "at_entrance",
                                     DungeonLeadKernel::JsonLine().Str("how", "portal").Num("walk_ms", getMSTimeDiff(e.walkTs, now)));
                        m->GetMotionMaster()->Clear();
                        e.retryTs = now;
                        if (m->TeleportTo(st.mapId, entrance.x, entrance.y, entrance.z, entrance.o))
                            e.phase = RunBackPhase::Entered;
                        gate.phase = e.phase;
                        PublishGate(key, gate, now);
                        continue;
                    }
                    if (!OnWalkLeg(m))
                    {
                        // the navmesh; over the ground only where it finds no way at all (a straight
                        // line toward a portal in a cave leads away from its mouth)
                        e.pathFound = WalkLeg(m, portal->x, portal->y, portal->z, e);
                        if (!e.pathFound && GroundLeg(m, portal->x, portal->y))
                        {
                            e.pathFound = true;
                            e.lastPathType |= kGroundLegFlag;
                        }
                    }
                    bool const explores = DungeonLeadKernel::WalkExplores(e.explored, m->GetPositionX(),
                                                                          m->GetPositionY(), m->GetPositionZ());
                    verdict = Advance(e, dist, now, explores);
                }
                // The walk failed: the ghost is revived beside the leader (the instance revives it
                // wherever it enters), not at the entrance where it would walk the dungeon alone.
                GhostFallback const target = DungeonLeadKernel::GhostFallbackTarget(
                    leader->IsAlive(), leader->IsInWorld() && leader->GetMapId() == st.mapId, partyInCombat, pullUnderWay);
                if (verdict != WalkFallback::None && target != GhostFallback::Hold && RetryDue(e.retryTs, now))
                {
                    DungeonLeadKernel::JsonLine fb;
                    fb.Str("reason", DungeonLeadKernel::ToString(verdict))
                        .Str("to", DungeonLeadKernel::ToString(target))
                        .Num("portal_dist", dist)
                        .Num("best_dist", e.bestDist)
                        .Num("path_type", e.lastPathType)
                        .Num("walker_probe", ProbeType(m))
                        .Num("legs", e.legs)
                        .Num("explored", uint32_t(e.explored.size()));
                    if (target == GhostFallback::Leader)
                        fb.Num("leader_dist", m->GetMapId() == leader->GetMapId() ? m->GetDistance(leader) : -1.f);
                    RunBackEvent(leaderAI, m, e, "fallback", fb);
                    if (TeleportGhost(leaderAI, leader, m, st.mapId, entrance, target, DungeonLeadKernel::ToString(verdict)))
                    {
                        e.phase = RunBackPhase::Entered;
                        e.teleported = true;
                        e.toLeader = target == GhostFallback::Leader;
                    }
                }
                gate.phase = e.phase;
                PublishGate(key, gate, now);
                continue;
            }
            // A ghost inside the dungeon: the instance revives it on entry, or it reclaims its
            // corpse on its own (upstream's corpse run is free inside).
            gate.phase = e.phase;
            PublishGate(key, gate, now);
            continue;
        }

        auto it = st.runBack.find(key);
        if (it == st.runBack.end())
        {
            PublishGate(key, gate, now);
            continue;
        }
        // Below the authored jump while the leader is above it (revived there, say, while the leader walks the way
        // in again): it stays where it is - there is no way up to walk and none to bring it
        if (jumpStep && onMap && leader->GetMap() == m->GetMap() &&
            DungeonLeadKernel::MemberStaysBelow(m->GetPositionZ(), leader->GetPositionZ(), jumpStep->dropZ))
        {
            RunBackEvent(leaderAI, m, it->second, "rejoined", DungeonLeadKernel::JsonLine().Str("how", "stays_below"));
            st.runBack.erase(it);
            gate.phase = RunBackPhase::None;
            PublishGate(key, gate, now);
            continue;
        }
        // In the air on the authored jump: no walk leg, no teleport under it - the flight has its own bound
        if (DungeonLead::JumpAirborne(st, m, now))
        {
            PublishGate(key, gate, now);
            continue;
        }
        DungeonRunBackEntry& e = it->second;
        e.dead = false;
        e.gaveUp = false;  // alive: held for like any bot on its way back, whatever it was before

        if (!onMap)
        {
            // Alive outside the dungeon (revived at a graveyard): there is no walk back from there; it
            // goes to the leader like a ghost whose walk failed.
            GhostFallback const target = DungeonLeadKernel::GhostFallbackTarget(
                leader->IsAlive(), leader->IsInWorld() && leader->GetMapId() == st.mapId, partyInCombat, pullUnderWay);
            if (haveEntrance && target != GhostFallback::Hold && RetryDue(e.retryTs, now))
            {
                RunBackEvent(leaderAI, m, e, "fallback",
                             DungeonLeadKernel::JsonLine()
                                 .Str("reason", "other_map")
                                 .Str("to", DungeonLeadKernel::ToString(target)));
                if (TeleportGhost(leaderAI, leader, m, st.mapId, entrance, target,
                                  DungeonLeadKernel::ToString(WalkFallback::OtherMap)))
                {
                    e.teleported = true;
                    e.toLeader = target == GhostFallback::Leader;
                    e.phase = RunBackPhase::Entered;
                }
            }
            gate.phase = e.phase;
            PublishGate(key, gate, now);
            continue;
        }

        if (!e.straggler && e.phase != RunBackPhase::Rejoining)
        {
            char const* how = e.phase == RunBackPhase::Held ? "resurrected"
                              : e.phase == RunBackPhase::None ? "corpse"
                              : e.teleported ? "teleport" : "portal";
            NoteNoRezOrder(leaderAI, m, e);
            RunBackEvent(leaderAI, m, e, "revived", DungeonLeadKernel::JsonLine().Str("how", how));
            bool const inPlace = e.phase == RunBackPhase::Held || e.phase == RunBackPhase::None;
            if (inPlace || m == leader)
            {
                // Back where the party is (or the leader itself, where the party gathers).
                st.runBack.erase(it);
                PublishGate(key, gate, now);
                continue;
            }
            e.phase = RunBackPhase::Rejoining;
            StartWalk(e, m, leader->GetMap() == m->GetMap() ? m->GetDistance(leader) : 0.f, DungeonLeadKernel::kRejoinMaxMs, now);
        }
        gate.phase = e.phase;
        gate.walkHasPath = e.pathFound;
        PublishGate(key, gate, now);

        // A flag held only by an enemy the session left out of its combat rule is no fight of the
        // member's (DungeonPartyState::HeldOnlyByIgnored): not for the apart-fight exemption below either.
        bool const memberHeld = m->IsInCombat() && !DungeonPartyState::HeldOnlyByIgnored(leader, m);

        // The fight of a bot walking back after a death, far from the party, is not the party's
        // (DungeonPartyState::Evaluate) - for a bounded time; say when that starts and ends.
        bool apart = !e.straggler && !e.apartSpent && memberHeld && leader->GetMap() == m->GetMap() &&
                     DungeonLeadKernel::RejoinerFightsApart(true, true, m->GetDistance(leader),
                                                            sDungeonLeadConfig.dungeonLeadPartyHardRange);
        if (apart && !e.apartTs)
            e.apartTs = now;
        if (apart && DungeonLeadKernel::FightApartExpired(getMSTimeDiff(e.apartTs, now)))
        {
            apart = false;
            e.apartSpent = true;
        }
        if (apart && !e.apartOn)
        {
            e.apartOn = true;
            RunBackEvent(leaderAI, m, e, "fight_apart",
                         DungeonLeadKernel::JsonLine().Num("leader_dist", m->GetDistance(leader)));
        }
        else if (!apart)
            EndApart(leaderAI, m, e, e.apartSpent ? "time_limit" : "over");

        // Rejoining: walk to the leader, who waits for the party. A fight pauses it - a flag that no
        // enemy backs only for so long: the walk is then given up and the fallback brings the bot.
        if (!leader->IsAlive() || leader->GetMap() != m->GetMap() || partyInCombat || memberHeld)
        {
            bool const flagOnly = leader->IsAlive() && leader->GetMap() == m->GetMap() && !ruleInCombat;
            if (flagOnly)
            {
                if (e.pauseTs && getMSTimeDiff(e.pauseTs, now) < DungeonLeadKernel::kRunBackPauseGapMs)
                    e.pausedMs += getMSTimeDiff(e.pauseTs, now);
                e.pauseTs = now;
            }
            else
                e.pauseTs = 0;
            if (flagOnly && e.pausedMs >= DungeonLeadKernel::kRunBackPauseCapMs && RetryDue(e.retryTs, now))
            {
                RunBackEvent(leaderAI, m, e, "fallback",
                             DungeonLeadKernel::JsonLine().Str("reason", "combat_flag").Num("paused_ms", e.pausedMs));
                if (TeleportMember(leaderAI, m, leader->GetMapId(), leader->GetPositionX(), leader->GetPositionY(),
                                   leader->GetPositionZ(), leader->GetOrientation(), "combat_flag",
                                   e.straggler ? "straggler" : "rejoin"))
                {
                    if (e.straggler)
                        DungeonLead::NoteStragglerBrought(st, key);
                    EndApart(leaderAI, m, e, "brought");
                    e.teleported = true;
                    RunBackEvent(leaderAI, m, e, "rejoined", DungeonLeadKernel::JsonLine().Str("how", "teleport"));
                    st.runBack.erase(it);
                    gate.phase = RunBackPhase::None;
                    PublishGate(key, gate, now);
                }
                continue;
            }
            PauseWalk(e, now);
            continue;
        }
        e.pauseTs = 0;
        float const dist = m->GetDistance(leader);
        // a walk order for a cut-off member ends when it is no longer cut off (back on the leader's
        // level, near it, by a short way); the soft range alone would end it where it started
        bool rejoined = false;
        if (e.cutOff)
        {
            // the way only for a member without sight of the leader (that is when it was the reason),
            // remembered for a second
            bool const sight = m->IsWithinLOSInMap(leader);
            if (!sight && (!e.wayTs || getMSTimeDiff(e.wayTs, now) >= 1000))
            {
                e.wayTs = now ? now : 1;
                e.way = DungeonPartyState::WayToLeader(m, leader);
            }
            rejoined = DungeonLeadKernel::CutOffWalkDone(dist, std::fabs(m->GetPositionZ() - leader->GetPositionZ()),
                                                         sight ? -1.0f : e.way, sight, DungeonPartyState::Policy());
        }
        else
            rejoined = DungeonLeadKernel::Rejoined(dist, sDungeonLeadConfig.dungeonLeadPartySoftRange);
        if (rejoined)
        {
            RunBackEvent(leaderAI, m, e, "rejoined",
                         DungeonLeadKernel::JsonLine()
                             .Str("how", e.teleported ? "teleport" : "walk")
                             .Num("walk_ms", e.walkTs ? getMSTimeDiff(e.walkTs, now) : 0u));
            EndApart(leaderAI, m, e, "rejoined");
            if (!e.straggler)
                st.rejoinDeaths.erase(key);  // a walk back got through: the count starts over
            st.runBack.erase(it);
            gate.phase = RunBackPhase::None;
            PublishGate(key, gate, now);
            continue;
        }

        // A bot that died on this walk before is not walked again: it is brought to the leader - when
        // neither it nor the party is in a fight (above), so that it is not dropped into one, nor
        // pulled out of its own with the mobs still on it.
        {
            auto const deaths = st.rejoinDeaths.find(key);
            if (deaths != st.rejoinDeaths.end() &&
                DungeonLeadKernel::BringInsteadOfWalk(deaths->second.count, getMSTimeDiff(deaths->second.lastTs, now),
                                                      e.straggler) &&
                RetryDue(e.retryTs, now))
            {
                char const* const reason = DungeonLeadKernel::ToString(WalkFallback::RejoinDeaths);
                RunBackEvent(leaderAI, m, e, "fallback",
                             DungeonLeadKernel::JsonLine()
                                 .Str("reason", reason)
                                 .Num("deaths", uint32_t(deaths->second.count))
                                 .Num("leader_dist", dist));
                if (TeleportMember(leaderAI, m, leader->GetMapId(), leader->GetPositionX(), leader->GetPositionY(),
                                   leader->GetPositionZ(), leader->GetOrientation(), reason, "rejoin"))
                {
                    EndApart(leaderAI, m, e, "brought");
                    e.teleported = true;
                    RunBackEvent(leaderAI, m, e, "rejoined", DungeonLeadKernel::JsonLine().Str("how", "teleport"));
                    st.runBack.erase(it);
                    gate.phase = RunBackPhase::None;
                    PublishGate(key, gate, now);
                    continue;
                }
            }
        }
        // The leader is below the authored jump and this bot above it: the way to it is the jump. Walk in to the
        // take-off and go down the same way the party did; the bot is not brought over the air.
        float walkX = leader->GetPositionX(), walkY = leader->GetPositionY(), walkZ = leader->GetPositionZ();
        float progressDist = dist;
        bool const viaJump = jumpStep && DungeonLeadKernel::RunBackNeedsJump(m->GetPositionZ(), leader->GetPositionZ(), jumpStep->dropZ);
        if (viaJump)
        {
            walkX = jumpStep->x;
            walkY = jumpStep->y;
            walkZ = jumpStep->z;
            progressDist = m->GetExactDist(walkX, walkY, walkZ);
            if (!e.viaJump)
            {
                e.viaJump = true;
                StartWalk(e, m, progressDist, DungeonLeadKernel::kRejoinMaxMs, now);
            }
            if (DungeonLead::JumpInFlight(st, m, now))
                continue;  // in the air
            if (DungeonLeadKernel::AtJumpEdge(m->GetExactDist2d(walkX, walkY), m->GetPositionZ() - walkZ) && !m->isMoving())
            {
                st.jumpSent.emplace_back(m->GetGUID(), now ? now : 1);
                PublishJumpFlight(m, now ? now : 1, jumpStep->dropZ);
                RunBackEvent(leaderAI, m, e, "jump",
                             DungeonLeadKernel::JsonLine().Num("fall", m->GetPositionZ() - jumpStep->dropZ));
                m->GetMotionMaster()->Clear();  // it stands at the edge: nothing of the walk is left underneath the jump
                m->GetMotionMaster()->MoveJump(jumpStep->dropX, jumpStep->dropY, jumpStep->dropZ,
                                               DungeonLeadKernel::kJumpSpeedXY, DungeonLeadKernel::kJumpSpeedZ);
                continue;
            }
        }
        else if (e.viaJump)
        {
            e.viaJump = false;  // down (or the leader is up again): the walk to the leader starts afresh
            StartWalk(e, m, dist, DungeonLeadKernel::kRejoinMaxMs, now);
        }
        if (!OnWalkLeg(m))
        {
            e.pathFound = WalkLeg(m, walkX, walkY, walkZ, e);
            gate.walkHasPath = e.pathFound;  // the follow gate learns this pass's answer
            PublishGate(key, gate, now);
        }
        WalkFallback const verdict = Advance(e, progressDist, now);
        if (verdict != WalkFallback::None && RetryDue(e.retryTs, now))
        {
            RunBackEvent(leaderAI, m, e, "fallback",
                         DungeonLeadKernel::JsonLine()
                             .Str("reason", DungeonLeadKernel::ToString(verdict))
                             .Num("leader_dist", dist)
                             .Num("best_dist", e.bestDist)
                             .Num("path_type", e.lastPathType)
                             .Num("walker_probe", ProbeType(m))
                             .Num("leader_probe", ProbeType(leader))
                             .Num("legs", e.legs));
            if (TeleportMember(leaderAI, m, leader->GetMapId(), leader->GetPositionX(), leader->GetPositionY(),
                               leader->GetPositionZ(), leader->GetOrientation(), DungeonLeadKernel::ToString(verdict),
                               e.straggler ? "straggler" : "rejoin"))
            {
                if (e.straggler)
                    DungeonLead::NoteStragglerBrought(st, key);
                e.teleported = true;
                RunBackEvent(leaderAI, m, e, "rejoined", DungeonLeadKernel::JsonLine().Str("how", "teleport"));
                st.runBack.erase(it);
                gate.phase = RunBackPhase::None;
                PublishGate(key, gate, now);
            }
        }
    }

    // Members who left the group are no longer walked.
    for (auto it = st.runBack.begin(); it != st.runBack.end();)
        if (!members.count(it->first))
        {
            if (it->second.apartOn)
                RecordEvent(leaderAI, "run_back", "fight_apart_end left_group",
                            DungeonLeadKernel::JsonLine()
                                .Str("phase", "fight_apart_end")
                                .Str("how", "left_group")
                                .Num("guid", uint64(it->first))
                                .Done());
            it = st.runBack.erase(it);
        }
        else
            ++it;
    for (auto it = st.rejoinDeaths.begin(); it != st.rejoinDeaths.end();)
        if (!members.count(it->first))
            it = st.rejoinDeaths.erase(it);
        else
            ++it;
}

// ---- the drown guard (DungeonDrownGuard.h) ---------------------------------------------------------------------------------
namespace
{
    struct DrownWatch
    {
        DungeonLeadKernel::DrownTrack track;
        uint32 moves = 0;
        uint32 pass = 0;  // the last pass that saw the bot
        uint32 noGroundTs = 0;  // the last no_ground record of this bot
    };

    // What follows a session that has ended: the party's bots stay watched for kDrownTailMs, and are held on the ground
    // while a real player of the party is in the water (kWaterTailHoldMs).
    struct DrownTail
    {
        ObjectGuid leader;
        DungeonRunTag tag;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 endMs = 0;
        std::vector<ObjectGuid> bots;
        std::vector<ObjectGuid> players;  // the real players of the party
        std::vector<DungeonLeadMemberSnapshot> snaps;
        bool started = false;   // the first pass of the guard has seen the tail (it decides on the hold there, in the world thread)
        bool forceEnd = false;  // a newer tail of the same leader took its place
        bool holding = false;
        uint32 dryMs = 0;  // how long no real player of the party has been in the water
        std::vector<ObjectGuid> held;  // the bots this tail gave "stay" (and took the follow from)
    };

    std::mutex g_drownMtx;
    std::unordered_map<uint64, DrownWatch> g_drown;  // by bot
    std::vector<DrownTail> g_tails;
    uint32 g_drownPass = 0;
    uint32 g_drownMs = 0;

    bool InWater(Player* p)
    {
        return p->IsInWater() || p->IsUnderWater();
    }

    // A bot of a party that is in a dungeon and alive: the only kind the guard moves (a real player never).
    bool DrownEligible(Player* m)
    {
        return m && m->IsInWorld() && m->IsAlive() && !m->IsBeingTeleported() && m->GetMap() && m->GetMap()->IsDungeon() &&
               DungeonLead::IsBotActor(m);
    }

    // `underRule` false: the route step the party is on is under the water on purpose, only the breath counts. A bot that breathes
    // water (SPELL_AURA_WATER_BREATHING) is not under the water for the guard.
    DungeonLeadKernel::DrownVerdict DrownStep(Player* m, uint32 dtMs, uint32 pass, bool underRule = true)
    {
        if (!DrownEligible(m))
            return DungeonLeadKernel::DrownVerdict::None;
        DrownWatch& w = g_drown[m->GetGUID().GetRawValue()];
        w.pass = pass;
        bool const under = m->IsUnderWater() && !m->HasAuraType(SPELL_AURA_WATER_BREATHING);
        return DungeonLeadKernel::StepDrownTrack(w.track, dtMs, under, underRule);
    }

    // The route step a party is on, or the last one of a route it has done, is one it is under the water for (its note says
    // "underwater").
    bool OnUnderwaterStep(uint32 lfgId, size_t stepIndex)
    {
        DungeonRoute const* route = lfgId ? sDungeonRouteMgr.GetByLfgId(lfgId) : nullptr;
        if (!route || route->steps.empty())
            return false;
        return DungeonLeadKernel::NoteMarksUnderwater(route->steps[DungeonLeadKernel::WaterStep(stepIndex, route->steps.size())].note);
    }

    // `tag` by reference: an event after the session takes the next event_seq from it, and the next event goes on from there.
    void DrownMove(Player* m, ObjectGuid leader, DungeonRunTag& tag, char const* phase)
    {
        DrownWatch& w = g_drown[m->GetGUID().GetRawValue()];
        float x = 0.f, y = 0.f, z = 0.f;
        bool byPath = false;
        bool const found = DungeonLead::NearestDryGround(m, x, y, z, &byPath);
        DungeonLeadKernel::JsonLine j;
        j.Str("what", found ? "moved" : "no_ground")
            .Str("phase", phase)
            .Str("who", m->GetName())
            .Num("under_ms", w.track.underMs)
            .Num("breath_ms", w.track.breathMs)
            .Num("moves", w.moves + (found ? 1u : 0u))
            .Num("from_x", m->GetPositionX())
            .Num("from_y", m->GetPositionY())
            .Num("from_z", m->GetPositionZ());
        if (found)
        {
            j.Num("to_x", x).Num("to_y", y).Num("to_z", z).Bool("by_path", byPath).Num("distance", m->GetExactDist(x, y, z));
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} under the water for {} ms (breath {} ms): put on dry ground ({:.0f},{:.0f},{:.0f}) -> ({:.0f},{:.0f},{:.0f})",
                     m->GetName(), w.track.underMs, w.track.breathMs, m->GetPositionX(), m->GetPositionY(), m->GetPositionZ(), x, y, z);
            m->GetMotionMaster()->Clear();
            m->StopMoving();
            // a little above the ground: the core settles it
            m->NearTeleportTo(x, y, z + 0.3f, m->GetOrientation());
            ++w.moves;
        }
        DungeonLeadKernel::DrownTrackMoved(w.track);
        // no_ground is written once in kNoGroundEventMs per bot: a bot with no dry ground near is tried again every few seconds
        uint32 const clock = getMSTime();
        uint32 const stamp = clock ? clock : 1;
        if (found || DungeonLeadKernel::ThrottleOpen(w.noGroundTs != 0, w.noGroundTs ? getMSTimeDiff(w.noGroundTs, stamp) : 0,
                                                     DungeonLeadKernel::kNoGroundEventMs))
        {
            if (!found)
                w.noGroundTs = stamp;
            DungeonLead::RecordRunEventAfterSession(leader, tag, "drown_guard", j.Done());
        }
    }

    // The bot goes on "stay" instead of the default follow (a strategy that follows the master walks into the water after him).
    void TailHoldBot(DrownTail& t, Player* m)
    {
        PlayerbotAI* ai = DungeonLead::IsBotActor(m) ? GET_PLAYERBOT_AI(m) : nullptr;
        if (!ai || !ai->GetAiObjectContext() || ai->HasStrategy("stay", BOT_STATE_NON_COMBAT))
            return;
        ai->ChangeStrategy("-follow,+stay", BOT_STATE_NON_COMBAT);
        t.held.push_back(m->GetGUID());
    }

    // The follow comes back where the snapshot of the session had it.
    void TailReleaseBot(DrownTail& t, ObjectGuid guid)
    {
        auto const it = std::find(t.held.begin(), t.held.end(), guid);
        if (it == t.held.end())
            return;
        t.held.erase(it);
        Player* m = ObjectAccessor::FindPlayer(guid);
        PlayerbotAI* ai = m && m->IsInWorld() ? GET_PLAYERBOT_AI(m) : nullptr;
        if (!ai || !ai->GetAiObjectContext())
            return;
        bool hadFollow = true;
        for (DungeonLeadMemberSnapshot const& s : t.snaps)
            if (s.guid == guid)
                hadFollow = std::find(s.nonCombatStrategies.begin(), s.nonCombatStrategies.end(), "follow") != s.nonCombatStrategies.end();
        ai->ChangeStrategy(hadFollow && !ai->HasStrategy("follow", BOT_STATE_NON_COMBAT) ? "-stay,+follow" : "-stay", BOT_STATE_NON_COMBAT);
    }

    void TailEvent(DrownTail& t, char const* what, uint32 sinceEndMs)
    {
        DungeonLead::RecordRunEventAfterSession(t.leader, t.tag, "drown_guard",
                                                DungeonLeadKernel::JsonLine()
                                                    .Str("what", what)
                                                    .Str("phase", "tail")
                                                    .Num("bots", uint32(t.held.size()))
                                                    .Num("since_end_ms", sinceEndMs)
                                                    .Done());
    }

    void TailEndHold(DrownTail& t, uint32 now, char const* why)
    {
        if (!t.holding)
            return;
        t.holding = false;
        TailEvent(t, why, getMSTimeDiff(t.endMs, now));
        std::vector<ObjectGuid> const held = t.held;
        for (ObjectGuid const& g : held)
            TailReleaseBot(t, g);
    }

    bool InActiveSession(Player* m)
    {
        Group* g = m->GetGroup();
        if (!g)
            return false;
        ObjectGuid const leader = g->GetLeaderGUID();
        return sDungeonRouteMgr.HasState(leader) && DungeonLeadKernel::IsActive(sDungeonRouteMgr.State(leader).state);
    }
}

void DungeonLead::DrownGuardTick()
{
    if (!sDungeonLeadConfig.dungeonLeadDrownGuard)
        return;
    uint32 const clock = getMSTime();
    uint32 const now = clock ? clock : 1;
    if (g_drownMs && getMSTimeDiff(g_drownMs, now) < 1000)
        return;
    uint32 const dt = g_drownMs ? std::min<uint32>(getMSTimeDiff(g_drownMs, now), 5000) : 1000;
    g_drownMs = now;
    std::lock_guard<std::mutex> lock(g_drownMtx);
    uint32 const pass = ++g_drownPass;
    uint32 moved = 0;

    // the sessions that are active: the members of the leader's group
    for (ObjectGuid const& guid : sDungeonRouteMgr.GetActiveSessionGuids())
    {
        if (!sDungeonRouteMgr.HasState(guid) || !DungeonLeadKernel::IsActive(sDungeonRouteMgr.State(guid).state))
            continue;
        Player* leader = ObjectAccessor::FindPlayer(guid);
        Group* group = leader && leader->IsInWorld() ? leader->GetGroup() : nullptr;
        if (!group)
            continue;
        DungeonLeadState const& st = sDungeonRouteMgr.State(guid);
        bool const underRule = !OnUnderwaterStep(st.lfgId, st.stepIndex);
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* m = ref->GetSource())
                if (DrownStep(m, dt, pass, underRule) == DungeonLeadKernel::DrownVerdict::Move && moved < DungeonLeadKernel::kDrownMovesPerPass)
                {
                    ++moved;  // (a bot that waits is still due in the next pass)
                    DungeonRunTag tag = MakeRunTag(sDungeonRouteMgr.State(guid));
                    DrownMove(m, guid, tag, "session");
                }
    }

    // the parties whose session has ended
    for (size_t i = 0; i < g_tails.size();)
    {
        DrownTail& t = g_tails[i];
        uint32 const sinceEnd = getMSTimeDiff(t.endMs, now);
        if (t.forceEnd || sinceEnd >= DungeonLeadKernel::kDrownTailMs)
        {
            TailEndHold(t, now, "hold_end");
            g_tails.erase(g_tails.begin() + long(i));
            continue;
        }
        if (!t.started)
        {
            // the hold is decided and applied here, in the world thread (Stop may be called from a map thread), and only for the bots
            // that are in the instance of the session now
            t.started = true;
            bool wet = false;
            for (ObjectGuid const& pg : t.players)
            {
                Player* p = ObjectAccessor::FindPlayer(pg);
                if (p && p->IsInWorld() && p->GetMapId() == t.mapId && p->GetInstanceId() == t.instanceId && InWater(p))
                    wet = true;
            }
            if (wet)
            {
                t.holding = true;
                for (ObjectGuid const& bg : t.bots)
                    if (Player* m = ObjectAccessor::FindPlayer(bg); m && m->IsInWorld() && m->GetMapId() == t.mapId &&
                                                                    m->GetInstanceId() == t.instanceId)
                        TailHoldBot(t, m);
                TailEvent(t, "hold_start", sinceEnd);
            }
        }
        if (t.holding)
        {
            bool wet = false;
            for (ObjectGuid const& pg : t.players)
            {
                Player* p = ObjectAccessor::FindPlayer(pg);
                if (p && p->IsInWorld() && p->GetMapId() == t.mapId && p->GetInstanceId() == t.instanceId && InWater(p))
                    wet = true;
            }
            t.dryMs = wet ? 0 : t.dryMs + dt;
            if (!DungeonLeadKernel::WaterTailHolds(sinceEnd, t.dryMs))
                TailEndHold(t, now, "hold_end");
        }
        for (size_t b = 0; b < t.bots.size();)
        {
            Player* m = ObjectAccessor::FindPlayer(t.bots[b]);
            if (!m || !m->IsInWorld())
            {
                ++b;
                continue;
            }
            // in another instance, or taken by another session: no longer this party's
            if (m->GetMapId() != t.mapId || m->GetInstanceId() != t.instanceId || InActiveSession(m))
            {
                TailReleaseBot(t, t.bots[b]);
                t.bots.erase(t.bots.begin() + long(b));
                continue;
            }
            if (DrownStep(m, dt, pass, !OnUnderwaterStep(t.tag.lfgId, t.tag.stepIndex)) == DungeonLeadKernel::DrownVerdict::Move && moved < DungeonLeadKernel::kDrownMovesPerPass)
            {
                ++moved;
                DrownMove(m, t.leader, t.tag, "tail");
            }
            ++b;
        }
        if (t.bots.empty())
        {
            g_tails.erase(g_tails.begin() + long(i));
            continue;
        }
        ++i;
    }

    for (auto it = g_drown.begin(); it != g_drown.end();)
        it = it->second.pass == pass ? std::next(it) : g_drown.erase(it);
}

void DungeonLead::DrownGuardSessionEnded(ObjectGuid leader, DungeonRunTag const& tag, Group* group,
                                         std::vector<DungeonLeadMemberSnapshot> const& snapshots)
{
    if (!sDungeonLeadConfig.dungeonLeadDrownGuard || !group)
        return;
    std::lock_guard<std::mutex> lock(g_drownMtx);
    // an earlier tail of this leader ends at the next pass of the guard (its hold is let go there)
    for (DrownTail& old : g_tails)
        if (old.leader == leader)
            old.forceEnd = true;
    DrownTail t;
    t.leader = leader;
    t.tag = tag;
    t.mapId = tag.mapId;
    t.instanceId = tag.instanceId;
    t.endMs = getMSTime() ? getMSTime() : 1;
    t.snaps = snapshots;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld())
            continue;
        if (m->GetGUID() == leader || DungeonLead::IsBotActor(m))
        {
            if (DungeonLead::IsBotActor(m))
                t.bots.push_back(m->GetGUID());
            if (!t.instanceId && m->GetGUID() == leader)
            {
                t.mapId = m->GetMapId();
                t.instanceId = m->GetInstanceId();
            }
        }
        else if (IsRealPlayer(m))
            t.players.push_back(m->GetGUID());
    }
    if (t.bots.empty())
        return;
    g_tails.push_back(std::move(t));
}

void DungeonLead::DrownGuardReleaseHold(Player* member)
{
    if (!member)
        return;
    std::lock_guard<std::mutex> lock(g_drownMtx);
    for (DrownTail& t : g_tails)
        TailReleaseBot(t, member->GetGUID());
}

bool DungeonLead::WaterHoldLeaveWater(PlayerbotAI* leaderAI, DungeonLeadState& st)
{
    Player* bot = leaderAI->GetBot();
    if (!sDungeonLeadConfig.dungeonLeadDrownGuard || !bot->IsAlive() || bot->IsInCombat() || !(bot->IsInWater() || bot->IsUnderWater()))
        return false;
    uint32 const clock = getMSTime();
    uint32 const now = clock ? clock : 1;
    if (st.waterHoldExitTs && getMSTimeDiff(st.waterHoldExitTs, now) < 2500)
        return bot->isMoving();
    st.waterHoldExitTs = now;
    float x = 0.f, y = 0.f, z = 0.f;
    bool byPath = false;
    if (!DungeonLead::NearestDryGround(bot, x, y, z, &byPath))
    {
        if (DungeonLeadKernel::ThrottleOpen(st.waterHoldNoGroundTs != 0,
                                            st.waterHoldNoGroundTs ? getMSTimeDiff(st.waterHoldNoGroundTs, now) : 0,
                                            DungeonLeadKernel::kNoGroundEventMs))
        {
            st.waterHoldNoGroundTs = now;
            DungeonLead::RecordEventV2(leaderAI, "water_hold",
                                       DungeonLeadKernel::JsonLine().Str("what", "no_ground").Bool("leader_under_water", bot->IsUnderWater()).Done());
        }
        return false;
    }
    bot->GetMotionMaster()->MovePoint(0, x, y, z, FORCED_MOVEMENT_NONE, 0.0f, 0.0f, true, false);
    DungeonLead::RecordEventV2(leaderAI, "water_hold",
                               DungeonLeadKernel::JsonLine()
                                   .Str("what", "leave_water")
                                   .Num("x", x)
                                   .Num("y", y)
                                   .Num("z", z)
                                   .Bool("by_path", byPath)
                                   .Num("distance", bot->GetExactDist(x, y, z))
                                   .Done());
    return true;
}
