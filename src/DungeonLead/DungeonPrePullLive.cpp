/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPrePullLive.h"

#include "CellImpl.h"
#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonSimPlayer.h"
#include "DungeonSpotCheck.h"
#include "DungeonTelemetryV2.h"
#include "CreatureGroups.h"
#include "Formations.h"
#include "GameObject.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Map.h"
#include "MotionMaster.h"
#include "MoveSpline.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "Timer.h"
#include "WaypointMgr.h"

#include <algorithm>
#include <list>
#include <mutex>
#include <unordered_map>

namespace
{
    using namespace DungeonPrePull;

    // How far from the pull target the creatures are looked at: a pack, the creatures that can reach it and a patrol.
    constexpr float kScanYd = 45.0f;
    // Candidate spots: rings around the leader, at most this many are tried for a way on the navigation mesh.
    constexpr uint32_t kSpotDirections = 16;
    constexpr std::size_t kSpotPathTries = 3;
    constexpr float kPathSlack = 1.6f;

    // How long the leader's own attack has been quiet (no call) before a new target starts the decision over.
    constexpr uint32_t kOwnQuietMs = 5000;
    // Doors are looked at this close to the leader; a door the leader stands this close to cannot hold it back.
    constexpr float kDoorSeeYd = 40.0f;
    constexpr float kDoorHalfWidthYd = 3.5f;

    struct Slot
    {
        uint64_t subject = 0;
        uint32_t round = 0;
        Clock clock;
        uint32_t lastFactsMs = 0;
        uint32_t lastCallMs = 0;     // the leader's own attack: the last call
        bool haveCount = false;
        Count count;
        bool targetLeaves = false;
        Verdict lastVerdict = Verdict::Pull;
        uint32_t moves = 0;
        bool backActive = false;
        Pt back;
        uint32_t backStartMs = 0;
        float backYd = 0;
        uint32_t backSeq = 0;        // walks started
        uint32_t endedSeq = 0;       // the walk (backSeq) that BackSpot ended
        uint32_t edgeIssued = 0;     // starts and ends of a walk: the route walk resets its stuck clock at each
        uint32_t edgeTaken = 0;
        // the record: the first count and verdict, written once when the decision ends
        bool haveFirst = false;
        Count first;
        Decision firstDecision;
        bool recorded = false;
        std::string name;
        uint32_t step = 0;
        bool own = false;
    };

    std::mutex g_mtx;   // guards the two maps; nothing is searched or asked of the world under it
    std::unordered_map<uint64_t, Slot> g_row;
    std::unordered_map<uint64_t, Slot> g_own;
    std::mutex g_idMtx;  // guards the pull ids, apart from the slots
    std::unordered_map<uint64_t, DungeonLeadKernel::PullIdBook> g_pullIds;

    Policy PolicyNow()
    {
        Policy p;
        p.maxUnits = sDungeonLeadConfig.dungeonLeadPrePullMaxUnits;
        p.aggroSlackYd = float(sDungeonLeadConfig.dungeonLeadPrePullAggroSlackYards);
        p.backMaxYd = float(sDungeonLeadConfig.dungeonLeadPrePullBackMaxYards);
        p.waitMaxMs = sDungeonLeadConfig.dungeonLeadPrePullWaitMaxSeconds * IN_MILLISECONDS;
        p.budgetMs = sDungeonLeadConfig.dungeonLeadPrePullBudgetSeconds * IN_MILLISECONDS;
        return p;
    }

    Pt PtOf(WorldObject const* o)
    {
        return Pt{o->GetPositionX(), o->GetPositionY(), o->GetPositionZ()};
    }

    SightFn MakeSight(Player* bot)
    {
        Map* map = bot->GetMap();
        uint32 const phase = bot->GetPhaseMask();
        auto const checks = LineOfSightChecks(LINEOFSIGHT_CHECK_VMAP | LINEOFSIGHT_CHECK_GOBJECT_ALL);
        return [map, phase, checks](Pt const& a, Pt const& b)
        {
            return map->isInLineOfSight(a.x, a.y, a.z + 1.5f, b.x, b.y, b.z + 1.5f, phase, checks, VMAP::ModelIgnoreFlags::M2);
        };
    }

    // The way of a creature that walks a waypoint path within kPatrolLookMs (or follows one that does): the next nodes
    // of the path after the one it passed last, with their delays and speeds. One lookup of the path, for units that
    // are on one. Where the path cannot be read, the leg it is on now, if any.
    void PatrolWay(Creature* c, Cand& k)
    {
        Creature* src = c;
        Pt shift;
        if (c->GetMotionMaster()->GetCurrentMovementGeneratorType() != WAYPOINT_MOTION_TYPE)
        {
            // a follower of a formation walks where its leader walks, at its own place in it
            CreatureGroup* group = c->GetFormation();
            Creature* leader = group ? group->GetLeader() : nullptr;
            if (!leader || leader == c || !leader->IsAlive() ||
                leader->GetMotionMaster()->GetCurrentMovementGeneratorType() != WAYPOINT_MOTION_TYPE)
                return;
            src = leader;
            shift = Pt{c->GetPositionX() - leader->GetPositionX(), c->GetPositionY() - leader->GetPositionY(),
                       c->GetPositionZ() - leader->GetPositionZ()};
        }
        k.patrol = true;
        std::vector<WpNode> next;
        std::pair<uint32, uint32> const info = src->GetCurrentWaypointInfo();   // (node, path) last reached
        uint32 const pathId = info.second ? info.second : src->GetWaypointPath();
        uint32 const nodeId = info.first ? info.first : src->GetCurrentWaypointID();
        WaypointPath const* path = pathId ? sWaypointMgr->GetPath(pathId) : nullptr;
        if (path && !path->Nodes.empty())
        {
            std::size_t const size = path->Nodes.size();
            std::size_t last = size;
            for (std::size_t i = 0; i < size; ++i)
                if (path->Nodes[i].Id == nodeId)
                    last = i;
            if (last < size || nodeId == 0)
            {
                std::size_t const first = last < size ? last + 1 : 0;
                for (std::size_t j = 0; j < std::min<std::size_t>(size, 8); ++j)
                {
                    WaypointNode const& n = path->Nodes[(first + j) % size];
                    float const speed = n.Velocity > 0.0f
                                            ? n.Velocity
                                            : src->GetSpeed(n.MoveType == WAYPOINT_MOVE_TYPE_WALK ? MOVE_WALK : MOVE_RUN);
                    next.push_back(WpNode{Pt{n.X + shift.x, n.Y + shift.y, n.Z + shift.z}, n.Delay, speed});
                }
                k.pathKnown = true;
            }
        }
        if (!k.pathKnown && src->movespline && src->movespline->Initialized() && !src->movespline->Finalized())
        {
            G3D::Vector3 const d = src->movespline->FinalDestination();
            next.push_back(WpNode{Pt{d.x + shift.x, d.y + shift.y, d.z + shift.z}, 0, src->GetSpeed(MOVE_WALK)});
            k.pathKnown = true;
        }
        if (k.pathKnown)
        {
            Pt const here{c->GetPositionX(), c->GetPositionY(), c->GetPositionZ()};
            k.path = PatrolTrack(here, next, kPatrolLookMs);
            k.atShot = ShotPlaces(here, next);
        }
    }

    // The pull target and the unengaged hostile creatures around it, the target first, the nearest first. `packUnits`
    // are the row's own units (guids): they are the pack whatever their distance.
    std::vector<Cand> Gather(Player* bot, Creature* target, std::vector<uint64_t> const& packUnits)
    {
        auto const cand = [bot, &packUnits](Creature* c)
        {
            Cand k;
            k.id = c->GetEntry();
            k.pos = PtOf(c);
            // (the range Creature::CanStartAttack tests, the server's aggro rate included)
            k.aggroYd = c->GetAggroRange(bot);
            k.speedYdPerS = c->GetSpeed(MOVE_WALK);
            k.formation = uint64_t(reinterpret_cast<uintptr_t>(c->GetFormation()));
            uint64_t const guid = c->GetGUID().GetRawValue();
            k.inPack = std::find(packUnits.begin(), packUnits.end(), guid) != packUnits.end();
            bool const hostile = c->IsHostileTo(bot);
            k.aggressive = hostile && c->HasReactState(REACT_AGGRESSIVE) && !c->IsCivilian() && !c->IsNeutralToAll();
            k.zReachYd = c->CanFly() ? 1e9f : float(CREATURE_Z_ATTACK_RANGE) + c->GetObjectSize() + bot->GetObjectSize();
            k.calls = !c->HasFlagsExtra(CREATURE_FLAG_EXTRA_DONT_CALL_ASSISTANCE);
            k.answers = hostile && c->HasReactState(REACT_AGGRESSIVE) && c->RespondsToCallForHelp() && !c->IsCivilian() &&
                        !c->HasFlagsExtra(CREATURE_FLAG_EXTRA_IGNORE_ALL_ASSISTANCE_CALLS) &&
                        !c->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE | UNIT_FLAG_NOT_SELECTABLE) && !c->IsImmuneToNPC() &&
                        c->GetCharmerOrOwnerGUID().IsEmpty() && !c->IsInEvadeMode();
            k.faction = c->GetFaction();
            // (stunned, confused, fleeing, evading: the core does not look for anything to attack then)
            k.held = c->HasUnitState(UNIT_STATE_SIGHTLESS);
            return k;
        };
        std::vector<Cand> out;
        out.push_back(cand(target));
        out.back().inPack = true;
        // the target's own way, when it is a patrol: only where it is when the shot lands is asked of it
        Cand way = out.back();
        PatrolWay(target, way);
        out.back().atShot = way.atShot;
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(target, bot, kScanYd);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(target, units, check);
        Cell::VisitObjects(target, searcher, kScanYd);
        std::vector<Creature*> found;
        for (Unit* u : units)
            // (what cannot take part in a fight: dead, in combat already, a pet, a totem, a critter, a trigger, a
            // unit nobody can attack)
            if (Creature* c = u->ToCreature();
                c && c != target && c->IsAlive() && !c->IsInCombat() && !c->IsPet() && !c->IsTotem() && !c->IsCritter() &&
                !c->IsTrigger() && !c->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE) && !c->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC))
                found.push_back(c);
        std::sort(found.begin(), found.end(),
                  [target](Creature* a, Creature* b) { return target->GetExactDist(a) < target->GetExactDist(b); });
        for (Creature* c : found)
        {
            if (out.size() >= kMaxCands)
                break;
            out.push_back(cand(c));
            PatrolWay(c, out.back());   // (the way of each unit that walks a path: one lookup, at most kMaxCands)
        }
        return out;
    }

    bool AnyMemberFights(Player* leader)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (member && member != leader && member->IsAlive() && member->IsInWorld() && member->GetMap() == leader->GetMap() &&
                DungeonLeadKernel::MemberFightsLive(member->IsInCombat(), member->GetVictim() || !member->getAttackers().empty()))
                return true;
        }
        return false;
    }

    // A real player of the party (not a bot, not a test tool's simulated player) who is in combat or stands nearer
    // the target than the leader.
    bool PlayerAheadLive(Player* leader, Creature* target)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == leader || !member->IsAlive() || !member->IsInWorld() || member->GetMap() != leader->GetMap())
                continue;
            if (!IsRealPlayer(member) || DungeonLead::IsSimulatedPlayer(member))
                continue;
            if (DungeonPrePull::PlayerAhead(member->IsInCombat(), member->GetExactDist(target), leader->GetExactDist(target)))
                return true;
        }
        return false;
    }

    float PathLength(Movement::PointsArray const& pts)
    {
        float len = 0;
        for (std::size_t i = 1; i < pts.size(); ++i)
            len += (pts[i] - pts[i - 1]).length();
        return len;
    }

    struct Door
    {
        Pt at;
        float orientation = 0;
    };

    // The closed doors near the leader (mmaps do not know doors: a path through one would be walked into).
    std::vector<Door> ClosedDoors(PlayerbotAI* botAI, Player* bot)
    {
        std::vector<Door> out;
        for (ObjectGuid const& guid : botAI->GetAiObjectContext()->GetValue<GuidVector>("nearest game objects no los")->Get())
            if (GameObject* go = botAI->GetGameObject(guid))
                if (go->GetGoType() == GAMEOBJECT_TYPE_DOOR && go->GetGoState() == GO_STATE_READY &&
                    bot->GetDistance(go) <= kDoorSeeYd && bot->GetExactDist(go) > 3.0f)   // (one the leader stands in is no wall)
                    out.push_back(Door{PtOf(go), go->GetOrientation()});
        return out;
    }

    // Whether a path goes through a closed door (crosses its plane within its width, at its height).
    bool PathCrossesDoor(std::vector<Door> const& doors, Movement::PointsArray const& pts)
    {
        for (std::size_t i = 1; i < pts.size(); ++i)
            for (Door const& d : doors)
            {
                float t = 0.f;
                if (!DungeonLeadKernel::SegmentCrossesDoor(d.at.x, d.at.y, d.orientation, pts[i - 1].x, pts[i - 1].y, pts[i].x,
                                                           pts[i].y, kDoorHalfWidthYd, &t))
                    continue;
                float const z = pts[i - 1].z + t * (pts[i].z - pts[i - 1].z);
                if (z > d.at.z - 2.0f && z < d.at.z + 5.0f)   // through the doorway, not over or under it
                    return true;
            }
        return false;
    }

    // Where the rest of the party stands (the side the party came from), when any of it is near.
    bool PartySide(Player* leader, Pt& out)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        float x = 0, y = 0, z = 0;
        uint32 n = 0;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (m && m != leader && m->IsAlive() && m->IsInWorld() && m->GetMap() == leader->GetMap() &&
                leader->GetExactDist(m) <= 60.0f)
            {
                x += m->GetPositionX();
                y += m->GetPositionY();
                z += m->GetPositionZ();
                ++n;
            }
        }
        if (!n)
            return false;
        out = Pt{x / float(n), y / float(n), z / float(n)};
        return true;
    }

    // Another spot to pull the target from: on rings around the leader, within the pull range of the target and in
    // sight of it, out of everybody's reach with the slack, the pack's included (the pull is not made by arriving), and
    // not nearer to the pack than the leader stands now; with nothing that would join from it; reached by a straight
    // walk and by a walk of the navigation mesh that stay out of reach too and go through no closed door. The spots on
    // the side the party stands on and the nearer ones first; at most kSpotPathTries paths are asked for, none per
    // creature.
    bool FindSpot(PlayerbotAI* botAI, Creature* target, std::vector<Cand> const& cands, Policy const& p, Pt& out)
    {
        Player* bot = botAI->GetBot();
        Map* map = bot->GetMap();
        float const pullRange = sDungeonLeadConfig.dungeonLeadPullRange;
        Pt const me = PtOf(bot), tp = PtOf(target);
        SightFn const sight = MakeSight(bot);
        std::vector<std::size_t> const chain = PackChain(cands, 0);
        Pt party;
        bool const haveParty = PartySide(bot, party);
        struct Spot
        {
            Pt pt;
            float cost;
        };
        std::vector<Spot> ok;
        float const radii[3] = {6.0f, 12.0f, std::min(18.0f, p.backMaxYd)};
        for (float r : radii)
        {
            if (r > p.backMaxYd)
                continue;
            for (uint32_t k = 0; k < kSpotDirections; ++k)
            {
                float const a = float(k) * 2.0f * float(M_PI) / float(kSpotDirections);
                float const x = me.x + r * std::cos(a), y = me.y + r * std::sin(a);
                float const z = map->GetHeight(bot->GetPhaseMask(), x, y, me.z + 2.0f, true, 12.0f);
                if (z <= INVALID_HEIGHT || std::fabs(z - me.z) > 3.5f)
                    continue;
                // not on a rail's top or a ledge too thin to stand on
                if (!DungeonLead::SpotCheck::Ok(bot, x, y, z, me.z))
                    continue;
                Pt const c{x, y, z};
                float const toTarget = Dist3(c, tp);
                if (toTarget > pullRange - 1.0f || toTarget < 10.0f)
                    continue;
                if (!SpotClear(cands, chain, c, me, p) || !sight(c, tp))
                    continue;
                if (CountJoiners(cands, 0, c, p, sight).Joiners() > 0)
                    continue;
                if (!WalkClear(cands, {me, c}, p))
                    continue;
                ok.push_back({c, SpotCost(Dist3(me, c), haveParty ? Dist3(c, party) : 0.0f)});
            }
        }
        std::sort(ok.begin(), ok.end(), [](Spot const& a, Spot const& b) { return a.cost < b.cost; });
        std::vector<Door> doors;
        bool doorsRead = false;
        for (std::size_t i = 0; i < ok.size() && i < kSpotPathTries; ++i)
        {
            PathGenerator path(bot);
            path.CalculatePath(ok[i].pt.x, ok[i].pt.y, ok[i].pt.z);
            if (!(path.GetPathType() & PATHFIND_NORMAL) || (path.GetPathType() & (PATHFIND_NOPATH | PATHFIND_INCOMPLETE)))
                continue;
            Movement::PointsArray const& pts = path.GetPath();
            if (pts.size() < 2 || PathLength(pts) > kPathSlack * Dist3(me, ok[i].pt) + 4.0f)
                continue;
            std::vector<Pt> way;
            for (G3D::Vector3 const& v : pts)
                way.push_back(Pt{v.x, v.y, v.z});
            way.front() = me;
            if (!WalkClear(cands, way, p))
                continue;
            if (!doorsRead)
            {
                doors = ClosedDoors(botAI, bot);
                doorsRead = true;
            }
            if (PathCrossesDoor(doors, pts))
                continue;
            out = ok[i].pt;
            return true;
        }
        return false;
    }

    void WriteRecord(PlayerbotAI* botAI, Slot& s, Decision d, Count const& last, bool standRow, Creature* target)
    {
        if (s.recorded || !s.haveFirst)
            return;
        s.recorded = true;
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        Policy const p = PolicyNow();
        DungeonLeadKernel::JsonLine j;
        j.Num("pull_id", DungeonPrePull::Live::PullIdForDecision(bot))
            .Str("name", s.name)
            .Str("mode", s.own ? "own" : "row")
            .Num("step", s.step)
            .Num("pack_units", s.first.pack)
            .Num("joiners_aggro", s.first.aggro)
            .Num("joiners_assist", s.first.assist)
            .Num("joiners_patrol", s.first.patrol)
            .Str("first", ToString(s.firstDecision.verdict))
            .Str("first_why", ToString(s.firstDecision.why))
            .Str("final", ToString(d.verdict))
            .Str("final_why", ToString(d.why))
            .Num("pack_units_end", last.pack)
            .Num("joiners_end", last.Joiners())
            .Num("wait_ms", s.clock.waitedMs)
            .Num("moves", s.moves)
            .Num("back_yd", s.backYd)
            .Num("spent_ms", s.clock.Started() ? getMSTimeDiff(s.clock.startedMs, now) : 0u)
            .Num("max_units", p.maxUnits)
            .Bool("stand", standRow)
            .Num("target_dist", target ? bot->GetExactDist(target) : -1.0f);
        std::string ids;
        for (uint64_t id : s.first.ids)
            ids += (ids.empty() ? "" : ",") + std::to_string(id);
        j.Str("joiner_entries", ids);
        DungeonLead::RecordEventV2(botAI, "pre_pull", j.Done());
    }

    // The walk to another spot is over (reached, too long, or the party needs the decision to end): the route walk
    // starts its stuck clock again (a walk to a spot is not the walk to the row).
    void EndBack(Slot& s)
    {
        s.backActive = false;
        s.endedSeq = s.backSeq;
        ++s.edgeIssued;
    }

    // One pass of the decision for a slot (a copy of it: nothing here holds the lock). `spot` is where the pull is
    // made from.
    Live::Outcome Step(Slot& s, PlayerbotAI* botAI, Creature* target, std::vector<uint64_t> const& packUnits, Pt const& spot,
                       bool backAllowed, bool standRow, bool ranged)
    {
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        Policy const p = PolicyNow();
        Live::Outcome out;

        Facts f;
        f.covered = true;
        f.playerAhead = PlayerAheadLive(bot, target);
        f.memberFights = AnyMemberFights(bot);
        f.leaderInCombat = bot->IsInCombat();
        // a walk to another spot goes on until it ends, unless the party needs the decision to end; it has a clock of
        // its own here (BackSpot ends it too when the route walk asks)
        if (s.backActive)
        {
            if (!f.playerAhead && !f.memberFights && !f.leaderInCombat &&
                !BackEnded(bot->GetExactDist(s.back.x, s.back.y, s.back.z), getMSTimeDiff(s.backStartMs, now)))
            {
                out.decision = {Verdict::Back, Why::Static};
                out.count = s.count;
                out.backActive = true;
                return out;
            }
            EndBack(s);
        }
        Tick(s.clock, now, s.lastVerdict == Verdict::Wait);

        std::vector<Cand> cands;
        bool gathered = false;
        if (!s.haveCount || FactsDue(getMSTimeDiff(s.lastFactsMs, now)))
        {
            cands = Gather(bot, target, packUnits);
            s.count = CountJoiners(cands, 0, spot, p, MakeSight(bot));
            s.targetLeaves = standRow && ranged && !cands.empty() &&
                             LeavesReach(cands[0], spot, sDungeonLeadConfig.dungeonLeadPullRange + bot->GetCombatReach() +
                                                             target->GetCombatReach());
            s.haveCount = true;
            s.lastFactsMs = now ? now : 1;
            gathered = true;
        }
        f.targetLeaves = s.targetLeaves;
        f.count = s.count;
        f.backAllowed = backAllowed;
        f.spotFound = true;
        f.movesDone = s.moves;
        f.waitedMs = s.clock.waitedMs;
        f.spentMs = s.clock.Started() ? getMSTimeDiff(s.clock.startedMs, now) : 0;
        Decision d = Decide(f, p);
        if (d.verdict == Verdict::Back)
        {
            if (!gathered)
                cands = Gather(bot, target, packUnits);
            Pt spotOut;
            if (FindSpot(botAI, target, cands, p, spotOut))
            {
                s.back = spotOut;
            }
            else
            {
                f.spotFound = false;
                d = Decide(f, p);
            }
        }
        if (!s.haveFirst)
        {
            s.haveFirst = true;
            s.first = s.count;
            s.firstDecision = d;
        }
        // the clock of the whole decision starts at the first wait or walk, not at the first pass
        if (d.verdict == Verdict::Wait || d.verdict == Verdict::Back)
            Start(s.clock, now);
        if (d.verdict == Verdict::Back)
        {
            ++s.moves;
            s.backActive = true;
            ++s.backSeq;
            ++s.edgeIssued;
            s.backStartMs = now ? now : 1;
            s.backYd = Dist3(PtOf(bot), s.back);
            s.haveCount = false;   // counted again from where the leader stands then
            out.backActive = true;
        }
        s.lastVerdict = d.verdict;
        if (d.verdict == Verdict::Pull || d.verdict == Verdict::PullAnyway)
            WriteRecord(botAI, s, d, s.count, standRow, target);
        out.decision = d;
        out.count = s.count;
        return out;
    }

    // Starts a slot over for a new subject and round.
    void Reset(Slot& s, uint64_t subject, uint32_t round, std::string const& name, uint32_t step, bool own)
    {
        // (the walk's edges go on; a walk that was under way ends with the slot)
        uint32_t const edgeIssued = s.edgeIssued + (s.backActive ? 1 : 0), edgeTaken = s.edgeTaken, backSeq = s.backSeq;
        s = Slot();
        s.subject = subject;
        s.round = round;
        s.name = name;
        s.step = step;
        s.own = own;
        s.edgeIssued = edgeIssued;
        s.edgeTaken = edgeTaken;
        s.backSeq = backSeq;
        s.endedSeq = backSeq;
    }

    // The slot after a pass: what the pass changed goes into the slot that is in the map now, which another thread may
    // have changed meanwhile (BackSpot ends a walk). The slot may be gone (forgotten): then the pass is dropped.
    void Store(std::unordered_map<uint64_t, Slot>& map, uint64_t key, Slot s, uint32_t issuedBefore)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = map.find(key);
        if (it == map.end() || it->second.subject != s.subject || it->second.round != s.round)
            return;
        Slot const& now = it->second;
        if (s.backActive && now.endedSeq == s.backSeq)
            s.backActive = false;   // the walk was ended while the pass ran
        s.edgeIssued = now.edgeIssued + (s.edgeIssued - issuedBefore);
        s.edgeTaken = now.edgeTaken;
        s.endedSeq = std::max(s.endedSeq, now.endedSeq);
        it->second = std::move(s);
    }
}

namespace DungeonPrePull::Live
{
    Outcome Row(PlayerbotAI* botAI, uint64_t subject, uint32_t round, std::string const& name, uint32_t step, Creature* target,
                std::vector<uint64_t> const& packUnits, bool standRow, bool ranged)
    {
        Outcome none;
        Player* bot = botAI->GetBot();
        if (!target || !Covers(sDungeonLeadConfig.dungeonLeadPrePull, bot->GetMap() && bot->GetMap()->IsHeroic()))
            return none;
        uint64_t const key = bot->GetGUID().GetRawValue();
        Slot s;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            Slot& slot = g_row[key];
            // a new row, or a new round of it (a pull that failed): the decision starts over
            if (slot.subject != subject || slot.round != round)
                Reset(slot, subject, round, name, step, false);
            s = slot;
        }
        uint32_t const issued = s.edgeIssued;
        // (a pull that is not made from a distance is a charge: the fight is at the target)
        Pt const spot = ranged ? PtOf(bot) : PtOf(target);
        Outcome const o = Step(s, botAI, target, packUnits, spot, /*backAllowed*/ ranged && !standRow, standRow, ranged);
        Store(g_row, key, std::move(s), issued);
        return o;
    }

    bool OwnAttackHeld(PlayerbotAI* botAI, Creature* target, bool ranged)
    {
        Player* bot = botAI->GetBot();
        if (!target || !target->IsAlive() || target->IsInCombat() || target->GetVictim() || bot->IsInCombat() ||
            !Covers(sDungeonLeadConfig.dungeonLeadPrePull, bot->GetMap() && bot->GetMap()->IsHeroic()))
            return false;
        uint64_t const key = bot->GetGUID().GetRawValue();
        uint64_t const subject = target->GetGUID().GetRawValue();
        uint32 const now = getMSTime();
        Slot s;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            Slot& slot = g_own[key];
            if (!slot.lastCallMs || getMSTimeDiff(slot.lastCallMs, now) > kOwnQuietMs)
                Reset(slot, subject, 0, target->GetName(), 0, true);   // a quiet spell: a new attack
            else if (slot.subject != subject)
            {
                // another target of the same attack: counted again, the clocks go on
                slot.subject = subject;
                slot.name = target->GetName();
                slot.haveCount = false;
                slot.haveFirst = false;
                slot.recorded = false;
            }
            slot.lastCallMs = now ? now : 1;
            s = slot;
        }
        uint32_t const issued = s.edgeIssued;
        Pt const spot = ranged ? PtOf(bot) : PtOf(target);
        // (another spot is not walked to from the leader's own attack: only the count and the wait)
        Outcome const o = Step(s, botAI, target, {}, spot, /*backAllowed*/ false, false, ranged);
        Store(g_own, key, std::move(s), issued);
        return o.decision.verdict == Verdict::Wait;
    }

    bool BackSpot(Player* leader, float& x, float& y, float& z)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_row.find(leader->GetGUID().GetRawValue());
        if (it == g_row.end() || !it->second.backActive)
            return false;
        Slot& s = it->second;
        uint32 const now = getMSTime();
        if (BackEnded(leader->GetExactDist(s.back.x, s.back.y, s.back.z), getMSTimeDiff(s.backStartMs, now)))
        {
            EndBack(s);
            return false;
        }
        x = s.back.x;
        y = s.back.y;
        z = s.back.z;
        return true;
    }

    bool BackWalkEdge(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_row.find(leader->GetGUID().GetRawValue());
        if (it == g_row.end() || it->second.edgeTaken == it->second.edgeIssued)
            return false;
        it->second.edgeTaken = it->second.edgeIssued;
        return true;
    }

    int32_t PredictedJoiners(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_row.find(leader->GetGUID().GetRawValue());
        return it != g_row.end() && it->second.haveFirst ? int32_t(it->second.first.Joiners()) : -1;
    }

    uint32_t PullIdForDecision(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_idMtx);
        return g_pullIds[leader->GetGUID().GetRawValue()].Decide(getMSTime());
    }

    uint32_t PullIdForOrder(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_idMtx);
        return g_pullIds[leader->GetGUID().GetRawValue()].Order(getMSTime());
    }

    uint32_t PullIdForFight(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_idMtx);
        auto const it = g_pullIds.find(leader->GetGUID().GetRawValue());
        return it == g_pullIds.end() ? 0 : it->second.Fight(getMSTime());
    }

    void Forget(uint64_t leaderRaw)
    {
        {
            std::lock_guard<std::mutex> lock(g_idMtx);
            g_pullIds.erase(leaderRaw);
        }
        std::lock_guard<std::mutex> lock(g_mtx);
        g_row.erase(leaderRaw);
        g_own.erase(leaderRaw);
    }

    void ForgetRow(uint64_t leaderRaw)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        g_row.erase(leaderRaw);
    }
}
