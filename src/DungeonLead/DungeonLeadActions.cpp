/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonCapability.h"
#include "DungeonCcOpen.h"
#include "DungeonConeDodge.h"
#include "DungeonDrownGuard.h"
#include "DungeonEnemyCasts.h"
#include "DungeonFleeGuard.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonPetHold.h"
#include "DungeonLeadCanary.h"
#include "DungeonLeadBrain.h"
#include "DungeonExtraPackLive.h"
#include "DungeonGearBand.h"
#include <set>
#include "DungeonGearSummary.h"
#include "DungeonLeadKernels.h"
#include "DungeonPack.h"
#include "DungeonInteractionController.h"
#include "GameObject.h"
#include "DungeonPrePullLive.h"
#include "DungeonPullController.h"
#include "DungeonTelemetryBuffer.h"
#include "DungeonTelemetryV2.h"
#include "DungeonLeadBuildInfo.h"
#include "DungeonValidationCampaign.h"
#include "Spell.h"
#include "DungeonRecoveryController.h"
#include "DungeonStuckEnemy.h"
#include "DungeonTargetManager.h"
#include "DungeonPartyChat.h"
#include "DungeonHealProbe.h"
#include "DungeonPartyState.h"
#include "DungeonRunBack.h"
#include "DungeonSimPlayer.h"
#include "DungeonQueueStart.h"

#include "Corpse.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "DBCStores.h"
#include "GossipDef.h"
#include "CreatureData.h"
#include "CreatureGroups.h"
#include "Event.h"
#include "Formations.h"
#include "GameTime.h"
#include "Group.h"
#include "InstanceSaveMgr.h"
#include "InstanceScript.h"
#include "LFGMgr.h"
#include "LootMgr.h"
#include "LastMovementValue.h"
#include "Map.h"
#include "World.h"
#include "Config.h"
#include "GitRevision.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PathGenerator.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotOperations.h"
#include "PlayerbotRepository.h"
#include "PlayerbotWorldThreadProcessor.h"
#include "Playerbots.h"
#include "AiFactory.h"
#include "PositionValue.h"
#include "RtiTargetValue.h"
#include "ScriptMgr.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Spell.h"
#include "Log.h"
#include "Timer.h"

#include <chrono>
#include "WorldPacket.h"
#include "WorldSession.h"

#include <algorithm>
#include <map>
#include <set>
#include <atomic>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <shared_mutex>
#include <sstream>

// ---------------------------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------------------------
namespace
{
    constexpr float kPathFinderDis = 70.0f;     // below this, hand the destination straight to mmaps
    constexpr uint32 kNotInWorldWarnMs = 60 * IN_MILLISECONDS;       // a session leader out of the world: logged
    constexpr uint32 kNotInWorldLimitMs = 5 * MINUTE * IN_MILLISECONDS;  // ... and closed out
    constexpr float kDoorSightRange = 60.0f;    // a route door's state is read from this far
    constexpr float kDoorWaitDistance = 8.0f;   // wait at a closed route door from this close
    constexpr uint32 kTalkStillMs = 20000;      // a talk step's NPC stands still this long first
    // A closed door its path goes through (crosses its plane within kDoorHalfWidth of it), when the
    // door is this close to the leader or to the walk's destination (DoorOnPathCandidate): mmaps
    // don't know doors, so bots would walk straight through it.
    constexpr float kDoorOnPathRange = 25.0f;
    constexpr float kDoorHalfWidth = 3.5f;

    GameObject* ClosedDoorOnPath(PlayerbotAI* botAI, Player* bot, float x, float y, float z)
    {
        std::vector<GameObject*> doors;
        for (ObjectGuid const& guid :
             botAI->GetAiObjectContext()->GetValue<GuidVector>("nearest game objects no los")->Get())
            if (GameObject* go = botAI->GetGameObject(guid))
                if (go->GetGoType() == GAMEOBJECT_TYPE_DOOR && go->GetGoState() == GO_STATE_READY)
                {
                    float const toDest = go->GetExactDist(x, y, z);
                    if (DungeonLeadKernel::DoorOnPathCandidate(bot->GetDistance(go), toDest, kDoorOnPathRange) &&
                        toDest > 4.0f &&                // the destination itself (a cage to use)
                        bot->GetExactDist(go) > 3.0f)   // one the leader stands in can't hold it back
                        doors.push_back(go);
                }
        if (doors.empty())
            return nullptr;
        PathGenerator path(bot);
        path.CalculatePath(x, y, z);
        // Only a real path says where the walk goes: a no-path answer is a straight line that the
        // walk would not take (it may cross a door on another level).
        if (path.GetPathType() & ~(PATHFIND_NORMAL | PATHFIND_INCOMPLETE | PATHFIND_SHORT | PATHFIND_FARFROMPOLY_END))
            return nullptr;
        Movement::PointsArray const& pts = path.GetPath();
        for (size_t i = 1; i < pts.size(); ++i)
            for (GameObject* door : doors)
            {
                float t = 0.f;
                if (!DungeonLeadKernel::SegmentCrossesDoor(door->GetPositionX(), door->GetPositionY(),
                                                           door->GetOrientation(), pts[i - 1].x, pts[i - 1].y,
                                                           pts[i].x, pts[i].y, kDoorHalfWidth, &t))
                    continue;
                // through the doorway, not over or under it (e.g. a walkway above a row of cells)
                float const z = pts[i - 1].z + t * (pts[i].z - pts[i - 1].z);
                if (z > door->GetPositionZ() - 2.0f && z < door->GetPositionZ() + 5.0f)
                    return door;
            }
        return nullptr;
    }
    bool RouteHasEntry(PlayerbotAI* botAI, uint32 entry)
    {
        if (!sDungeonRouteMgr.HasState(botAI->GetBot()->GetGUID()))
            return false;  // no session, no route
        DungeonLeadState& st = sDungeonRouteMgr.State(botAI->GetBot()->GetGUID());
        DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        if (!route)
            return false;
        for (DungeonRouteStep const& s : route->steps)
            if (s.entry == entry)
                return true;
        return false;
    }

    // Always-on structured data collection (no toggle, no dependency on worldserver.conf logger
    // config being right) - one CSV row per event, plain fopen/fprintf so it works the same way
    // on every server. Meant to be attached to a bug report as-is.
    //
    // Real RFC 4180 escaping: every field written by RecordEvent() is already wrapped in literal
    // quotes by its format string, so the only transformation needed here is doubling embedded
    // quotes. Commas/newlines inside a quoted field are valid CSV and are kept as they are.
    std::string CsvEscape(std::string const& s)
    {
        std::string out;
        out.reserve(s.size());
        for (char c : s)
        {
            if (c == '"')
                out += "\"\"";
            else
                out += c;
        }
        return out;
    }

    std::string GroupMemberList(Player* bot)
    {
        std::ostringstream out;
        Group* group = bot->GetGroup();
        if (!group)
            return "";
        bool first = true;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member)
                continue;
            if (!first)
                out << "|";
            first = false;
            out << member->GetName();
        }
        return out.str();
    }

    // Telemetry lines are produced from bot AI updates on any map-update thread; they only go
    // into this bounded buffer (a short lock, no file I/O). The world thread writes them out in
    // FlushTelemetry() - see DungeonTelemetryBuffer.h. 20000 lines is minutes of a busy server.
    DungeonLeadKernel::TelemetryBuffer g_telemetry(20000);

    // Files are opened once, on first write, and kept open for the life of the process. Only the
    // world thread (FlushTelemetry) touches them.
    FILE* OpenPersistent(char const* path, FILE*& handle)
    {
        if (!handle)
            handle = fopen(path, "a");
        return handle;
    }

    FILE* g_sessionsLogFile = nullptr;
    FILE* g_runsLogFile = nullptr;
    FILE* g_debugLogFile = nullptr;
    FILE* g_eventsV2File = nullptr;
    FILE* g_campaignsFile = nullptr;
    DungeonLeadKernel::TelemetrySinkHealth g_sinkHealth;  // world thread only (FlushTelemetry)
    // GuardActiveSessions pass durations since the last heartbeat (world thread only)
    DungeonLeadKernel::DurationWindow g_guardCost;
    // the same passes by section (heartbeat guard_parts_us; world thread only)
    DungeonLeadKernel::GuardParts g_guardParts;

    // Writes the header into a fresh (empty) file the first time it is opened.
    void EnsureHeader(FILE* f, bool& done, char const* header)
    {
        if (done)
            return;
        fseek(f, 0, SEEK_END);
        if (ftell(f) == 0)
            fputs(header, f);
        done = true;
    }

    // Session correlation id: every telemetry row from one "startdungeon" run carries the same
    // value, so a bug report's CSV rows (which interleave every dungeon-lead bot on the whole
    // server) can be grouped back into one run without guessing from timestamps.
    //
    // The CSV files append across restarts, so the counter is seeded from the process start time
    // (seconds since epoch, left-shifted to leave room for up to ~1M runs/second) instead of a
    // fixed 1: two different worldserver processes essentially never hand out the same run_id.
    std::atomic<uint64> g_nextRunId{static_cast<uint64>(time(nullptr)) << 20};
    uint64 NextRunId() { return g_nextRunId.fetch_add(1); }

    // Schema v2 wall_time: UTC, millisecond precision (display/correlation only - event_seq and
    // run_ms are the order).
    std::string WallTimeIso()
    {
        auto const now = std::chrono::system_clock::now();
        time_t const t = std::chrono::system_clock::to_time_t(now);
        int const ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
        struct tm tmBuf {};
#ifdef _WIN32
        gmtime_s(&tmBuf, &t);
#else
        gmtime_r(&t, &tmBuf);
#endif
        char ts[32];
        strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", &tmBuf);
        char out[48];
        snprintf(out, sizeof(out), "%s.%03dZ", ts, ms);
        return out;
    }

    // Everyone else when a member dies: who stood where, alive, mana, health, casting - the healer's
    // distance and state are what a tank death is usually about.
    std::string PartyAtDeath(Group* group, Player* dead)
    {
        std::string out;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || m == dead || m->GetMap() != dead->GetMap())
                continue;
            out += (out.empty() ? "" : ",") +
                   DungeonLeadKernel::JsonLine()
                       .Str("name", m->GetName())
                       .Str("role", PlayerbotAI::IsTank(m) ? "tank" : PlayerbotAI::IsHeal(m) ? "healer" : "dps")
                       .Num("dist", m->GetDistance(dead))
                       .Bool("los", m->IsWithinLOSInMap(dead))
                       .Bool("alive", m->IsAlive())
                       .Num("health_pct", uint32_t(m->GetHealthPct()))
                       .Num("mana_pct", uint32_t(m->GetPowerPct(POWER_MANA)))
                       .Bool("casting", m->IsNonMeleeSpellCast(false))
                       .Num("attackers", uint32_t(m->getAttackers().size()))
                       .Done();
        }
        return "[" + out + "]";
    }

    // The units that beat `member` or hold it on their threat list, for the death evidence: sampled
    // each guard pass, because a dead member's attackers are gone when the death is seen.
    std::vector<DungeonLeadKernel::DeathUnit> SampleDeathUnits(Player* bot, DungeonLeadState const& st, Player* member)
    {
        std::vector<DungeonLeadKernel::DeathUnit> units;
        auto add = [&](Creature* c, bool beating)
        {
            if (!c || !c->IsAlive() || DungeonLeadKernel::StuckIgnored(st.stuckIgnored, c->GetGUID().GetRawValue()))
                return;
            uint64 const id = c->GetGUID().GetRawValue();
            if (std::any_of(units.begin(), units.end(), [id](DungeonLeadKernel::DeathUnit const& u) { return u.id == id; }))
                return;
            DungeonLeadKernel::DeathUnit u;
            u.id = id;
            u.entry = c->GetEntry();
            u.name = c->GetName();
            u.distAnchor = st.anchorSet ? c->GetExactDist(st.anchorX, st.anchorY, st.anchorZ) : -1.0f;
            u.beating = beating;
            units.push_back(u);
        };
        for (Unit* a : member->getAttackers())
            add(a ? a->ToCreature() : nullptr, true);
        for (ObjectGuid const& g : st.fightUnits)
        {
            if (units.size() >= 3 * DungeonLeadKernel::kDeathUnitsCap)
                break;
            Creature* c = ObjectAccessor::GetCreature(*bot, g);
            if (c && c->IsAlive() && c->GetThreatMgr().IsThreatenedBy(member))
                add(c, false);
        }
        return DungeonLeadKernel::CapDeathUnits(units);
    }

    // What each healer (at most two) is casting and at whom.
    std::vector<DungeonLeadState::HealerCastNote> SampleHealerCasts(Player* bot, Group* group)
    {
        std::vector<DungeonLeadState::HealerCastNote> out;
        for (GroupReference* ref = group->GetFirstMember(); ref && out.size() < 2; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || m->GetMapId() != bot->GetMapId() || !PlayerbotAI::IsHeal(m))
                continue;
            DungeonLeadState::HealerCastNote note;
            note.name = m->GetName();
            note.alive = m->IsAlive();
            note.manaPct = uint32(m->GetPowerPct(POWER_MANA));
            Spell const* spell = m->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if (!spell)
                spell = m->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            if (spell)
            {
                note.spell = uint32(spell->m_spellInfo->Id);
                note.target = spell->m_targets.GetUnitTargetGUID();
                if (!note.target.IsEmpty())
                    if (Unit* t = ObjectAccessor::GetUnit(*bot, note.target))
                        note.targetName = t->GetName();
            }
            out.push_back(note);
        }
        return out;
    }

    std::string HealerCastsJson(std::vector<DungeonLeadState::HealerCastNote> const& notes, ObjectGuid dead, uint32 ageMs,
                                char const* when)
    {
        std::string out;
        for (DungeonLeadState::HealerCastNote const& n : notes)
            out += (out.empty() ? "" : ",") +
                   DungeonLeadKernel::JsonLine()
                       .Str("when", when)
                       .Str("name", n.name)
                       .Bool("alive", n.alive)
                       .Num("spell", n.spell)
                       .Str("target", n.targetName)
                       .Bool("on_member", !n.target.IsEmpty() && n.target == dead)
                       .Num("mana_pct", n.manaPct)
                       .Num("age_ms", ageMs)
                       .Done();
        return out;
    }

    // The member's health over the last kHealthWindowMs: [[ms before the death was seen, health %], ...].
    std::string HealthTraceJson(DungeonLeadKernel::HealthRing const& ring, uint32 now)
    {
        std::string out;
        for (DungeonLeadKernel::HealthSample const& s : ring.Recent(now, DungeonLeadKernel::kHealthWindowMs))
            out += (out.empty() ? "" : ",") + ("[" + std::to_string(uint32(now - s.ts)) + "," + std::to_string(uint32(s.pct)) + "]");
        return "[" + out + "]";
    }

    // The refused pickups that are due: how long each lasted and what became of the member it was
    // about and of the unit.
    void ReportHeldPickups(PlayerbotAI* botAI, DungeonLeadState& st, Group* group, uint32 now)
    {
        Player* bot = botAI->GetBot();
        std::vector<std::pair<DungeonLeadKernel::HeldPickup, DungeonLeadKernel::HoldReportWhy>> due;
        {
            std::lock_guard<std::mutex> lock(st.holdBook->mtx);
            due = st.holdBook->ledger.TakeDue(now, st.fightId, !st.fightUnits.empty());
        }
        for (auto const& [h, why] : due)
        {
            DungeonLeadKernel::JsonLine j;
            j.Num("fight_id", h.fightId)
                .Str("why", DungeonLeadKernel::ToString(why))
                .Str("unit", h.unitName)
                .Num("entry", h.unitEntry)
                .Num("hold_ms", uint32(h.lastMs - h.firstMs))
                .Num("age_ms", uint32(now - h.firstMs))
                .Num("refusals", h.refusals);
            if (h.victimId)
            {
                Player* victim = nullptr;
                for (GroupReference* ref = group->GetFirstMember(); ref && !victim; ref = ref->next())
                    if (Player* m = ref->GetSource(); m && m->GetGUID().GetRawValue() == h.victimId)
                        victim = m;
                j.Str("victim", h.victimName)
                    .Num("victim_died_after_ms", h.victimDiedAfterMs)
                    .Bool("victim_alive", victim && victim->IsAlive())
                    .Num("victim_health_pct", victim && victim->IsAlive() ? int32(victim->GetHealthPct()) : -1);
            }
            Creature* unit = ObjectAccessor::GetCreature(*bot, ObjectGuid(h.unitId));
            j.Bool("unit_alive", unit && unit->IsAlive())
                .Num("unit_health_pct", unit && unit->IsAlive() ? int32(unit->GetHealthPct()) : -1);
            DungeonLead::RecordEventV2(botAI, "pickup_hold_end", j.Done());
        }
    }

    std::string DeathUnitsJson(DungeonLeadState const& st, std::vector<DungeonLeadKernel::DeathUnit> const& units)
    {
        std::string out;
        for (DungeonLeadKernel::DeathUnit const& u : units)
        {
            ObjectGuid const g(u.id);
            out += (out.empty() ? "" : ",") +
                   DungeonLeadKernel::JsonLine()
                       .Str("name", u.name)
                       .Num("entry", u.entry)
                       .Num("dist_anchor", u.distAnchor)
                       .Bool("in_plan", g == st.targetPrimary || g == st.targetSecondary || g == st.targetThird || g == st.targetCc)
                       .Bool("beating", u.beating)
                       .Done();
        }
        return "[" + out + "]";
    }

    // The followers that lag behind the leader (beyond kFarFollowerDist) for position samples: who,
    // how far, in sight, and what they are doing - a tank that pulls with the healer 80 yd back is
    // a different problem from one pulling with the party at its heels.
    constexpr float kFarFollowerDist = 30.0f;
    std::string FarFollowers(Player* leader)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return "[]";
        std::string out;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || m == leader || m->GetMap() != leader->GetMap() || m->GetDistance(leader) <= kFarFollowerDist)
                continue;
            out += (out.empty() ? "" : ",") +
                   DungeonLeadKernel::JsonLine()
                       .Str("name", m->GetName())
                       .Str("role", PlayerbotAI::IsTank(m) ? "tank" : PlayerbotAI::IsHeal(m) ? "healer" : "dps")
                       .Num("dist", m->GetDistance(leader))
                       .Num("x", m->GetPositionX())
                       .Num("y", m->GetPositionY())
                       .Num("z", m->GetPositionZ())
                       .Bool("los", m->IsWithinLOSInMap(leader))
                       .Bool("alive", m->IsAlive())
                       .Bool("moving", m->isMoving())
                       .Bool("sitting", m->getStandState() != UNIT_STAND_STATE_STAND)
                       .Bool("in_combat", m->IsInCombat())
                       .Num("motion", uint32_t(m->GetMotionMaster()->GetCurrentMovementGeneratorType()))
                       .Done();
        }
        return "[" + out + "]";
    }

    // A unit for v2 payloads: identity and where it stands now.
    std::string UnitJson(Unit const* u)
    {
        DungeonLeadKernel::JsonLine j;
        j.Str("guid", std::to_string(u->GetGUID().GetCounter()));
        // the world DB spawn (creature.guid) - the instance's own GUID counter is per run
        if (Creature const* c = u->ToCreature())
            j.Num("spawn", uint32_t(c->GetSpawnId()));
        j.Num("entry", uint32_t(u->GetEntry()))
            .Str("name", u->GetName())
            .Num("x", u->GetPositionX())
            .Num("y", u->GetPositionY())
            .Num("z", u->GetPositionZ());
        return j.Done();
    }

    // What the leader of a fight is after and where it is going: the unit it attacks, the kind of movement it is in and where
    // that movement ends. Read with the positions, a tank that runs past its target shows which of the two sent it there.
    void AddFightMove(DungeonLeadKernel::JsonLine& line, Player* bot)
    {
        if (Unit const* victim = bot->GetVictim())
            line.Raw("attacks", UnitJson(victim)).Num("attacks_dist", bot->GetExactDist(victim));
        line.Num("motion", uint32_t(bot->GetMotionMaster()->GetCurrentMovementGeneratorType()));
        if (!bot->movespline->Finalized())
        {
            auto const dest = bot->movespline->FinalDestination();
            line.Num("dest_x", dest.x).Num("dest_y", dest.y).Num("dest_z", dest.z);
        }
    }

    // One schema v2 event line (docs/telemetry-schema-v2.md): the envelope from the session state
    // and the leader, then the payload - "detail" (the v1 free text, when there is one) plus the
    // members of `payload`.
    // The route's scope as payload fields - "scope" and the unmodeled rows by name.
    std::string RouteScopeJson(DungeonRoute const& route)
    {
        std::vector<std::string> const unmodeled = route.UnmodeledSteps();
        std::string arr = "[";
        for (size_t i = 0; i < unmodeled.size(); ++i)
            arr += (i ? ",\"" : "\"") + DungeonLeadKernel::JsonEscape(unmodeled[i]) + "\"";
        arr += "]";
        return DungeonLeadKernel::JsonLine().Str("scope", ToString(route.Scope())).Raw("unmodeled", arr).Done();
    }

    // The leader part of a v2 line: the live bot, or (for a leader that has left the world) what the
    // session last knew of it.
    struct LeaderEnvelope
    {
        uint32 mapId = 0, instanceId = 0;
        std::string guid, name;
        float x = 0.f, y = 0.f, z = 0.f, o = 0.f;
        bool alive = false;
    };

    std::string BuildV2Line(LeaderEnvelope const& leader, DungeonLeadState& st, std::string const& event,
                            std::string const* detail, std::string const& payload);

    std::string BuildV2Line(Player* bot, DungeonLeadState& st, std::string const& event, std::string const* detail,
                            std::string const& payload)
    {
        LeaderEnvelope e;
        e.mapId = bot->GetMapId();
        e.instanceId = bot->GetInstanceId();
        e.guid = std::to_string(bot->GetGUID().GetCounter());
        e.name = bot->GetName();
        e.x = bot->GetPositionX();
        e.y = bot->GetPositionY();
        e.z = bot->GetPositionZ();
        e.o = bot->GetOrientation();
        e.alive = bot->IsAlive();
        return BuildV2Line(e, st, event, detail, payload);
    }

    std::string BuildV2Line(LeaderEnvelope const& leader, DungeonLeadState& st, std::string const& event,
                            std::string const* detail, std::string const& payload)
    {
        using DungeonLeadKernel::JsonLine;
        DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        std::string p = "{";
        if (detail)
            p += "\"detail\":\"" + DungeonLeadKernel::JsonEscape(*detail) + "\"";
        if (payload.size() > 2)
        {
            if (detail)
                p += ",";
            p += payload.substr(1, payload.size() - 2);
        }
        p += "}";

        // Liveness counts progress events only; a fight's own watch counts fewer still.
        if (DungeonLeadKernel::LivenessCountsEvent(event))
            st.lastEventTs = getMSTime();
        if (DungeonLeadKernel::FightCountsEvent(event))
            st.fightEventTs = getMSTime();
        JsonLine j;
        j.Num("schema_version", int32_t(DungeonLeadKernel::kTelemetrySchemaVersion))
            .Num("event_seq", uint32_t(++st.eventSeq))
            .Str("event_type", event)
            .Str("run_id", std::to_string(st.runId))
            .Str("campaign_id", st.campaignId)
            .Str("scenario_id", st.scenarioId)
            .Str("wall_time", WallTimeIso())
            .Num("run_ms", uint32_t(st.sessionStartTs ? GetMSTimeDiffToNow(st.sessionStartTs) : 0))
            .Open("build")
            .Str("commit_sha", DUNGEONLEAD_COMMIT_SHA)
            .Str("module_version", DUNGEONLEAD_MODULE_VERSION)
            .Str("context_id", DungeonLead::Context().Id())
            .Close()
            .Open("dungeon")
            .Num("lfg_id", uint32_t(st.lfgId))
            .Str("name", route ? route->name : "")
            .Num("map_id", uint32_t(leader.mapId))
            .Num("instance_id", uint32_t(leader.instanceId))
            .Close()
            .Open("leader")
            .Str("guid", leader.guid)
            .Str("name", leader.name)
            .Num("x", leader.x)
            .Num("y", leader.y)
            .Num("z", leader.z)
            .Num("o", leader.o)
            .Bool("alive", leader.alive)
            .Close()
            .Str("state", DungeonLeadKernel::ToString(st.state))
            .Num("step", uint32_t(st.stepIndex))
            .Num("pack_id", uint32_t(st.packId))
            .Open("outcome")
            .Str("outcome", ToString(st.outcome))
            .Str("failure_domain", ToString(st.failureDomain))
            .Str("failure_reason", ToString(st.failureReason))
            .Close()
            .Raw("payload", p);
        return j.Done() + "\n";
    }

    std::string FormatLogTimestamp()
    {
        time_t now = time(nullptr);
        struct tm tmBuf {};
#ifdef _WIN32
        localtime_s(&tmBuf, &now);
#else
        localtime_r(&now, &tmBuf);
#endif
        char ts[32];
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmBuf);
        return ts;
    }

    // "startdungeon"/"stopdungeon" exact session restore: snapshot each follower's formation and
    // active strategies before dungeon-lead touches them, so stopping the run can put them back
    // exactly instead of to a generic default (chaos formation, whatever strategies happened to
    // still be set after dungeon-lead's own +/- deltas).
    DungeonLeadMemberSnapshot SnapshotMember(Player* member, PlayerbotAI* memberAI)
    {
        DungeonLeadMemberSnapshot snap;
        snap.guid = member->GetGUID();
        // a bot that a hold after an earlier session keeps still is snapshotted as it was before the hold
        DungeonLead::DrownGuardReleaseHold(member);
        if (memberAI->GetAiObjectContext())
            if (FormationValue* fv = dynamic_cast<FormationValue*>(
                    memberAI->GetAiObjectContext()->GetValue<Formation*>("formation")))
                snap.formation = fv->Save();
        snap.nonCombatStrategies = memberAI->GetStrategies(BOT_STATE_NON_COMBAT);
        snap.combatStrategies = memberAI->GetStrategies(BOT_STATE_COMBAT);
        snap.deadStrategies = memberAI->GetStrategies(BOT_STATE_DEAD);
        return snap;
    }

    // Builds a ChangeStrategy delta ("+missing,-extra") that turns `current` into `target`, empty
    // if they already match.
    std::string StrategyDelta(std::vector<std::string> const& current, std::vector<std::string> const& target)
    {
        std::string delta;
        for (std::string const& name : target)
            if (std::find(current.begin(), current.end(), name) == current.end())
                delta += "+" + name + ",";
        for (std::string const& name : current)
            if (std::find(target.begin(), target.end(), name) == target.end())
                delta += "-" + name + ",";
        if (!delta.empty())
            delta.pop_back();  // trailing comma
        return delta;
    }

    void RestoreMember(PlayerbotAI* memberAI, DungeonLeadMemberSnapshot const& snap)
    {
        std::string delta = StrategyDelta(memberAI->GetStrategies(BOT_STATE_NON_COMBAT), snap.nonCombatStrategies);
        if (!delta.empty())
            memberAI->ChangeStrategy(delta, BOT_STATE_NON_COMBAT);

        delta = StrategyDelta(memberAI->GetStrategies(BOT_STATE_COMBAT), snap.combatStrategies);
        if (!delta.empty())
            memberAI->ChangeStrategy(delta, BOT_STATE_COMBAT);

        delta = StrategyDelta(memberAI->GetStrategies(BOT_STATE_DEAD), snap.deadStrategies);
        if (!delta.empty())
            memberAI->ChangeStrategy(delta, BOT_STATE_DEAD);

        if (!snap.formation.empty() && memberAI->GetAiObjectContext())
            if (FormationValue* fv = dynamic_cast<FormationValue*>(
                    memberAI->GetAiObjectContext()->GetValue<Formation*>("formation")))
                if (fv->Save() != snap.formation)
                    fv->Load(snap.formation);
    }

    // Restore every snapshot we actually own, resolved by GUID rather than live GroupReference
    // traversal. This lets a member be restored after it already left the leader's group, and lets
    // a hard-disconnected leader's followers still be restored even though the leader's own
    // PlayerbotAI no longer exists to drive the restore from (GuardActiveSessions' hard-disconnect
    // branch).
    void RestoreSessionFollowers(std::vector<DungeonLeadMemberSnapshot> const& snapshots, ObjectGuid excludeGuid)
    {
        for (DungeonLeadMemberSnapshot const& snap : snapshots)
        {
            if (snap.guid == excludeGuid)
                continue;
            Player* member = ObjectAccessor::FindPlayer(snap.guid);
            if (!member || !member->IsInWorld())
                continue;
            DungeonLead::PetHold::Forget(member);  // a pet's stance that was held is put back
            // Restoring by GUID instead of live group membership (the whole point of this
            // function) opens one new hole: this GUID may since have left our group and joined a
            // DIFFERENT, still-active dungeon-lead session (another tank picked it up as a
            // follower). Our stale snapshot would stomp that session's own overrides mid-run.
            // Sessions are keyed by their leader's GUID, so "is there an active session for the
            // group this member is in RIGHT NOW, led by someone other than us" is exactly the
            // check: skip if so, it owns this member's AI state now, not us.
            if (Group* currentGroup = member->GetGroup())
            {
                ObjectGuid const currentLeader = currentGroup->GetLeaderGUID();
                if (currentLeader != excludeGuid && sDungeonRouteMgr.HasState(currentLeader) &&
                    DungeonLeadKernel::IsActive(sDungeonRouteMgr.State(currentLeader).state))
                    continue;
            }
            PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
            if (!memberAI || !memberAI->GetAiObjectContext())
                continue;
            RestoreMember(memberAI, snap);
        }
    }

    // The actual desired strategy state for an active dungeon-lead session: followers on "leader"
    // formation with +follow/+cc, the leader itself on +dungeon lead/+dungeon lead pull/+cc/+mark rti; nobody loots.
    // Safe to call repeatedly - both at "startdungeon" itself and from the reconciliation loop
    // (GuardActiveSessions) that keeps reasserting it for as long as the session is active - but
    // NOT a free no-op upstream: ChangeStrategy()/FormationValue::Load() remove and reinitialize
    // engines even when the desired state already matches.
    // logWipeDetection: only meaningful when called from the reconciliation loop (GuardActiveSessions)
    // - checks and logs, per bot, whether it actually needed fixing, and mutates ONLY the pieces
    // (formation / follower strategy / leader strategy) that did, so a healed external reset is
    // directly observable in the log and a stable session doesn't pay for engine rebuilds every ~2s.
    // Off at "startdungeon" itself, where everyone is expected to need the full application anyway.
    void ApplyLeaderFollowerStrategies(PlayerbotAI* botAI, Group* group, bool logWipeDetection = false)
    {
        Player* bot = botAI->GetBot();
        bool const keepAvoidAoe = DungeonLeadKernel::SessionKeepsAvoidAoe(sDungeonLeadConfig.dungeonLeadAvoidAoe,
                                                                         sPlayerbotAIConfig.AutoAvoidAoe);
        bool const heroicMap = bot->GetMap() && bot->GetMap()->IsHeroic();
        // the strategy that casts a plan's orders (and a root or snare of the flee guard) and the one that keeps the party away from
        // held units are on the party's bots in any dungeon where the plan for the units that join a fight (CcExtras) or the flee
        // guard works: the orders and the stop are theirs to carry out
        bool const keepCcOpen = DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcOpen, heroicMap) ||
                                sDungeonLeadConfig.dungeonLeadCcExtras || sDungeonLeadConfig.dungeonLeadFleeGuard;
        bool const keepCcHold = DungeonLeadKernel::CcHoldCovers(sDungeonLeadConfig.dungeonLeadCcHold, heroicMap) ||
                                sDungeonLeadConfig.dungeonLeadCcExtras || sDungeonLeadConfig.dungeonLeadNoFear;
        bool const keepInterrupts = DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadInterrupts, heroicMap);
        // the trap's order calls the pet hold's strategy too: its pet stays passive while the order lasts
        bool const keepPetHold = DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadPetHold, heroicMap) ||
                                 DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcTrap, heroicMap);
        // The owned sets of a bot in this setting (the switches above, its class, its role), kept by the session: they are
        // the same on every pass, and building them (vector copies, a context look-up per name) was the dear part of
        // the check. What the bot has is read on every pass below, as before. Without a session the sets are built each time.
        using namespace DungeonLeadKernel;
        DungeonLeadState* const session = sDungeonRouteMgr.HasState(bot->GetGUID()) ? &sDungeonRouteMgr.State(bot->GetGUID()) : nullptr;
        StrategySetMemo scratch;
        auto const setFor = [&](PlayerbotAI* ai, Player* who, bool leaderRole) -> StrategySetMemo const&
        {
            uint32 const key = StrategySetKey(keepAvoidAoe, keepCcOpen, keepCcHold, keepInterrupts, keepPetHold,
                                              sDungeonLeadConfig.dungeonLeadConeDodge != kConeDodgeOff, uint32(who->getClass()),
                                              leaderRole);
            if (session)
            {
                auto const found = session->strategySets.find(key);
                if (found != session->strategySets.end())
                    return found->second;
            }
            auto const canCreate = [ai](char const* n) { return ai->GetAiObjectContext()->GetStrategy(n) != nullptr; };
            StrategySetMemo built;
            built.nonCombat = AvailableStrategies(
                WithPetHold(leaderRole ? LeaderNonCombatStrategies()
                                       : WithCcOpen(FollowerNonCombatStrategies(), keepCcOpen),
                            keepPetHold),
                canCreate);
            built.combat = AvailableStrategies(
                WithPetHold(WithInterrupts(
                    WithCcHold(WithCcOpen(WithConeDodge(WithAvoidAoe(leaderRole ? LeaderCombatStrategies(uint32(who->getClass()))
                                                                                : WithFightHolds(FollowerCombatStrategies(),
                                                                                                 sDungeonLeadConfig.dungeonLeadThreatHold,
                                                                                                 sDungeonLeadConfig.dungeonLeadMeleeStand),
                                                                     keepAvoidAoe),
                                                        sDungeonLeadConfig.dungeonLeadConeDodge), keepCcOpen), keepCcHold),
                    keepInterrupts), keepPetHold), canCreate);
            built.dead = AvailableStrategies(DeadStrategies(), canCreate);
            if (!session)
            {
                scratch = std::move(built);
                return scratch;
            }
            return session->strategySets.emplace(key, std::move(built)).first->second;
        };
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == bot || DungeonLead::IsSimulatedPlayer(member))
                continue;  // a (simulated) player keeps its own strategies
            PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
            if (!memberAI || !memberAI->GetAiObjectContext())
                continue;

            FormationValue* fv = dynamic_cast<FormationValue*>(
                memberAI->GetAiObjectContext()->GetValue<Formation*>("formation"));
            // Each owned component on its own - formation, non-combat and combat strategies - and
            // only when its own wiped flag says so (ChangeStrategy()/fv->Load() are not free
            // no-ops). Only what differs is changed: a follower that lost just "cc" or got "rpg"
            // back is repaired. startdungeon itself (logWipeDetection=false) applies everything.
            using namespace DungeonLeadKernel;
            auto has = [memberAI](BotState state) {
                return [memberAI, state](char const* n) { return memberAI->HasStrategy(n, state); };
            };
            StrategySetMemo const& followerSet = setFor(memberAI, member, /*leaderRole*/ false);
            std::vector<OwnedStrategy> const& followerNonCombat = followerSet.nonCombat;
            std::vector<OwnedStrategy> const& followerCombat = followerSet.combat;
            std::vector<OwnedStrategy> const& followerDead = followerSet.dead;
            bool const formationWiped = fv && fv->Save() != "leader";
            std::string const nonCombat = logWipeDetection
                ? StrategyDelta(followerNonCombat, has(BOT_STATE_NON_COMBAT))
                : StrategyAll(followerNonCombat);
            std::string const combat = logWipeDetection
                ? StrategyDelta(followerCombat, has(BOT_STATE_COMBAT))
                : StrategyAll(followerCombat);
            std::string const dead = logWipeDetection
                ? StrategyDelta(followerDead, has(BOT_STATE_DEAD))
                : StrategyAll(followerDead);
            if (logWipeDetection && (formationWiped || !nonCombat.empty() || !combat.empty() || !dead.empty()))
            {
                LOG_INFO("playerbots.dungeonlead",
                         "[DungeonLead] follower {} drifted from the session's strategies (external AI "
                         "reset) - restoring formation={} non_combat='{}' combat='{}'",
                         member->GetName(), formationWiped, nonCombat, combat);
                DungeonLead::RecordEvent(botAI, "strategy_restored",
                                         "follower=" + member->GetName() + " formation=" + (formationWiped ? "1" : "0") +
                                             " non_combat=" + nonCombat + " combat=" + combat);
            }
            if (fv && (!logWipeDetection || formationWiped))
                fv->Load("leader");
            // -new rpg/-rpg: upstream's RPG wandering teleports a bot to its RPG destination when
            // it can't walk there (NewRpgBaseAction::MoveFarTo) - from inside an instance that
            // means out of the dungeon. Restored with the snapshot at Stop().
            // -loot: see the leader below - a looting follower can wander off to old corpses and
            // hold every pull on "group too spread".
            if (!nonCombat.empty())
                memberAI->ChangeStrategy(nonCombat, BOT_STATE_NON_COMBAT);
            if (!combat.empty())
                memberAI->ChangeStrategy(combat, BOT_STATE_COMBAT);
            // "dungeon lead run back": the session decides when a dead bot releases and walks its ghost
            // back to the portal (DungeonLead::RunBackMembers); upstream's corpse run stays off then.
            if (!dead.empty())
                memberAI->ChangeStrategy(dead, BOT_STATE_DEAD);
        }
        // The leader's two engines, same per-component check. HasStrategy("dungeon lead", ...) on
        // the non-combat engine mirrors DungeonLead::IsOn exactly (see its declaration).
        using namespace DungeonLeadKernel;
        auto leaderHas = [botAI](BotState state) {
            return [botAI, state](char const* n) { return botAI->HasStrategy(n, state); };
        };
        StrategySetMemo const& leaderSet = setFor(botAI, bot, /*leaderRole*/ true);
        std::vector<OwnedStrategy> const& ownNonCombat = leaderSet.nonCombat;
        std::vector<OwnedStrategy> const& ownCombat = leaderSet.combat;
        std::vector<OwnedStrategy> const& ownDead = leaderSet.dead;
        std::string const leaderNonCombat = logWipeDetection
            ? StrategyDelta(ownNonCombat, leaderHas(BOT_STATE_NON_COMBAT))
            : StrategyAll(ownNonCombat);
        std::string const leaderCombat = logWipeDetection
            ? StrategyDelta(ownCombat, leaderHas(BOT_STATE_COMBAT))
            : StrategyAll(ownCombat);
        std::string const leaderDead = logWipeDetection
            ? StrategyDelta(ownDead, leaderHas(BOT_STATE_DEAD))
            : StrategyAll(ownDead);
        if (logWipeDetection && (!leaderNonCombat.empty() || !leaderCombat.empty()))
        {
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead] leader {} drifted from its own strategies (external AI reset) - "
                     "restoring non_combat='{}' combat='{}'", bot->GetName(), leaderNonCombat, leaderCombat);
            DungeonLead::RecordEvent(botAI, "strategy_restored", "leader=" + std::string(bot->GetName()) +
                                                                     " non_combat=" + leaderNonCombat +
                                                                     " combat=" + leaderCombat);
        }
        // -loot: upstream's loot actions outrank "dungeon lead next" (5-8 vs 3.5), so the leader
        // would walk to every corpse before moving on, even back to old ones far behind. Keys are
        // looted by the interaction steps themselves. Restored at Stop().
        if (!leaderNonCombat.empty())
            botAI->ChangeStrategy(leaderNonCombat, BOT_STATE_NON_COMBAT);
        if (!leaderCombat.empty())
            botAI->ChangeStrategy(leaderCombat, BOT_STATE_COMBAT);
        if (!leaderDead.empty())
            botAI->ChangeStrategy(leaderDead, BOT_STATE_DEAD);
    }

    // Equivalent to PositionsResetAction::ResetReturnPosition()/ResetStayPosition() (see
    // ChatShortcutActions.cpp) reimplemented as a free function: StartSession() is shared between
    // the chat-command Action (which has that base class) and the AutoBot Canary controller (a
    // plain namespace function, no Action to inherit it from). Same AiObjectContext "position"
    // value both ways - a leftover stay/return position (e.g. from RPG wandering right before the
    // canary controller picked this bot) must not fight the leader's own movement.
    void ResetPositions(PlayerbotAI* botAI)
    {
        PositionMap& posMap = botAI->GetAiObjectContext()->GetValue<PositionMap&>("position")->Get();
        for (char const* key : {"return", "stay"})
        {
            PositionInfo pos = posMap[key];
            pos.Reset();
            posMap[key] = pos;
        }
    }
}

void DungeonLead::RecordEvent(PlayerbotAI* botAI, std::string const& event, std::string const& detail,
                              std::string const& payload)
{
    Player* bot = botAI->GetBot();
    if (!sDungeonRouteMgr.HasState(bot->GetGUID()))
        return;  // an event belongs to a run; a bot without a session has none
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    Player* master = botAI->GetMaster();
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;

    // Columns after failure_reason are optional; older files lack them.
    std::ostringstream line;
    line << FormatLogTimestamp() << "," << st.runId << ",\"" << CsvEscape(master ? master->GetName() : "?")
         << "\"," << st.lfgId << ",\"" << CsvEscape(route ? route->name : "?") << "\",\""
         << CsvEscape(bot->GetName()) << "\",\"" << CsvEscape(GroupMemberList(bot)) << "\",\"" << CsvEscape(event)
         << "\",\"" << CsvEscape(detail) << "\",\"" << ToString(st.outcome) << "\",\"" << ToString(st.failureDomain)
         << "\",\"" << ToString(st.failureReason) << "\"," << bot->GetMapId() << "," << bot->GetInstanceId() << ",\""
         << DungeonLeadKernel::ToString(st.state) << "\"," << st.stepIndex << "," << st.packId << "\n";
    g_telemetry.Push(DungeonLeadKernel::TelemetryFile::Sessions, line.str());
    g_telemetry.Push(DungeonLeadKernel::TelemetryFile::EventsV2, BuildV2Line(bot, st, event, &detail, payload));
}

void DungeonLead::RecordEventV2(PlayerbotAI* botAI, std::string const& event, std::string const& payload)
{
    Player* bot = botAI->GetBot();
    if (!sDungeonRouteMgr.HasState(bot->GetGUID()))
        return;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    g_telemetry.Push(DungeonLeadKernel::TelemetryFile::EventsV2, BuildV2Line(bot, st, event, nullptr, payload));
}

void DungeonLead::RecordRunEventAfterSession(ObjectGuid tank, DungeonRunTag& tag, std::string const& event,
                                             std::string const& payload)
{
    Player* bot = ObjectAccessor::FindPlayer(tank);
    // the session's state is still there (a handback in flight): its numbering continues
    if (sDungeonRouteMgr.HasState(tank))
    {
        DungeonLeadState& live = sDungeonRouteMgr.State(tank);
        if (live.runId == tag.runId)
        {
            std::string line;
            if (bot && bot->IsInWorld())
                line = BuildV2Line(bot, live, event, nullptr, payload);
            else
            {
                LeaderEnvelope e;
                e.mapId = live.mapId;
                e.instanceId = live.instanceId;
                e.guid = std::to_string(tank.GetCounter());
                e.name = live.tankName;
                line = BuildV2Line(e, live, event, nullptr, payload);
            }
            tag.eventSeq = live.eventSeq;
            g_telemetry.Push(DungeonLeadKernel::TelemetryFile::EventsV2, line);
            return;
        }
    }
    DungeonLeadState scratch;
    scratch.runId = tag.runId;
    scratch.eventSeq = tag.eventSeq;
    scratch.campaignId = tag.campaignId;
    scratch.scenarioId = tag.scenarioId;
    scratch.tankName = tag.tankName;
    scratch.lfgId = tag.lfgId;
    scratch.mapId = tag.mapId;
    scratch.instanceId = tag.instanceId;
    scratch.sessionStartTs = tag.sessionStartTs;
    scratch.stepIndex = tag.stepIndex;
    scratch.packId = tag.packId;
    scratch.state = tag.state;
    scratch.outcome = tag.outcome;
    scratch.failureDomain = tag.failureDomain;
    scratch.failureReason = tag.failureReason;
    std::string line;
    if (bot && bot->IsInWorld())
        line = BuildV2Line(bot, scratch, event, nullptr, payload);
    else
    {
        LeaderEnvelope e;
        e.mapId = tag.mapId;
        e.instanceId = tag.instanceId;
        e.guid = std::to_string(tank.GetCounter());
        e.name = tag.tankName;
        if (tag.positionKnown)
        {
            e.x = tag.x;
            e.y = tag.y;
            e.z = tag.z;
        }
        line = BuildV2Line(e, scratch, event, nullptr, payload);
    }
    tag.eventSeq = scratch.eventSeq;
    g_telemetry.Push(DungeonLeadKernel::TelemetryFile::EventsV2, line);
}

void DungeonLead::SamplePosition(PlayerbotAI* botAI, DungeonLeadState& st)
{
    Player* bot = botAI->GetBot();
    DungeonLeadKernel::PositionSampleFacts f;
    f.haveLast = st.sampleHave;
    f.lastX = st.sampleX;
    f.lastY = st.sampleY;
    f.lastZ = st.sampleZ;
    f.msSinceLast = st.sampleTs ? GetMSTimeDiffToNow(st.sampleTs) : 0;
    f.x = bot->GetPositionX();
    f.y = bot->GetPositionY();
    f.z = bot->GetPositionZ();
    f.stateChanged = st.sampleState != st.state;
    f.stepChanged = st.sampleStep != st.stepIndex;
    if (!DungeonLeadKernel::ShouldSamplePosition(f))
        return;
    st.sampleHave = true;
    st.sampleX = f.x;
    st.sampleY = f.y;
    st.sampleZ = f.z;
    st.sampleTs = getMSTime();
    st.sampleState = st.state;
    st.sampleStep = st.stepIndex;
    DungeonLeadKernel::JsonLine line;
    line.Bool("moving", bot->isMoving()).Bool("in_combat", bot->IsInCombat()).Raw("far_followers", FarFollowers(bot));
    if (bot->IsInCombat())
        AddFightMove(line, bot);
    RecordEventV2(botAI, "position_sample", line.Done());
}

namespace
{
    // Up to three units the leader is in combat with (combat references), nearest first: who keeps
    // the combat flag up when no enemy is in reach.
    std::string CombatRefsJson(Player* bot)
    {
        std::vector<std::pair<float, Unit*>> refs;
        for (auto const& [guid, ref] : bot->GetCombatManager().GetPvECombatRefs())
            if (Unit* other = ref->GetOther(bot))
                refs.emplace_back(other->IsInMap(bot) ? bot->GetDistance(other) : -1.0f, other);
        // off-map references (distance -1) last
        std::sort(refs.begin(), refs.end(), [](auto const& a, auto const& b) {
            return (a.first < 0.0f) != (b.first < 0.0f) ? b.first < 0.0f : a.first < b.first;
        });
        std::string out = "[";
        for (std::size_t i = 0; i < refs.size() && i < 3; ++i)
        {
            Unit* u = refs[i].second;
            Creature* c = u->ToCreature();
            if (i)
                out += ",";
            out += DungeonLeadKernel::JsonLine()
                       .Raw("unit", UnitJson(u))
                       .Num("distance", refs[i].first)
                       .Bool("alive", u->IsAlive())
                       .Bool("evading", c && c->IsInEvadeMode())
                       .Bool("has_victim", u->GetVictim() != nullptr)
                       .Done();
        }
        return out + "]";
    }

    // The enemies that hold a fight: what the living party members in combat fight - their victim,
    // their attackers and their combat references - on the leader's map and within the reach that
    // makes a combat flag count (DungeonLeadKernel::EnemyCounts). Reads only, a real player's
    // character included.
    struct FightScan
    {
        std::vector<Unit*> enemies;
        std::string members;  // JSON array: each member in combat and how many enemies it has
    };

    FightScan ScanFight(Player* leader)
    {
        FightScan scan;
        // units the session left out of its combat rule (DungeonStuckEnemy) hold no fight here either
        static std::vector<DungeonLeadKernel::StuckIgnoreEntry> const none;
        std::vector<DungeonLeadKernel::StuckIgnoreEntry> const& ignored =
            sDungeonRouteMgr.HasState(leader->GetGUID()) ? sDungeonRouteMgr.State(leader->GetGUID()).stuckIgnored : none;
        auto const visit = [&](Player* member)
        {
            if (!member || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != leader->GetMap() ||
                !member->IsInCombat())
                return;
            std::vector<Unit*> mine;
            auto const add = [&](Unit* unit)
            {
                if (!unit || !unit->IsInWorld() || !unit->IsAlive() || unit->GetTypeId() == TYPEID_PLAYER ||
                    unit->GetMap() != member->GetMap() || !DungeonLeadKernel::EnemyCounts(true, member->GetDistance(unit)) ||
                    DungeonLeadKernel::StuckIgnored(ignored, unit->GetGUID().GetRawValue()))
                    return;
                if (std::find(mine.begin(), mine.end(), unit) == mine.end())
                    mine.push_back(unit);
            };
            add(member->GetVictim());
            for (Unit* attacker : member->getAttackers())
                add(attacker);
            for (auto const& [guid, ref] : member->GetCombatManager().GetPvECombatRefs())
                add(ref->GetOther(member));
            for (Unit* unit : mine)
                if (std::find(scan.enemies.begin(), scan.enemies.end(), unit) == scan.enemies.end())
                    scan.enemies.push_back(unit);
            if (!scan.members.empty())
                scan.members += ",";
            scan.members += DungeonLeadKernel::JsonLine()
                                .Str("name", member->GetName())
                                .Str("role", PlayerbotAI::IsTank(member)   ? "tank"
                                             : PlayerbotAI::IsHeal(member) ? "healer"
                                                                           : "dps")
                                .Bool("bot", DungeonLead::IsBotActor(member))
                                .Bool("leader", member == leader)
                                .Num("distance", leader->GetDistance(member))
                                .Num("enemies", uint32_t(mine.size()))
                                .Num("attackers", uint32_t(member->getAttackers().size()))
                                .Num("combat_refs", uint32_t(member->GetCombatManager().GetPvECombatRefs().size()))
                                .Done();
        };
        if (Group* group = leader->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                visit(ref->GetSource());
        }
        else
            visit(leader);
        return scan;
    }

    // What holds a fight, nearest to the leader first (up to five): who the enemy is, whether the
    // party can hurt it at all (attackable, evading or unable to reach its target, crowd controlled,
    // immune), how much health it has left and whom it attacks.
    std::string FightEnemiesJson(Player* leader, std::vector<Unit*> enemies)
    {
        std::sort(enemies.begin(), enemies.end(),
                  [&](Unit* a, Unit* b) { return leader->GetDistance(a) < leader->GetDistance(b); });
        std::string out = "[";
        for (std::size_t i = 0; i < enemies.size() && i < 5; ++i)
        {
            Unit* u = enemies[i];
            Creature* c = u->ToCreature();
            Unit* victim = u->GetVictim();
            Player* victimPlayer = victim ? victim->ToPlayer() : nullptr;
            if (i)
                out += ",";
            out += DungeonLeadKernel::JsonLine()
                       .Raw("unit", UnitJson(u))
                       .Num("distance", leader->GetDistance(u))
                       .Bool("alive", u->IsAlive())
                       .Num("health_pct", uint32_t(u->GetHealthPct()))
                       .Bool("attackable", leader->IsValidAttackTarget(u))
                       .Bool("evading", c && c->IsInEvadeMode())
                       .Bool("unreachable", c && c->CanNotReachTarget())
                       .Bool("crowd_controlled",
                             u->HasBreakableByDamageCrowdControlAura() ||
                                 u->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING) ||
                                 (u->HasUnitState(UNIT_STATE_ROOT) && !u->GetVehicle()))
                       .Bool("immune", u->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC) || u->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE))
                       .Bool("in_combat", u->IsInCombat())
                       .Str("target", victim ? victim->GetName() : "")
                       .Bool("target_in_party", victimPlayer && leader->IsInSameGroupWith(victimPlayer))
                       .Done();
        }
        return out + "]";
    }
}

bool DungeonLead::WatchSessionLiveness(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party)
{
    Player* bot = botAI->GetBot();
    uint32 const now = getMSTime();

    // Liveness first: no progress event and no movement for kSessionStallMs ends the run with a
    // snapshot. Waits that are bounded on their own (a door, a step's event) are exempt, and time
    // spent exempt does not count: both clocks restart while liveness does not apply. A fight has
    // its own clocks, below.
    // A party bot on its way back is bounded too: its walk has a limit and a fallback.
    bool const boundedWait = DungeonLeadKernel::LivenessBoundedWait(
        DungeonLeadKernel::InteractionActive(st.interactionState),
        st.interactionIssued && (!st.ritualSeenTs || getMSTimeDiff(st.useAttemptTs, now) < DungeonLeadKernel::kRitualWaitMaxMs),
        st.eventWaitLastTs != 0,
        st.eventWaitLastTs ? getMSTimeDiff(st.eventWaitLastTs, now) : 0) || DungeonLead::RunBackAny(st);
    // A session waiting for its real player is not ended here while that wait is bounded: for 15
    // minutes of one absence, or of the mark "away" (AutoBot Canary sessions have no player).
    bool const requestedByPlayer =
        DungeonLeadKernel::SessionRequestedByPlayer(true, st.origin == DungeonLeadSessionOrigin::AutoCanary);
    DungeonLeadKernel::Readiness const walkWait = DungeonLeadKernel::EvaluateReadiness(
        party.facts, DungeonPartyState::Policy(), DungeonLeadKernel::ReadyPurpose::Walk);
    bool const playerResource =
        walkWait.byPlayer && (walkWait.status == DungeonLeadKernel::ReadyStatus::Drinking ||
                              walkWait.status == DungeonLeadKernel::ReadyStatus::LowHealth ||
                              walkWait.status == DungeonLeadKernel::ReadyStatus::LowHealerMana ||
                              walkWait.status == DungeonLeadKernel::ReadyStatus::LowDpsMana);
    uint32 const resourceMs = DungeonLeadKernel::PlayerResourceWaitMs(st.playerResourceSince, playerResource, now);
    bool const waitsForPlayer = DungeonLeadKernel::LivenessWaitsForPlayer(
        requestedByPlayer, party.facts,
        DungeonPartyState::Policy(), DungeonLeadKernel::PlayerAbsentMs(st.recovery, now),
        DungeonLeadKernel::PlayerAfkMs(st.recovery, now), playerResource, resourceMs);
    bool const watched = DungeonLeadKernel::LivenessApplies(st.state, st.paused, boundedWait, waitsForPlayer);
    // A fight is watched by its own clocks (DungeonLeadKernel::kFightStallMs): no wait bounds it
    // (a door, a step's event wait and a bot's run back run beside it), and the leader's movement is
    // no progress in it. The exemption for the session's real player is the same.
    bool const fightWatched = DungeonLeadKernel::FightWatchApplies(st.state, st.paused, waitsForPlayer);
    // the leader counts as moving when it left its spot, not when it turned or circled in place
    uint32 const sinceMove = DungeonLeadKernel::LivenessSinceMove(
        st.livenessMove, watched || fightWatched, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), now);
    if (!watched || !st.lastEventTs)
        st.lastEventTs = now;
    uint32 const sinceEvent = getMSTimeDiff(st.lastEventTs, now);

    // The fight's clocks: the last event that says the fight moved on, and the last time the
    // enemies holding it lost health for good. Restarted while no fight is watched.
    FightScan fight;
    if (!fightWatched)
    {
        st.fightEventTs = st.fightDamageTs = now;
        st.fightHealth = DungeonLeadKernel::FightHealthMark();
    }
    else
    {
        if (!st.fightEventTs)
            st.fightEventTs = now;
        if (!st.fightDamageTs)
            st.fightDamageTs = now;
        fight = ScanFight(bot);
        uint64 signature = 0, health = 0, maxHealth = 0;
        for (Unit* enemy : fight.enemies)
        {
            signature += DungeonLeadKernel::FightEnemyMix(enemy->GetGUID().GetRawValue());
            health += enemy->GetHealth();
            maxHealth += enemy->GetMaxHealth();
        }
        if (DungeonLeadKernel::FightDamageProgress(st.fightHealth, signature, health, maxHealth))
            st.fightDamageTs = now;
    }
    uint32 const sinceFightEvent = getMSTimeDiff(st.fightEventTs, now);
    uint32 const sinceDamage = getMSTimeDiff(st.fightDamageTs, now);

    // An enemy that holds the fight and takes no damage: shaken, then left out of the combat rule (or
    // handed to the objective policy). The fight watch below stays the backstop.
    if (!DungeonStuckEnemy::Update(botAI, st, fight.enemies, fightWatched, sinceFightEvent))
        return false;  // the objective policy ended the session

    bool const fightStalled = fightWatched && DungeonLeadKernel::FightStalled(sinceFightEvent, sinceDamage);
    if ((watched && DungeonLeadKernel::SessionStalled(sinceEvent, sinceMove)) || fightStalled)
    {
        DungeonLeadKernel::Readiness const walkReady = DungeonLeadKernel::EvaluateReadiness(
            party.facts, DungeonPartyState::Policy(), DungeonLeadKernel::ReadyPurpose::Walk);
        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} run={} stalled: no progress event for {} ms, no movement "
                  "for {} ms (state {}, step {}) - ending the session", bot->GetName(), st.runId,
                  fightStalled ? sinceFightEvent : sinceEvent, sinceMove, DungeonLeadKernel::ToString(st.state),
                  st.stepIndex);
        st.outcome = DungeonRunOutcome::Failed;
        st.failureDomain = DungeonFailureDomain::Infrastructure;
        st.failureReason = DungeonFailureReason::SessionStalled;
        DungeonLeadKernel::JsonLine snapshot;
        snapshot.Num("ms_since_event", fightStalled ? sinceFightEvent : sinceEvent)
            .Num("ms_since_move", sinceMove)
            .Num("player_away_ms", DungeonLeadKernel::PlayerAbsentMs(st.recovery, now))
            .Num("player_afk_ms", DungeonLeadKernel::PlayerAfkMs(st.recovery, now))
            .Str("objective", DungeonLeadBrain::CurrentObjective(st).Describe())
            .Str("readiness", DungeonLeadKernel::ToString(walkReady.status))
            .Bool("moving", bot->isMoving())
            .Bool("in_combat", bot->IsInCombat())
            .Bool("combat_with_enemy", party.facts.selfInCombat)
            .Num("combat_refs", uint32_t(bot->GetCombatManager().GetPvECombatRefs().size()))
            .Raw("refs", CombatRefsJson(bot))
            .Str("pull_state", DungeonLeadKernel::ToString(st.pullState))
            .Num("walk_step_ms", st.walkStepMs)
            .Str("interaction", DungeonLeadKernel::ToString(st.interactionState));
        if (fightStalled)
        {
            // what holds the fight: who is in combat, with what, and whether the party can touch it
            snapshot.Bool("fight", true)
                .Num("fight_limit_ms", DungeonLeadKernel::kFightStallMs)
                .Num("ms_since_damage", sinceDamage)
                .Num("fight_id", uint32_t(st.fightId))
                .Num("fight_ms", uint32_t(st.fightStartTs ? GetMSTimeDiffToNow(st.fightStartTs) : 0))
                .Num("fight_units", uint32_t(st.fightUnits.size()))
                .Num("fight_killed", uint32_t(st.fightDead.size()))
                .Raw("fight_members", "[" + fight.members + "]")
                .Num("fight_enemy_count", uint32_t(fight.enemies.size()))
                .Raw("fight_enemies", FightEnemiesJson(bot, fight.enemies))
                .Raw("stuck_enemy", DungeonStuckEnemy::LadderJson(st));
        }
        RecordEvent(botAI, "session_stalled",
                    fightStalled ? "no progress event and no damage in the fight" : "no progress event and no movement",
                    snapshot.Done());
        RecordRunSummary(botAI, "session_stalled");
        // said only to a real player who owns the session: a masterless bot (AutoBot Canary) must not
        // speak aloud
        if (requestedByPlayer)
            botAI->TellMasterNoFacing(fightStalled ? "Dungeon lead: this fight is not getting anywhere, stopping - the lead is yours"
                                                   : "Dungeon lead: no progress for a while, stopping - the lead is yours");
        Stop(botAI, /*giveLeaderBack*/ true);
        return false;
    }

    // Diagnostics: Travelling and standing outside a bounded wait, while the leader's combat flag
    // has no enemy behind it.
    bool const walkBlocked = st.state == DungeonLeadKernel::LeadState::Travelling && !boundedWait && !st.paused &&
                             bot->IsAlive() && bot->IsInCombat() && !party.facts.selfInCombat && !bot->isMoving();
    if (!walkBlocked)
    {
        st.walkBlockedSince = 0;
        st.walkBlockedReportTs = 0;
        return true;
    }
    if (!st.walkBlockedSince)
        st.walkBlockedSince = now;
    uint32 const blockedMs = getMSTimeDiff(st.walkBlockedSince, now);
    if (DungeonLeadKernel::ReportWalkBlocked(blockedMs, st.walkBlockedReportTs != 0,
                                             st.walkBlockedReportTs ? getMSTimeDiff(st.walkBlockedReportTs, now) : 0))
    {
        st.walkBlockedReportTs = now;
        RecordEventV2(botAI, "walk_blocked",
                      DungeonLeadKernel::JsonLine()
                          .Str("detail", "standing with a combat flag without an enemy")
                          .Str("reason", "standing_with_stale_combat")
                          .Num("blocked_ms", blockedMs)
                          .Num("combat_refs", uint32_t(bot->GetCombatManager().GetPvECombatRefs().size()))
                          .Num("attackers", uint32_t(bot->getAttackers().size()))
                          .Bool("has_victim", bot->GetVictim() != nullptr)
                          .Raw("refs", CombatRefsJson(bot))
                          .Done());
    }
    return true;
}

namespace
{
    // Who opened the fight (docs/telemetry-schema-v2.md, fight_opener): of the members engaged with
    // the fight's first unit when the fight was first seen, the one DungeonLeadKernel::PickFightOpener
    // ranks first - with its distance to the unit and to the leader, and whether the current step has a
    // stand spot and the leader stands on it. One event per fight, from the combat manager's books
    // (Unit::IsInCombatWith) and the members' victims; nothing is scanned.
    void RecordFightOpener(PlayerbotAI* botAI, DungeonLeadState const& st, Group* group, Creature* unit)
    {
        using DungeonLeadKernel::JsonLine;
        Player* bot = botAI->GetBot();
        std::vector<Player*> members;
        std::vector<DungeonLeadKernel::OpenerFact> facts;
        Unit* const unitVictim = unit->GetVictim();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member->GetMapId() != bot->GetMapId())
                continue;
            DungeonLeadKernel::OpenerFact f;
            f.alive = member->IsAlive();
            f.inCombatWithUnit = member->IsInCombatWith(unit);
            f.attacksUnit = member->GetVictim() == unit;
            f.unitAttacksIt = unitVictim && unitVictim->GetCharmerOrOwnerPlayerOrPlayerItself() == member;
            f.distToUnit = member->GetExactDist(unit);
            members.push_back(member);
            facts.push_back(f);
        }
        int const pick = DungeonLeadKernel::PickFightOpener(facts);
        Player* opener = pick >= 0 ? members[size_t(pick)] : nullptr;

        bool hasStand = false;
        float standDist = -1.0f;
        if (DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr)
            if (st.stepIndex < route->steps.size() && route->steps[st.stepIndex].hasStand)
            {
                DungeonRouteStep const& step = route->steps[st.stepIndex];
                hasStand = true;
                standDist = bot->GetExactDist(step.standX, step.standY, step.standZ);
            }

        JsonLine j;
        j.Num("fight_id", uint32_t(st.fightId))
            .Str("unit", unit->GetName())
            .Num("entry", uint32_t(unit->GetEntry()))
            .Num("unit_dist_leader", bot->GetExactDist(unit))
            .Num("engaged", DungeonLeadKernel::OpenerCandidates(facts))
            .Bool("stand", hasStand)
            .Bool("leader_at_stand", DungeonLeadKernel::LeaderOnStandSpot(hasStand, standDist,
                                                                         sDungeonLeadConfig.dungeonLeadArriveDistance))
            .Num("leader_dist_stand", standDist);
        if (opener)
        {
            j.Str("name", opener->GetName())
                .Str("role", PlayerbotAI::IsTank(opener) ? "tank" : PlayerbotAI::IsHeal(opener) ? "healer" : "dps")
                .Bool("leader", opener == bot)
                .Bool("attacks_unit", facts[size_t(pick)].attacksUnit)
                .Bool("victim_of_unit", facts[size_t(pick)].unitAttacksIt)
                .Num("dist_unit", facts[size_t(pick)].distToUnit)
                .Num("dist_leader", opener == bot ? 0.0f : bot->GetExactDist(opener));
        }
        DungeonLead::RecordEventV2(botAI, "fight_opener", j.Done());
    }
}

namespace
{
    // The name of the row the creature is the boss of ("" when the route has none).
    // A creature that is gone, or whose entry changed since it joined the fight, is told by the joining entry, for a
    // boss row only (a heroic_only row's unit is told by its spawn).
    std::string BossRowName(DungeonRoute const* route, Creature const* c, uint32 entry)
    {
        if (!route)
            return std::string();
        if (c)
            if (DungeonRouteStep const* row = DungeonPacks::RouteBossRow(*route, c))
                return row->boss;
        for (DungeonRouteStep const& s : route->steps)
            if (s.kind == DungeonRouteKind::Boss && s.NodeType() == DungeonRouteNodeType::Boss && s.entry == entry)
                return s.boss;
        return std::string();
    }

    bool UnitAttackable(Unit const* u)
    {
        return DungeonLeadKernel::BossAttackable(u->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE), u->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE),
                                                 u->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC));
    }

    char const* RoleOf(Player* p)
    {
        return PlayerbotAI::IsTank(p) ? "tank" : PlayerbotAI::IsHeal(p) ? "healer" : "dps";
    }

    // boss_fight_sample (docs/telemetry-schema-v2.md): the boss's health, who it attacks, and where each
    // member stands to it - distance and the angle from its facing (front / side / back). Written from
    // the guard pass at most every kBossSampleMs per boss. Evidence only.
    void RecordBossSample(PlayerbotAI* botAI, DungeonLeadState const& st, Group* group, Creature* boss,
                          DungeonLeadState::FightBoss const& fb, DungeonRoute const* route)
    {
        using DungeonLeadKernel::JsonLine;
        Player* bot = botAI->GetBot();
        std::string members;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member->GetMapId() != bot->GetMapId())
                continue;
            JsonLine one;
            one.Str("name", member->GetName()).Str("role", RoleOf(member)).Bool("leader", member == bot).Bool("alive", member->IsAlive());
            if (member->IsAlive())
            {
                float const angle = DungeonLeadKernel::RelativeAngleDeg(boss->GetRelativeAngle(member));
                one.Num("dist", boss->GetExactDist(member))
                    .Num("angle", angle)
                    .Str("sector", DungeonLeadKernel::ToString(DungeonLeadKernel::FacingSectorOf(angle)))
                    .Num("health_pct", uint32_t(member->GetHealthPct()));
            }
            members += (members.empty() ? "" : ",") + one.Done();
        }
        JsonLine j;
        j.Num("fight_id", uint32_t(st.fightId))
            .Num("fight_ms", uint32_t(st.fightStartTs ? GetMSTimeDiffToNow(st.fightStartTs) : 0))
            .Str("name", BossRowName(route, boss, fb.entry))
            .Raw("unit", UnitJson(boss))
            .Num("health_pct", boss->GetHealthPct())
            .Bool("attackable", UnitAttackable(boss))
            .Num("display_id", uint32_t(boss->GetDisplayId()))
            .Num("o", boss->GetOrientation());
        if (Unit* victim = boss->GetVictim())
        {
            j.Str("victim", victim->GetName());
            if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
                j.Str("victim_role", RoleOf(victimPlayer))
                    .Bool("victim_leader", victimPlayer == bot)
                    .Bool("victim_is_pet", victimPlayer != victim)
                    .Num("victim_dist", boss->GetExactDist(victim));
        }
        j.Raw("members", "[" + members + "]");
        DungeonLead::RecordEventV2(botAI, "boss_fight_sample", j.Done());
    }

    // A scripted boss pair that stops half way (DungeonLeadKernel::DecideScriptStall): the clocks of
    // the state, the decision, and the script's own step sent again. The guard pass runs on the world
    // thread after the map updates have joined, so a call into a creature's AI does not race its own
    // update. Only a boss of a ScriptStallCase, only with AiPlayerbot.DungeonLead.EncounterNudge on.
    void ObserveScriptStall(PlayerbotAI* botAI, DungeonLeadState& st, Creature* boss, DungeonLeadState::FightBoss& fb,
                            DungeonLeadKernel::ScriptStallCase const& sc, bool attackable, uint32 now, bool inFight = true)
    {
        using DungeonLeadKernel::JsonLine;
        using DungeonLeadKernel::ScriptStallKind;
        Creature* helper = boss->FindNearestCreature(sc.helperEntry, 300.0f, true);
        float const bossPct = boss->GetHealthPct();
        fb.unattackableSince = attackable ? 0 : (fb.unattackableSince ? fb.unattackableSince : now);
        fb.floorSince = (attackable && bossPct <= DungeonLeadKernel::kScriptStallFloorPct) ? (fb.floorSince ? fb.floorSince : now) : 0;
        bool const hasVictim = helper && helper->GetVictim();
        bool const casting = helper && helper->HasUnitState(UNIT_STATE_CASTING);
        float const helperPct = helper ? helper->GetHealthPct() : 100.0f;
        bool const idle = helper && DungeonLeadKernel::ScriptHelperIdle(true, helperPct, hasVictim, casting);
        fb.helperIdleSince = idle ? (fb.helperIdleSince ? fb.helperIdleSince : now) : 0;

        DungeonLeadKernel::ScriptStallFacts facts;
        facts.bossAttackable = attackable;
        facts.bossHealthPct = bossPct;
        facts.bossUnattackableMs = DungeonLeadKernel::ElapsedMs(fb.unattackableSince, now);
        facts.bossAtFloorMs = DungeonLeadKernel::ElapsedMs(fb.floorSince, now);
        facts.helperAlive = helper != nullptr;
        facts.helperInCombat = helper && helper->IsInCombat();
        facts.helperHealthPct = helperPct;
        facts.helperHasVictim = hasVictim;
        facts.helperCasting = casting;
        facts.helperIdleMs = DungeonLeadKernel::ElapsedMs(fb.helperIdleSince, now);
        facts.actsThisFight = fb.stallActs;
        facts.actsThisRun = st.stallActsRun;
        if (fb.stallActs)
            facts.msSinceAct = DungeonLeadKernel::ElapsedMs(fb.stallActTs, now);
        ScriptStallKind const kind = DungeonLeadKernel::DecideScriptStall(facts);
        if (kind == ScriptStallKind::None)
            return;

        // the script's own step, sent again: Whitemane's data message that starts her resurrection, or
        // Mograine's "reached point 1" event whose script rows lift his floor and send him on
        char const* action = "";
        if (kind == ScriptStallKind::HelperAsleep && helper && helper->AI())
        {
            helper->AI()->SetData(sc.helperField, sc.helperValue);
            action = "helper_data";
        }
        else if (kind == ScriptStallKind::BossInvincible && boss->AI())
        {
            boss->AI()->MovementInform(POINT_MOTION_TYPE, sc.bossPoint);
            action = "boss_point";
        }
        else
            return;
        ++fb.stallActs;
        ++st.stallActsRun;
        fb.stallActTs = now;
        fb.stallPending = kind;
        JsonLine j;
        j.Num("fight_id", uint32_t(st.fightId))
            .Num("fight_ms", uint32_t(inFight && st.fightStartTs ? GetMSTimeDiffToNow(st.fightStartTs) : 0))
            .Bool("in_fight", inFight)
            .Str("kind", DungeonLeadKernel::ToString(kind))
            .Str("action", action)
            .Num("attempt", uint32_t(fb.stallActs))
            .Raw("unit", UnitJson(boss))
            .Num("health_pct", bossPct)
            .Bool("attackable", attackable)
            .Num("unattackable_ms", facts.bossUnattackableMs)
            .Num("at_floor_ms", facts.bossAtFloorMs)
            .Bool("helper_alive", helper != nullptr);
        if (helper)
            j.Raw("helper", UnitJson(helper))
                .Num("helper_health_pct", helperPct)
                .Bool("helper_in_combat", facts.helperInCombat)
                .Bool("helper_victim", hasVictim)
                .Bool("helper_casting", casting)
                .Num("helper_idle_ms", facts.helperIdleMs);
        DungeonLead::RecordEventV2(botAI, "encounter_nudge", j.Done());
    }

    // The result of an act, written when the stall is over or kScriptStallResultMs after it.
    void ObserveScriptStallResult(PlayerbotAI* botAI, DungeonLeadState const& st, Creature* boss,
                                  DungeonLeadState::FightBoss& fb, uint32 now, bool gone = false)
    {
        using DungeonLeadKernel::JsonLine;
        if (fb.stallPending == DungeonLeadKernel::ScriptStallKind::None)
            return;
        // gone: the party left the map, nothing of the pair can be read any more - written at once, unresolved
        bool const alive = !gone && boss && boss->IsAlive();
        bool const attackable = alive && UnitAttackable(boss);
        float const pct = alive ? boss->GetHealthPct() : 0.0f;
        bool const resolved = !gone && DungeonLeadKernel::ScriptStallResolved(fb.stallPending, alive, attackable, pct);
        uint32 const afterMs = DungeonLeadKernel::ElapsedMs(fb.stallActTs, now);
        if (!gone && !resolved && afterMs < DungeonLeadKernel::kScriptStallResultMs)
            return;
        DungeonLead::RecordEventV2(botAI, "encounter_nudge_result",
                      JsonLine()
                          .Num("fight_id", uint32_t(st.fightId))
                          .Str("kind", DungeonLeadKernel::ToString(fb.stallPending))
                          .Num("attempt", uint32_t(fb.stallActs))
                          .Num("after_ms", afterMs)
                          .Bool("resolved", resolved)
                          .Bool("boss_alive", alive)
                          .Bool("boss_attackable", attackable)
                          .Num("boss_health_pct", pct)
                          .Done());
        fb.stallPending = DungeonLeadKernel::ScriptStallKind::None;
    }

    // The scripted pair while no fight record holds its boss: after a wipe the party can come back to a pair
    // that stopped half way (Mograine feigning death, Whitemane hurt and idle) and be in combat with her
    // alone, which opens no fight (she has no victim, so nobody attacks a party member) and so no record of
    // the boss. The same clocks and decision run on a record of their own (DungeonLeadState::scriptPair),
    // only while the party is in combat; the clocks stop when it is not or a fight record takes over.
    void ObserveScriptPairOutsideFight(PlayerbotAI* botAI, DungeonLeadState& st, bool partyInCombat)
    {
        Player* bot = botAI->GetBot();
        DungeonLeadState::FightBoss& pair = st.scriptPair;
        uint32 const now = getMSTime();
        DungeonLeadKernel::ScriptStallCase const* sc = DungeonLeadKernel::FindScriptStallCaseOnMap(bot->GetMapId());
        if (!sc)
        {
            // the leader is off the pair's map (the ghost at the graveyard after a wipe): the clocks stop, an act
            // still waiting for its result is closed as unresolved, and the record starts again on the way back
            if (!pair.guid.IsEmpty() || pair.stallActs)
            {
                ObserveScriptStallResult(botAI, st, nullptr, pair, now, true);
                pair = DungeonLeadState::FightBoss();
            }
            return;
        }
        // the result of an act still to be written, whatever the party does now
        ObserveScriptStallResult(botAI, st, !pair.guid.IsEmpty() ? ObjectAccessor::GetCreature(*bot, pair.guid) : nullptr, pair, now);
        bool const fightWatches = std::any_of(st.fightBosses.begin(), st.fightBosses.end(),
                                              [&](DungeonLeadState::FightBoss const& fb) { return fb.entry == sc->bossEntry; });
        if (!DungeonLeadKernel::ScriptPairWatchedOutsideFight(sDungeonLeadConfig.dungeonLeadEncounterNudge, partyInCombat,
                                                              fightWatches))
        {
            // not watched (the party left combat, or a fight record took over): the clocks stop, so that a state seen
            // again later does not count the time between, and with no result pending the record starts again, acts
            // included - the cap of two acts is per combat episode outside a fight, as it is per fight in one
            pair.unattackableSince = 0;
            pair.floorSince = 0;
            pair.helperIdleSince = 0;
            if (pair.stallPending == DungeonLeadKernel::ScriptStallKind::None)
                pair = DungeonLeadState::FightBoss();
            return;
        }
        Creature* boss = bot->FindNearestCreature(sc->bossEntry, DungeonLeadKernel::kScriptPairSeekYd, true);
        if (!boss)
        {
            pair.unattackableSince = 0;
            pair.floorSince = 0;
            pair.helperIdleSince = 0;
            return;
        }
        pair.guid = boss->GetGUID();
        pair.entry = boss->GetEntry();
        ObserveScriptStall(botAI, st, boss, pair, *sc, UnitAttackable(boss), now, false);
    }

    // The boss rows' units of the running fight, once per guard pass: the sample every kBossSampleMs and
    // boss_phase when the unit's entry, its attackability or its model changed since the last pass.
    void ObserveBossFight(PlayerbotAI* botAI, DungeonLeadState& st, Group* group, DungeonRoute const* route)
    {
        using DungeonLeadKernel::JsonLine;
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        for (DungeonLeadState::FightBoss& fb : st.fightBosses)
        {
            Creature* boss = ObjectAccessor::GetCreature(*bot, fb.guid);
            ObserveScriptStallResult(botAI, st, boss, fb, now);
            if (!boss || !boss->IsAlive())
                continue;
            DungeonLeadKernel::BossPhaseView const cur{boss->GetEntry(), boss->GetDisplayId(), UnitAttackable(boss)};
            DungeonLeadKernel::BossPhaseChange const change = DungeonLeadKernel::DetectBossPhase(fb.view, cur);
            if (change != DungeonLeadKernel::BossPhaseChange::None && DungeonLeadKernel::BossPhaseReportable(fb.phaseEvents))
            {
                ++fb.phaseEvents;
                DungeonLead::RecordEventV2(
                    botAI, "boss_phase",
                    JsonLine()
                        .Num("fight_id", uint32_t(st.fightId))
                        .Num("fight_ms", uint32_t(st.fightStartTs ? GetMSTimeDiffToNow(st.fightStartTs) : 0))
                        .Str("name", BossRowName(route, boss, fb.entry))
                        .Str("why", DungeonLeadKernel::ToString(change))
                        .Num("entry_from", fb.view.entry)
                        .Num("entry_to", cur.entry)
                        .Bool("attackable_from", fb.view.attackable)
                        .Bool("attackable_to", cur.attackable)
                        .Num("display_from", fb.view.displayId)
                        .Num("display_to", cur.displayId)
                        .Bool("feigning_death", boss->HasUnitFlag2(UNIT_FLAG2_FEIGN_DEATH))
                        .Num("health_pct", boss->GetHealthPct())
                        .Raw("unit", UnitJson(boss))
                        .Done());
            }
            fb.view = cur;
            if (sDungeonLeadConfig.dungeonLeadEncounterNudge)
                if (DungeonLeadKernel::ScriptStallCase const* sc =
                        DungeonLeadKernel::FindScriptStallCase(boss->GetMapId(), boss->GetEntry()))
                    ObserveScriptStall(botAI, st, boss, fb, *sc, cur.attackable, now);
            if (DungeonLeadKernel::BossSampleDue(fb.sampleTs, now))
            {
                fb.sampleTs = now;
                RecordBossSample(botAI, st, group, boss, fb, route);
            }
        }
    }
}

namespace
{
    // The talents of the member's active spec, and those that do nothing: the points are spent, but the ability is
    // not in the spell book or the passive aura is not on the member.
    void AppendRosterTalents(DungeonLeadKernel::JsonLine& line, Player* member)
    {
        uint32 talents = 0, spellsMissing = 0, aurasMissing = 0;
        for (auto const& [id, talent] : member->GetTalentMap())
        {
            if (talent->State == PLAYERSPELL_REMOVED || !talent->IsInSpec(member->GetActiveSpec()))
                continue;
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            if (!info)
                continue;
            ++talents;
            if (info->HasEffect(SPELL_EFFECT_LEARN_SPELL))
            {
                for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
                    if (info->Effects[i].Effect == SPELL_EFFECT_LEARN_SPELL && !member->HasSpell(info->Effects[i].TriggerSpell))
                    {
                        ++spellsMissing;
                        break;
                    }
            }
            else if (info->IsPassive())
                aurasMissing += member->HasAura(id) ? 0 : 1;
            else if (!member->HasSpell(id))
                ++spellsMissing;
        }
        line.Num("talents", talents)
            .Num("talent_points_free", uint32_t(member->GetFreeTalentPoints()))
            .Num("talent_spells_missing", spellsMissing)
            .Num("talent_auras_missing", aurasMissing);
    }

    // What a party member wears and can take, for the `party_roster` event: read off the player object only.
    // A member that is not in the world, or is on another map than the leader (its object belongs to another
    // map's update), is not read: `gear_skipped` says why and the other fields are left out.
    void AppendRosterGear(DungeonLeadKernel::JsonLine& line, Player* member, Player* leader)
    {
        if (!member->IsInWorld() || member->IsBeingTeleported())
        {
            line.Str("gear_skipped", "not_in_world");
            return;
        }
        if (member->GetMapId() != leader->GetMapId())
        {
            line.Str("gear_skipped", "other_map");
            return;
        }
        std::vector<DungeonLeadKernel::GearItem> worn;
        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        {
            Item const* item = member->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
            ItemTemplate const* tpl = item ? item->GetTemplate() : nullptr;
            if (!tpl)
                continue;
            DungeonLeadKernel::GearItem g;
            g.slot = slot;
            g.itemLevel = tpl->ItemLevel;
            g.quality = uint8(std::min<uint32>(tpl->Quality, 7));
            g.inventoryType = uint8(tpl->InventoryType);
            worn.push_back(g);
        }
        DungeonLeadKernel::GearSummary const gear = DungeonLeadKernel::SummarizeGear(worn.data(), worn.size());
        line.Num("max_health", uint32_t(member->GetMaxHealth()))
            .Num("armor", uint32_t(member->GetArmor()))
            .Num("item_level_avg", gear.avgItemLevel)
            .Num("items", gear.items)
            .Raw("items_by_quality",
                 DungeonLeadKernel::JsonLine()
                     .Num("common", gear.common)
                     .Num("uncommon", gear.uncommon)
                     .Num("rare", gear.rare)
                     .Num("epic", gear.epic)
                     .Num("higher", gear.higher)
                     .Done())
            .Raw("stats",
                 DungeonLeadKernel::JsonLine()
                     .Num("strength", uint32_t(member->GetStat(STAT_STRENGTH)))
                     .Num("agility", uint32_t(member->GetStat(STAT_AGILITY)))
                     .Num("stamina", uint32_t(member->GetStat(STAT_STAMINA)))
                     .Num("intellect", uint32_t(member->GetStat(STAT_INTELLECT)))
                     .Num("spirit", uint32_t(member->GetStat(STAT_SPIRIT)))
                     .Done())
            .Num("defense_rating", uint32_t(member->GetUInt32Value(PLAYER_FIELD_COMBAT_RATING_1 + CR_DEFENSE_SKILL)));
        AppendRosterTalents(line, member);
    }
}

void DungeonLead::ObserveCombatEvidence(PlayerbotAI* botAI, DungeonLeadState& st, Group* group)
{
    using DungeonLeadKernel::JsonLine;
    Player* bot = botAI->GetBot();
    DungeonLead::EnemyCastsOpen(botAI);
    bool partyInCombat = false;
    std::vector<std::pair<Creature*, Player*>> attackers;  // unit, the member it attacks
    if (st.memberAlive.empty())
    {
        // first pass of the run: who is in the party, with roles
        std::string roster;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->GetSource())
            {
                JsonLine m;
                m.Str("name", member->GetName())
                  .Str("guid", std::to_string(member->GetGUID().GetCounter()))
                  .Str("role", PlayerbotAI::IsTank(member)   ? "tank"
                               : PlayerbotAI::IsHeal(member) ? "healer"
                                                             : "dps")
                  .Num("class", uint32_t(member->getClass()))
                  .Num("level", uint32_t(member->GetLevel()))
                  .Num("spec_tab", uint32_t(AiFactory::GetPlayerSpecTab(member)))
                  .Bool("leader", member == bot)
                  .Bool("bot", GET_PLAYERBOT_AI(member) != nullptr && !IsSimulatedPlayer(member));
                AppendRosterGear(m, member, bot);
                roster += (roster.empty() ? "" : ",") + m.Done();
            }
        RecordEventV2(botAI, "party_roster",
                      JsonLine()
                          .Num("difficulty", uint32_t(bot->GetMap() ? bot->GetMap()->GetDifficulty() : 0))
                          .Str("party_id", st.partyId)
                          .Raw("members", "[" + roster + "]")
                          .Done());
    }
    uint32 const evidenceNow = getMSTime();
    std::vector<DungeonLeadState::HealerCastNote> const healersNow = SampleHealerCasts(bot, group);
    std::vector<DungeonLeadState::HealerCastNote> const healersBefore = st.healerCasts;
    uint32 const healersBeforeTs = st.healerCastsTs;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member->GetMapId() != bot->GetMapId())
            continue;
        partyInCombat = partyInCombat || (member->IsInCombat() && !DungeonPartyState::HeldOnlyByIgnored(bot, member) &&
                                          !DungeonLead::RunBackFightsApart(st, bot, member));

        // party deaths and revivals
        bool const alive = member->IsAlive();
        auto watch = std::find_if(st.memberWatch.begin(), st.memberWatch.end(),
                                  [&](auto const& w) { return w.guid == member->GetGUID(); });
        if (watch == st.memberWatch.end())
        {
            st.memberWatch.emplace_back();
            watch = st.memberWatch.end() - 1;
            watch->guid = member->GetGUID();
        }
        auto seen = std::find_if(st.memberAlive.begin(), st.memberAlive.end(),
                                 [&](auto const& p) { return p.first == member->GetGUID(); });
        if (seen == st.memberAlive.end())
            st.memberAlive.emplace_back(member->GetGUID(), alive);
        else if (seen->second != alive)
        {
            seen->second = alive;
            char const* role = PlayerbotAI::IsTank(member) ? "tank" : PlayerbotAI::IsHeal(member) ? "healer" : "dps";
            JsonLine ev;
            ev.Str("name", member->GetName())
                .Str("guid", std::to_string(member->GetGUID().GetCounter()))
                .Str("role", role)
                .Bool("leader", member == bot)
                .Num("x", member->GetPositionX())
                .Num("y", member->GetPositionY())
                .Num("z", member->GetPositionZ())
                .Num("fight_id", uint32_t(st.fightId))
                .Num("attackers", uint32_t(member->getAttackers().size()))
                .Raw("party", alive ? "" : PartyAtDeath(group, member));
            if (!alive)
            {
                // how it went down: health over the last seconds, who held the member and whether the
                // plan had them, what the healers were casting (as of this pass and the one before)
                std::string healers = HealerCastsJson(healersNow, member->GetGUID(), 0, "now");
                std::string const before = HealerCastsJson(healersBefore, member->GetGUID(), evidenceNow - healersBeforeTs, "before");
                if (!healers.empty() && !before.empty())
                    healers += ",";
                ev.Raw("hp_trace", HealthTraceJson(watch->health, evidenceNow))
                    .Raw("units", DeathUnitsJson(st, watch->units))
                    .Num("units_age_ms", uint32(watch->unitsTs ? evidenceNow - watch->unitsTs : 0))
                    .Raw("healers", "[" + healers + before + "]");
                DungeonLead::NoteMemberDeathCasts(member->GetMapId(), member->GetInstanceId(), member->GetGUID().GetRawValue(),
                                                  evidenceNow);
                std::lock_guard<std::mutex> lock(st.holdBook->mtx);
                st.holdBook->ledger.NoteMemberDeath(member->GetGUID().GetRawValue(), evidenceNow);
            }
            RecordEventV2(botAI, alive ? "member_revived" : "member_died", ev.Done());
        }
        // the evidence a death will report: health and holders as of this pass (a dead member's
        // are gone when its death is seen)
        if (alive)
        {
            watch->health.Push(evidenceNow, member->GetHealthPct());
            if (member->IsInCombat())
            {
                watch->units = SampleDeathUnits(bot, st, member);
                watch->unitsTs = evidenceNow;
            }
        }

        for (Unit* a : member->getAttackers())
            if (Creature* c = a ? a->ToCreature() : nullptr)
                if (!DungeonLeadKernel::StuckIgnored(st.stuckIgnored, c->GetGUID().GetRawValue()))
                    attackers.emplace_back(c, member);
    }

    // the form the leader was in before the fight: by the pass that sees the fight it may have shifted already
    if (attackers.empty() && !partyInCombat)
        st.idleForm = uint32(bot->GetShapeshiftForm());

    if (!attackers.empty() && st.fightUnits.empty())
    {
        ++st.fightId;
        st.fightStartTs = getMSTime();
        st.fightDead.clear();
        // the anchor taken just before the fight's units were seen belongs to this fight
        if (st.anchorSet && !st.anchorFightId)
            st.anchorFightId = st.fightId;
        st.fightBosses.clear();
        // what the party brings into the fight
        std::vector<DungeonLeadKernel::VitalsFact> vitals;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->GetSource())
                if (member->GetMapId() == bot->GetMapId())
                {
                    DungeonLeadKernel::VitalsFact fact;
                    fact.alive = member->IsAlive();
                    fact.healer = PlayerbotAI::IsHeal(member);
                    fact.usesMana = member->GetMaxPower(POWER_MANA) > 0;
                    fact.healthPct = member->GetHealthPct();
                    fact.manaPct = member->GetPowerPct(POWER_MANA);
                    vitals.push_back(fact);
                }
        DungeonLeadKernel::FightVitals const brought = DungeonLeadKernel::SummarizeFightVitals(vitals);
        // telemetry: whether a boss of the dungeon's route is among the units the fight opens with - told only where the
        // route is known (a boss that joins later is not seen here)
        DungeonRoute const* const openRoute = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        bool bossAmong = false;
        if (openRoute)
            for (auto const& [c, victim] : attackers)
            {
                if (DungeonPacks::IsRouteBossUnit(*openRoute, c))
                {
                    bossAmong = true;
                    break;
                }
            }
        JsonLine startedJson;
        startedJson.Num("fight_id", uint32_t(st.fightId));
        // the id of the pull that led here (pull_start, pre_pull); a fight no pull order started has none
        if (uint32 const pullId = DungeonPrePull::Live::PullIdForFight(bot))
            startedJson.Num("pull_id", pullId);
        if (openRoute)
            startedJson.Bool("boss", bossAmong);
        RecordEventV2(botAI, "fight_started",
                      startedJson
                          .Num("lowest_health_pct", brought.lowestHealthPct)
                          .Num("healer_mana_pct", brought.healerManaPct)
                          .Num("other_mana_pct", brought.otherManaPct)
                          .Num("since_wipe_ms", DungeonLeadKernel::SinceWipeMs(st.wipeCount, st.lastWipeTs, getMSTime()))
                          .Num("pull_x", bot->GetPositionX())
                          .Num("pull_y", bot->GetPositionY())
                          .Num("pull_z", bot->GetPositionZ())
                          .Num("leader_form", uint32(bot->GetShapeshiftForm()))
                          .Num("leader_form_before", st.idleForm)
                          .Num("leader_armor", uint32(bot->GetArmor()))
                          .Num("form_shifts", st.walkFormShifts)
                          .Done());
        st.walkFormShifts = 0;
        // the first unit is the attacker nearest the leader (the order of `attackers` is the party's
        // order, not the fight's)
        Creature* first = attackers.front().first;
        for (auto const& [c, victim] : attackers)
            if (bot->GetExactDist(c) < bot->GetExactDist(first))
                first = c;
        RecordFightOpener(botAI, st, group, first);
        st.extraPack.Open(DungeonExtraPack::NearbyNodes(bot, first), first->GetGUID().GetRawValue(), bot->GetPositionX(),
                          bot->GetPositionY());
    }
    // the tank's position and the units that ran for help, for the joins of this pass (extra pack telemetry)
    uint32 const fightMs = st.fightStartTs ? GetMSTimeDiffToNow(st.fightStartTs) : 0;
    if (st.extraPack.IsOpen())
    {
        st.extraPack.NoteLeader(fightMs, bot->GetPositionX(), bot->GetPositionY());
        for (std::size_t i = st.extraPack.FleeCursor(); i < st.fleeReported.size(); ++i)
            if (Creature* fleeing = ObjectAccessor::GetCreature(*bot, st.fleeReported[i]))
                st.extraPack.NoteFlee(fightMs, fleeing->GetPositionX(), fleeing->GetPositionY());
        st.extraPack.SetFleeCursor(st.fleeReported.size());
    }
    DungeonRoute const* const fightRoute = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    for (auto const& [c, victim] : attackers)
    {
        if (std::find(st.fightUnits.begin(), st.fightUnits.end(), c->GetGUID()) != st.fightUnits.end())
            continue;
        st.fightUnits.push_back(c->GetGUID());
        uint32 const unitEntry = c->GetEntry();
        if (fightRoute && DungeonPacks::IsRouteBossUnit(*fightRoute, c))
        {
            DungeonLeadState::FightBoss boss;
            boss.guid = c->GetGUID();
            boss.entry = unitEntry;
            boss.view = DungeonLeadKernel::BossPhaseView{unitEntry, c->GetDisplayId(), UnitAttackable(c)};
            st.fightBosses.push_back(boss);
        }
        bool const inPack = std::find(st.packLocked.begin(), st.packLocked.end(), c->GetGUID()) != st.packLocked.end();
        JsonLine joined;
        joined.Num("fight_id", uint32_t(st.fightId))
            .Raw("unit", UnitJson(c))
            .Num("level", uint32_t(c->GetLevel()))
            .Bool("elite", c->isElite())
            .Bool("in_pack", inPack)
            .Num("pack_id", uint32_t(st.packId))
            .Str("victim", victim->GetName());
        if (st.extraPack.IsOpen())
        {
            DungeonExtraPack::JoinFacts const facts = DungeonExtraPack::MakeJoin(bot, c, victim, fightMs);
            DungeonExtraPack::Verdict const verdict = st.extraPack.Join(facts);
            joined.Str("pack_role", DungeonExtraPack::RoleName(verdict.role));
            if (verdict.role == DungeonExtraPack::Role::Extra)
                joined.Str("extra_reason", DungeonExtraPack::ReasonName(verdict.reason));
            joined.Num("from_home_yd", facts.fromHomeYd)
                .Str("victim_role", PlayerbotAI::IsTank(victim) ? "tank" : PlayerbotAI::IsHeal(victim) ? "healer" : "dps")
                .Num("victim_dist_yd", c->GetExactDist(victim))
                .Num("leader_home_yd", DungeonExtraPack::Dist2(bot->GetPositionX(), bot->GetPositionY(), facts.home.x, facts.home.y));
        }
        RecordEventV2(botAI, "combat_unit_joined", joined.Done());
    }
    // deaths of this fight's units (still in memory: the corpse stays while the fight lasts)
    for (ObjectGuid const& g : st.fightUnits)
    {
        if (std::find(st.fightDead.begin(), st.fightDead.end(), g) != st.fightDead.end())
            continue;
        Creature* c = ObjectAccessor::GetCreature(*bot, g);
        if (c && !c->IsAlive())
        {
            st.fightDead.push_back(g);
            st.extraPack.NoteDeath(g.GetRawValue());
            st.walkKillSeen = true;  // a kill restarts the walk's stuck measurement (DecideWalkClockAtTravel)
            RecordEventV2(botAI, "mob_died", JsonLine().Num("fight_id", uint32_t(st.fightId)).Raw("unit", UnitJson(c)).Done());
            // A route boss killed while the party worked on another step (it came down to a nearby
            // fight) is done: remember it, or its own step finds nobody and the run aborts on
            // "not found". Boss rows only (EntryKillMemoryEligible) - trash steps share entries across
            // packs; a heroic_only row is told by the spawn spot of the unit (RememberKill, below).
            if (DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr)
            {
                // Any route creature, by its spawn spot (the static spawn data - the home position
                // moves with patrols and pulls): a step whose unit died away from it still knows it
                // is done (TrackPack). A summoned unit has no spawn spot.
                CreatureData const* spawn = c->GetSpawnId() ? sObjectMgr->GetCreatureData(c->GetSpawnId()) : nullptr;
                if (spawn && std::any_of(route->steps.begin(), route->steps.end(),
                                         [&](DungeonRouteStep const& s) { return s.entry == c->GetEntry(); }))
                    sDungeonRouteMgr.RememberKill(st.instanceId, c->GetEntry(), spawn->posX, spawn->posY, spawn->posZ);
                for (uint32 i = 0; i < route->steps.size(); ++i)
                    if (EntryKillMemoryEligible(route->steps[i].kind, route->steps[i].entry) && route->steps[i].entry == c->GetEntry() &&
                        !sDungeonRouteMgr.IsStepKilled(st.instanceId, c->GetEntry()))
                    {
                        sDungeonRouteMgr.MarkStepKilled(st.instanceId, c->GetEntry());
                        RecordEventV2(botAI, "boss_killed",
                                      JsonLine().Str("name", route->steps[i].boss).Num("step", i)
                                          .Num("entry", uint32_t(c->GetEntry())).Bool("current_step", i == st.stepIndex).Done());
                    }
            }
        }
    }
    // the lowest health each boss of the fight has had
    for (DungeonLeadState::FightBoss& boss : st.fightBosses)
        if (Creature* c = ObjectAccessor::GetCreature(*bot, boss.guid))
            if (c->IsAlive())
                boss.lowPct = DungeonLeadKernel::BossLowWater(boss.lowPct, c->GetHealthPct());
    if (!st.fightBosses.empty() && (!attackers.empty() || partyInCombat || st.fightUnits.empty()))
        ObserveBossFight(botAI, st, group, fightRoute);
    ObserveScriptPairOutsideFight(botAI, st, partyInCombat);
    if (attackers.empty() && !partyInCombat && !st.fightUnits.empty())
    {
        // an act on a scripted boss pair whose result was not written yet (the boss died, or the fight ended first)
        for (DungeonLeadState::FightBoss& boss : st.fightBosses)
            ObserveScriptStallResult(botAI, st, ObjectAccessor::GetCreature(*bot, boss.guid), boss, getMSTime());
        // route bosses of the fight: alive or not, the health at the end (alive ones only) and the lowest it had
        std::string bosses;
        for (DungeonLeadState::FightBoss const& boss : st.fightBosses)
        {
            Creature* c = ObjectAccessor::GetCreature(*bot, boss.guid);
            bool const alive = c && c->IsAlive();
            std::string const name = BossRowName(fightRoute, c, boss.entry);
            JsonLine one;
            one.Str("name", name).Bool("alive", alive);
            if (alive)
                one.Num("health_pct", uint32_t(c->GetHealthPct()));
            one.Num("low_pct", int32_t(boss.lowPct));
            bosses += (bosses.empty() ? "" : ",") + one.Done();
        }
        JsonLine ended;
        ended.Num("fight_id", uint32_t(st.fightId))
            .Num("duration_ms", uint32_t(st.fightStartTs ? GetMSTimeDiffToNow(st.fightStartTs) : 0))
            .Num("units", uint32_t(st.fightUnits.size()))
            .Num("killed", uint32_t(st.fightDead.size()))
            .Bool("leader_alive", bot->IsAlive());
        if (st.extraPack.IsOpen())
        {
            DungeonExtraPack::Summary const& pack = st.extraPack.Totals();
            ended.Num("own_pack", pack.ownPack)
                .Num("own_summons", pack.ownSummons)
                .Num("extras", pack.extras)
                .Num("peak_alive", pack.peakAlive)
                .Num("first_extra_ms", pack.firstExtraMs)
                .Raw("extra_reasons", DungeonExtraPack::ReasonsJson(pack));
        }
        if (!bosses.empty())
            ended.Raw("bosses", "[" + bosses + "]");
        RecordEventV2(botAI, "fight_ended", ended.Done());
        DungeonLead::WriteEnemyCasts(botAI, uint32_t(st.fightId), st.fightStartTs);
        st.fightBosses.clear();
        st.fightUnits.clear();
        st.fightDead.clear();
        st.fleeReported.clear();
        st.fleeGuardReported.clear();
        st.extraPack.Reset();
    }
    // members who left the group take their samples with them
    st.memberWatch.erase(std::remove_if(st.memberWatch.begin(), st.memberWatch.end(),
                                        [&](DungeonLeadState::MemberWatch const& w) { return !group->IsMember(w.guid); }),
                         st.memberWatch.end());
    st.healerCasts = healersNow;
    st.healerCastsTs = evidenceNow;
    ReportHeldPickups(botAI, st, group, evidenceNow);
}

namespace
{
    // Evades the core reported (UnitScript hook, written by any map's update thread) that no guard pass
    // has taken yet.
    struct EvadeNote
    {
        ObjectGuid guid;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 ts = 0;
        uint8 reason = 0;
    };
    std::mutex g_evadeMutex;
    std::vector<EvadeNote> g_evadeNotes;
    constexpr std::size_t kEvadeNotesMax = 64;
    constexpr uint32 kEvadeNoteMaxAgeMs = 10000;
}

void DungeonLead::NoteCreatureEvade(Creature const* creature, uint8 reason)
{
    if (!creature || !creature->IsInWorld() || creature->IsControlledByPlayer())
        return;
    Map const* map = creature->FindMap();
    if (!map || !map->IsDungeon())
        return;
    EvadeNote note;
    note.guid = creature->GetGUID();
    note.mapId = creature->GetMapId();
    note.instanceId = creature->GetInstanceId();
    note.ts = getMSTime();
    note.reason = reason;
    std::lock_guard<std::mutex> lock(g_evadeMutex);
    if (g_evadeNotes.size() >= kEvadeNotesMax)
        g_evadeNotes.erase(g_evadeNotes.begin());
    g_evadeNotes.push_back(note);
}

void DungeonLead::ObserveEvades(PlayerbotAI* botAI, DungeonLeadState& st)
{
    using DungeonLeadKernel::JsonLine;
    Player* bot = botAI->GetBot();
    if (!bot->IsInWorld())
        return;
    std::vector<EvadeNote> mine;
    {
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_evadeMutex);
        // what no session takes is dropped
        g_evadeNotes.erase(std::remove_if(g_evadeNotes.begin(), g_evadeNotes.end(),
                                          [&](EvadeNote const& n) { return getMSTimeDiff(n.ts, now) > kEvadeNoteMaxAgeMs; }),
                           g_evadeNotes.end());
        for (auto it = g_evadeNotes.begin(); it != g_evadeNotes.end();)
        {
            if (it->mapId == bot->GetMapId() && it->instanceId == bot->GetInstanceId())
            {
                mine.push_back(*it);
                it = g_evadeNotes.erase(it);
            }
            else
                ++it;
        }
    }
    for (EvadeNote const& n : mine)
    {
        Creature* c = ObjectAccessor::GetCreature(*bot, n.guid);
        if (!c || !c->IsAlive() || !c->IsHostileTo(bot))
            continue;
        bool const report = DungeonLeadKernel::NoteEvade(st.evaded, n.guid.GetRawValue(), n.ts, st.fightId);
        if (!report)
            continue;
        RecordEventV2(botAI, "unit_evaded",
                      JsonLine()
                          .Str("name", c->GetName())
                          .Num("entry", uint32_t(c->GetEntry()))
                          .Num("spawn", uint32_t(c->GetSpawnId()))
                          .Str("why", DungeonLeadKernel::EvadeReasonName(n.reason))
                          .Num("count", DungeonLeadKernel::EvadeCount(st.evaded, n.guid.GetRawValue()))
                          .Num("left_out_ms", DungeonLeadKernel::kEvadeLeftOutMs)
                          .Num("fight_id", uint32_t(st.fightId))
                          .Num("x", c->GetPositionX())
                          .Num("y", c->GetPositionY())
                          .Num("z", c->GetPositionZ())
                          .Done());
    }
}

namespace
{
    // Engagements the core reported (UnitScript hook, written by any map's update thread) that no guard
    // pass has taken yet: a creature of a dungeon that a player, or a player's pet, came onto the threat
    // list of. The distances are taken in the hook, at the moment of the hit; the guard pass is ~2 s wide.
    struct EngageNote
    {
        ObjectGuid creature;
        ObjectGuid hitter;  // the player, or the owner of the pet
        uint32 entry = 0;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 ts = 0;
        bool viaPet = false;
        bool marked = false;      // the creature holds a raid icon of the hitter's group
        float distUnit = -1.0f;   // hitter -> creature
        bool haveLeader = false;  // the group's leader was found on the map
        float leaderX = 0.0f, leaderY = 0.0f, leaderZ = 0.0f;
        float leaderDistUnit = -1.0f;
        float leaderDistHitter = -1.0f;
    };
    std::mutex g_engageMutex;
    std::vector<EngageNote> g_engageNotes;
    constexpr std::size_t kEngageNotesMax = 64;
    constexpr uint32 kEngageNoteMaxAgeMs = 10000;
}

void DungeonLead::NoteCreatureEngaged(Creature const* creature, Unit const* victim)
{
    if (!creature || !victim || !creature->IsInWorld() || creature->IsControlledByPlayer())
        return;
    Map const* map = creature->FindMap();
    if (!map || !map->IsDungeon())
        return;
    Player* const hitter = victim->GetCharmerOrOwnerPlayerOrPlayerItself();
    if (!hitter)
        return;
    EngageNote note;
    note.creature = creature->GetGUID();
    note.hitter = hitter->GetGUID();
    note.entry = creature->GetEntry();
    note.mapId = creature->GetMapId();
    note.instanceId = creature->GetInstanceId();
    note.ts = getMSTime();
    note.viaPet = victim->GetGUID() != hitter->GetGUID();
    note.distUnit = hitter->GetExactDist(creature);
    if (Group const* group = hitter->GetGroup())
    {
        for (uint8 icon = 0; icon < TARGETICONCOUNT; ++icon)
            if (group->GetTargetIcon(icon) == note.creature)
                note.marked = true;
        if (Player* leader = ObjectAccessor::GetPlayer(*creature, group->GetLeaderGUID()))
        {
            note.haveLeader = true;
            note.leaderX = leader->GetPositionX();
            note.leaderY = leader->GetPositionY();
            note.leaderZ = leader->GetPositionZ();
            note.leaderDistUnit = leader->GetExactDist(creature);
            note.leaderDistHitter = leader->GetExactDist(hitter);
        }
    }
    std::lock_guard<std::mutex> lock(g_engageMutex);
    if (g_engageNotes.size() >= kEngageNotesMax)
        g_engageNotes.erase(g_engageNotes.begin());
    g_engageNotes.push_back(note);
}

void DungeonLead::ObserveFirstHits(PlayerbotAI* botAI, DungeonLeadState& st)
{
    using DungeonLeadKernel::JsonLine;
    Player* bot = botAI->GetBot();
    if (!bot->IsInWorld())
        return;
    std::vector<EngageNote> mine;
    {
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_engageMutex);
        // what no session takes is dropped
        g_engageNotes.erase(std::remove_if(g_engageNotes.begin(), g_engageNotes.end(),
                                           [&](EngageNote const& n) { return getMSTimeDiff(n.ts, now) > kEngageNoteMaxAgeMs; }),
                            g_engageNotes.end());
        for (auto it = g_engageNotes.begin(); it != g_engageNotes.end();)
        {
            if (it->mapId == bot->GetMapId() && it->instanceId == bot->GetInstanceId())
            {
                mine.push_back(*it);
                it = g_engageNotes.erase(it);
            }
            else
                ++it;
        }
    }
    if (mine.empty())
        return;
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    Group* group = bot->GetGroup();
    if (!route || !group || st.stepIndex >= route->steps.size())
        return;
    DungeonRouteStep const& step = route->steps[st.stepIndex];
    for (EngageNote const& n : mine)
    {
        DungeonLeadKernel::FirstHitFacts facts;
        facts.standStep = step.hasStand;
        facts.rowUnit = step.entry && n.entry == step.entry;
        facts.byMember = group->IsMember(n.hitter);
        facts.told = st.firstHitTold;
        if (!DungeonLeadKernel::ReportFirstHit(facts))
            continue;
        Player* hitter = ObjectAccessor::GetPlayer(*bot, n.hitter);
        if (!hitter)
            continue;
        st.firstHitTold = true;
        float const leaderDistStand =
            n.haveLeader ? std::sqrt((n.leaderX - step.standX) * (n.leaderX - step.standX) +
                                     (n.leaderY - step.standY) * (n.leaderY - step.standY) +
                                     (n.leaderZ - step.standZ) * (n.leaderZ - step.standZ))
                         : -1.0f;
        RecordEventV2(botAI, "first_hit",
                      JsonLine()
                          .Str("unit", step.boss)
                          .Num("entry", uint32_t(n.entry))
                          .Str("name", hitter->GetName())
                          .Str("role", PlayerbotAI::IsTank(hitter) ? "tank" : PlayerbotAI::IsHeal(hitter) ? "healer" : "dps")
                          .Bool("leader", hitter == bot)
                          .Bool("via_pet", n.viaPet)
                          .Bool("marked", n.marked)
                          .Num("dist_unit", n.distUnit)
                          .Num("dist_leader", n.haveLeader ? n.leaderDistHitter : -1.0f)
                          .Num("leader_dist_unit", n.haveLeader ? n.leaderDistUnit : -1.0f)
                          .Num("leader_dist_stand", leaderDistStand)
                          .Bool("leader_at_stand", DungeonLeadKernel::LeaderOnStandSpot(
                                                       true, leaderDistStand < 0.0f ? 1000.0f : leaderDistStand,
                                                       sDungeonLeadConfig.dungeonLeadArriveDistance))
                          .Num("age_ms", uint32_t(getMSTimeDiff(n.ts, getMSTime())))
                          .Str("actions", DungeonLead::ActionsBeforeHit(n.hitter.GetRawValue(), n.ts))
                          .Num("fight_id", uint32_t(st.fightId))
                          .Done());
    }
}

DungeonLeadKernel::EvadeVerdict DungeonLead::EvadeVerdictFor(Player* bot, DungeonLeadState const& st, Unit const* unit)
{
    Creature const* c = unit ? unit->ToCreature() : nullptr;
    if (!c)
        return DungeonLeadKernel::EvadeVerdict::Fine;
    DungeonLeadKernel::EvadeFacts facts;
    facts.evading = c->IsInEvadeMode();
    if (Unit* victim = c->GetVictim())
        if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
            facts.attacksParty = victimPlayer == bot || bot->IsInSameGroupWith(victimPlayer);
    facts.msSinceEvade = DungeonLeadKernel::MsSinceEvade(st.evaded, c->GetGUID().GetRawValue(), getMSTime());
    return DungeonLeadKernel::JudgeEvade(facts);
}

void DungeonLead::RecordCampaign(std::string const& json)
{
    g_telemetry.Push(DungeonLeadKernel::TelemetryFile::Campaigns, json + "\n");
}

void DungeonLead::RecordRunSummary(PlayerbotAI* botAI, std::string const& terminalReason)
{
    Player* bot = botAI->GetBot();
    DungeonLead::RecordRunSummary(bot->GetGUID(), bot->GetName(), terminalReason);
}

// The GUID/name-based core of RecordRunSummary: a bot that hard-disconnects runs no Stop() call
// site at all, so GuardActiveSessions() closes its session out through this, using the name
// cached in DungeonLeadState::tankName at StartSession() time instead of a live GetName().
void DungeonLead::RecordRunSummary(ObjectGuid guid, std::string const& tankName, std::string const& terminalReason)
{
    if (!sDungeonRouteMgr.HasState(guid))
        return;  // a run row is the result of a run; no session, no run
    DungeonLeadState& st = sDungeonRouteMgr.State(guid);

    // One truthful terminal result per run. A deliberately held manual completion already
    // wrote one at route_end; a later "stopdungeon" must not write a second one for the same
    // run_id (the "stop" RecordEvent just before this call site already makes the teardown itself
    // observable). Logged, not silent, so a genuine double-call bug elsewhere is still visible.
    if (st.runSummaryRecorded)
    {
        LOG_ERROR("playerbots.dungeonlead",
                  "[DungeonLead] {} run={} RecordRunSummary('{}') ignored - terminal result already recorded",
                  tankName, st.runId, terminalReason);
        return;
    }
    st.runSummaryRecorded = true;
    // An early manual/test stop, a left instance, a hard disconnect or a lost group can all reach
    // here before any of the route/recovery/leadership outcome-setting call sites ever ran, with
    // st.outcome still at its default Running - finalize it honestly as Aborted rather than
    // writing a "final" CSV row that claims the run is still going.
    if (st.outcome == DungeonRunOutcome::Running)
    {
        st.outcome = DungeonRunOutcome::Aborted;
        st.failureDomain = DungeonFailureDomain::None;
        st.failureReason = DungeonFailureReason::None;
    }

    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;

    // st.wipeCount: how many times the leader died this run - a run can recover from a wipe and
    // carry on, so "completed" on its own would otherwise hide that it took several attempts.
    std::ostringstream line;
    line << FormatLogTimestamp() << "," << st.runId << ",\"" << CsvEscape(tankName) << "\"," << st.lfgId << ",\""
         << CsvEscape(route ? route->name : "?") << "\",\"" << ToString(st.origin) << "\",\"" << ToString(st.outcome)
         << "\",\"" << ToString(st.failureDomain) << "\",\"" << ToString(st.failureReason) << "\","
         << st.skippedSteps.size() << "," << st.wipeCount << ","
         << (st.sessionStartTs ? GetMSTimeDiffToNow(st.sessionStartTs) : 0) << ",\"" << CsvEscape(terminalReason)
         << "\"\n";
    g_telemetry.Push(DungeonLeadKernel::TelemetryFile::Runs, line.str());
}

void DungeonLead::RecordDebug(PlayerbotAI* /*botAI*/, std::string const& line)
{
    g_telemetry.Push(DungeonLeadKernel::TelemetryFile::Debug, FormatLogTimestamp() + " " + line + "\n");
}

void DungeonLead::FlushTelemetry(bool force)
{
    static uint32 lastFlushTs = 0;
    if (!force && lastFlushTs && GetMSTimeDiffToNow(lastFlushTs) < 2000 && g_telemetry.Size() < 1000)
        return;
    lastFlushTs = getMSTime();

    // Once a minute a heartbeat in the campaign file: the world tick is running, how many
    // sessions are active and how much telemetry waits. A campaign that goes quiet is then either
    // a stalled tick (no heartbeat) or sessions that produce nothing (heartbeat, no events).
    static uint32 lastHeartbeatTs = 0;
    if (!force && (!lastHeartbeatTs || GetMSTimeDiffToNow(lastHeartbeatTs) >= 60000))
    {
        lastHeartbeatTs = getMSTime();
        g_telemetry.Push(DungeonLeadKernel::TelemetryFile::Campaigns,
                         DungeonLeadKernel::JsonLine()
                                 .Num("schema_version", 2u)
                                 .Str("record", "heartbeat")
                                 .Str("time", FormatLogTimestamp())
                                 .Num("active_sessions", uint32(sDungeonRouteMgr.GetActiveSessionGuids().size()))
                                 .Num("queued_lines", uint32(g_telemetry.Size()))
                                 .Num("lost_lines", uint64(g_sinkHealth.TotalLost()))
                                 .Raw("guard_us", [] {
                                     DungeonLeadKernel::DurationWindow::Summary const g = g_guardCost.Summarize();
                                     g_guardCost.Reset();
                                     return DungeonLeadKernel::JsonLine()
                                         .Num("passes", g.count)
                                         .Num("p50", g.p50)
                                         .Num("p95", g.p95)
                                         .Num("max", g.max)
                                         .Done();
                                 }())
                                 .Raw("guard_parts_us", [] {
                                     DungeonLeadKernel::JsonLine parts;
                                     for (size_t i = 0; i < DungeonLeadKernel::GuardParts::kCount; ++i)
                                     {
                                         DungeonLeadKernel::DurationWindow::Summary const w =
                                             g_guardParts.windows[i].Summarize();
                                         parts.Raw(DungeonLeadKernel::ToString(DungeonLeadKernel::GuardSection(i)),
                                                   DungeonLeadKernel::JsonLine().Num("p50", w.p50).Num("p95", w.p95).Done());
                                     }
                                     g_guardParts.Reset();
                                     return parts.Done();
                                 }())
                                 .Raw("flee_guard", DungeonLead::FleeGuard::TakeStatsJson())
                                 .Raw("cc_roots", DungeonLead::CcOpen::TakeRootStatsJson())
                                 .Done() +
                             "\n");
    }

    uint64 dropped = 0;
    std::vector<DungeonLeadKernel::TelemetryLine> const lines = g_telemetry.Drain(dropped);
    if (lines.empty() && !dropped)
        return;

    static bool sessionsHeader = false, runsHeader = false;
    FILE* sessions = OpenPersistent("DungeonLeadSessions.csv", g_sessionsLogFile);
    FILE* runs = OpenPersistent("DungeonLeadRuns.csv", g_runsLogFile);
    OpenPersistent("DungeonLeadDebug.log", g_debugLogFile);
    FILE* eventsV2 = OpenPersistent("DungeonLeadEvents.v2.jsonl", g_eventsV2File);
    OpenPersistent("DungeonLeadCampaigns.jsonl", g_campaignsFile);
    if (sessions)
        EnsureHeader(sessions, sessionsHeader,
                     "timestamp,run_id,player,lfg_id,dungeon,tank,group_members,event,detail,outcome,"
                     "failure_domain,failure_reason,map_id,instance_id,state,step,pack_id\n");
    if (runs)
        EnsureHeader(runs, runsHeader,
                     "ended_at,run_id,tank,lfg_id,dungeon,origin,outcome,failure_domain,failure_reason,"
                     "skipped_steps,wipes,duration_ms,terminal_reason\n");

    // Every line that does not reach its file is counted (g_sinkHealth) and reported to
    // the core log, which does not depend on these files. A file that failed is closed and opened
    // again on the next flush - one attempt per flush, no retry loop, lines are not re-queued.
    using DungeonLeadKernel::TelemetryFile;
    constexpr size_t kFiles = DungeonLeadKernel::TelemetrySinkHealth::kFiles;
    FILE** const handles[kFiles] = {&g_sessionsLogFile, &g_runsLogFile, &g_debugLogFile, &g_eventsV2File,
                                     &g_campaignsFile};  // TelemetryFile order
    char const* const names[kFiles] = {"DungeonLeadSessions.csv", "DungeonLeadRuns.csv", "DungeonLeadDebug.log",
                                       "DungeonLeadEvents.v2.jsonl", "DungeonLeadCampaigns.jsonl"};
    uint64 written[kFiles] = {};
    uint64 lost[kFiles] = {};
    bool failed[kFiles] = {};
    for (DungeonLeadKernel::TelemetryLine const& l : lines)
    {
        size_t const i = size_t(l.file);
        FILE* f = i < kFiles ? *handles[i] : nullptr;
        if (!f)
            ++lost[i < kFiles ? i : size_t(TelemetryFile::Debug)];
        else if (fputs(l.text.c_str(), f) == EOF)
        {
            ++lost[i];
            failed[i] = true;
        }
        else
            ++written[i];
    }
    if (dropped)
    {
        // a gap in the record is reported, never silent
        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] telemetry buffer full - {} line(s) dropped", dropped);
        if (sessions)
            fprintf(sessions, "%s,0,\"?\",0,\"?\",\"?\",\"\",\"telemetry_dropped\",\"%llu lines\",\"\",\"\",\"\",0,0,\"\",0,0\n",
                    FormatLogTimestamp().c_str(), static_cast<unsigned long long>(dropped));
        if (eventsV2)
            fprintf(eventsV2, "{\"schema_version\":%d,\"event_type\":\"telemetry_dropped\",\"wall_time\":\"%s\","
                              "\"payload\":{\"lines\":%llu}}\n",
                    DungeonLeadKernel::kTelemetrySchemaVersion, WallTimeIso().c_str(),
                    static_cast<unsigned long long>(dropped));
    }
    for (size_t i = 0; i < kFiles; ++i)
    {
        FILE*& f = *handles[i];
        if (f && (fflush(f) != 0 || ferror(f)))
            failed[i] = true;
        if (failed[i])
        {
            lost[i] += written[i];  // not confirmed on disk
            written[i] = 0;
            if (f)
                fclose(f);
            f = nullptr;
        }
        if (g_sinkHealth.Record(TelemetryFile(i), written[i], lost[i]))
        {
            if (g_sinkHealth.failing[i])
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] telemetry file {} failing - {} line(s) lost ({} in total)",
                          names[i], lost[i], g_sinkHealth.lost[i]);
            else
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] telemetry file {} writing again ({} line(s) lost in total)",
                         names[i], g_sinkHealth.lost[i]);
        }
    }
    static uint32 lastLossReportTs = 0;
    if (g_sinkHealth.AnyFailing() && (!lastLossReportTs || GetMSTimeDiffToNow(lastLossReportTs) >= 60000))
    {
        lastLossReportTs = getMSTime();
        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] telemetry still failing - {} line(s) lost in total",
                  g_sinkHealth.TotalLost());
    }
}

namespace
{
    // A session that is to end because its party was taken out of the dungeon (let through by
    // AllowTeleport, on any thread), for the close-out in the guard pass and the stop action.
    struct ForcedExitNote
    {
        DungeonLeadKernel::ForcedExit why = DungeonLeadKernel::ForcedExit::None;
        uint64 runId = 0;  // the run it was noted for: a note of an earlier run of the same leader is stale
        uint32 mapId = 0;
        uint32 instanceId = 0;
        std::string who;  // the first bot seen taken out
    };
    std::mutex g_forcedExitMtx;
    std::unordered_map<ObjectGuid, ForcedExitNote> g_forcedExits;  // by session leader

    void NoteForcedExit(ObjectGuid leader, uint64 runId, DungeonLeadKernel::ForcedExit why, Player const* who)
    {
        std::lock_guard<std::mutex> lock(g_forcedExitMtx);
        ForcedExitNote& n = g_forcedExits[leader];
        if (n.runId != runId)
            n = ForcedExitNote();
        DungeonLeadKernel::ForcedExit const merged = DungeonLeadKernel::MergeForcedExit(n.why, why);
        if (merged == n.why)
            return;
        n.runId = runId;
        n.why = merged;
        n.mapId = who->GetMapId();
        n.instanceId = who->GetInstanceId();
        n.who = who->GetName();
    }

    // The note of this run of the leader; a note of another run is dropped.
    bool PeekForcedExit(ObjectGuid leader, uint64 runId, ForcedExitNote& out)
    {
        std::lock_guard<std::mutex> lock(g_forcedExitMtx);
        auto it = g_forcedExits.find(leader);
        if (it == g_forcedExits.end())
            return false;
        if (it->second.runId != runId)
        {
            g_forcedExits.erase(it);
            return false;
        }
        out = it->second;
        return true;
    }

    void ForgetForcedExit(ObjectGuid leader)
    {
        std::lock_guard<std::mutex> lock(g_forcedExitMtx);
        g_forcedExits.erase(leader);
    }

    DungeonFailureReason ForcedExitReason(DungeonLeadKernel::ForcedExit why)
    {
        return why == DungeonLeadKernel::ForcedExit::InstanceReset ? DungeonFailureReason::InstanceReset
                                                                   : DungeonFailureReason::TeleportRepeated;
    }

    char const* ForcedExitName(DungeonLeadKernel::ForcedExit why)
    {
        return why == DungeonLeadKernel::ForcedExit::InstanceReset ? "instance_reset" : "teleport_repeated";
    }

    // A run that is still running when its party is taken out ends failed, domain infrastructure, with the
    // forced exit as its reason; a run that has an outcome already (partial, complete) keeps it.
    void ApplyForcedExitOutcome(DungeonLeadState& st, DungeonLeadKernel::ForcedExit why)
    {
        if (st.outcome != DungeonRunOutcome::Running)
            return;
        st.outcome = DungeonRunOutcome::Failed;
        st.failureDomain = DungeonFailureDomain::Infrastructure;
        st.failureReason = ForcedExitReason(why);
    }

    // The close-out of a session whose leader is gone or never came back (no AI to end it with): its
    // run gets the forced exit as its reason when one was noted.
    void ApplyNotedForcedExit(ObjectGuid leader, DungeonLeadState& st)
    {
        ForcedExitNote n;
        if (PeekForcedExit(leader, st.runId, n))
            ApplyForcedExitOutcome(st, n.why);
        ForgetForcedExit(leader);
    }
}

bool DungeonLead::AllowTeleport(Player* player, uint32 mapId, float x, float y, float z, uint32 options)
{
    if (player && DungeonLead::IsSimulatedPlayer(player))
    {
        SimPlayerTeleported(player, mapId, x, y, z);  // recorded; a player's own teleport is never cancelled
        return true;
    }
    if (!player || IsRealPlayer(player) || IsSelfBot(player) || !player->IsAlive() || !player->IsInWorld())
        return true;
    if (mapId == player->GetMapId() || !InFiveMan(player))
        return true;  // within the map, or not in a dungeon at all

    // Whose session is this bot part of (its own as leader, or its group leader's)?
    Group* group = player->GetGroup();
    Player* leader = player;
    if (!sDungeonRouteMgr.HasState(leader->GetGUID()))
    {
        leader = group ? ObjectAccessor::FindPlayer(group->GetLeaderGUID()) : nullptr;
        if (!leader || !sDungeonRouteMgr.HasState(leader->GetGUID()))
            return true;
    }
    DungeonLeadState const& st = sDungeonRouteMgr.State(leader->GetGUID());
    if (!DungeonLeadKernel::IsActive(st.state) || leader->GetMapId() != player->GetMapId())
        return true;
    // The real player has left the dungeon: following them out is right.
    PlayerbotAI* leaderAI = GET_PLAYERBOT_AI(leader);
    if (Player* master = leaderAI ? leaderAI->GetMaster() : nullptr)
        if (master != leader && (IsRealPlayer(master) || IsSimulatedPlayer(master)) &&
            master->GetMapId() != player->GetMapId())
            return true;

    // mod-playerbots' "within area trigger" -> "area trigger" action re-sends the area trigger for a
    // bot standing in one, every tick (e.g. the whole party at the instance exit). Forget the
    // remembered trigger so it stops retrying - each retry also uses up the bot's action for that
    // tick, which would keep the leader from walking at all.
    if (PlayerbotAI* playerAI = GET_PLAYERBOT_AI(player))
        if (AiObjectContext* ctx = playerAI->GetAiObjectContext())
            ctx->GetValue<LastMovement&>("last area trigger")->Get().lastAreaTrigger = 0;

    // Whatever retries is recorded once per bot per 30 s, with the number of attempts cancelled since;
    // the cancels in a row are counted for every attempt (DungeonLeadKernel::DecideSessionTeleport).
    struct CancelLog
    {
        uint32 lastTs = 0;       // the last line written
        uint32 suppressed = 0;   // attempts cancelled since it
        uint32 lastCancelTs = 0; // the last cancel
        uint32 inRow = 0;        // cancels in a row, each within kTeleportRepeatGapMs of the one before
    };
    static std::unordered_map<ObjectGuid, CancelLog> cancelLog;  // world/map update threads only
    static std::mutex cancelLogMutex;

    DungeonLeadKernel::SessionTeleportFacts facts;
    {
        Map const* map = player->GetMap();
        facts.instanceReset = DungeonLeadKernel::InstanceWasReset(
            map && map->IsDungeon(), map && sInstanceSaveMgr->GetInstanceSave(map->GetInstanceId()) != nullptr);
    }
    uint32 suppressed = 0;
    bool logIt = false;
    DungeonLeadKernel::SessionTeleport verdict;
    {
        std::lock_guard<std::mutex> lock(cancelLogMutex);
        CancelLog& entry = cancelLog[player->GetGUID()];
        uint32 const nowMs = getMSTime();
        facts.cancelsInRow = DungeonLeadKernel::CancelsInRow(
            entry.inRow, entry.lastCancelTs ? getMSTimeDiff(entry.lastCancelTs, nowMs) : UINT32_MAX);
        verdict = DungeonLeadKernel::DecideSessionTeleport(facts);
        if (verdict == DungeonLeadKernel::SessionTeleport::Cancel)
        {
            entry.inRow = facts.cancelsInRow + 1;
            entry.lastCancelTs = nowMs;
            if (entry.lastTs && getMSTimeDiff(entry.lastTs, nowMs) < 30000)
            {
                ++entry.suppressed;
                return false;
            }
            logIt = true;
            suppressed = entry.suppressed;
            entry.lastTs = nowMs;
            entry.suppressed = 0;
        }
        else
        {
            entry.inRow = 0;
            entry.lastCancelTs = 0;
        }
    }

    Spell const* spell = player->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    uint32 const spellId = spell && spell->m_spellInfo ? spell->m_spellInfo->Id : 0;
    std::string const detail = player->GetName() + " to map " + std::to_string(mapId) + " (" +
                               std::to_string(int(x)) + "," + std::to_string(int(y)) + "," + std::to_string(int(z)) +
                               ") options=" + std::to_string(options) + " spell=" + std::to_string(spellId) +
                               " repeats_since_last=" + std::to_string(suppressed);
    if (verdict != DungeonLeadKernel::SessionTeleport::Cancel)
    {
        // Let through: the party leaves, and the session ends with the reason (EndForcedExit).
        DungeonLeadKernel::ForcedExit const why = verdict == DungeonLeadKernel::SessionTeleport::AllowInstanceReset
                                                      ? DungeonLeadKernel::ForcedExit::InstanceReset
                                                      : DungeonLeadKernel::ForcedExit::TeleportRepeated;
        NoteForcedExit(leader->GetGUID(), st.runId, why, player);
        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} not cancelled ({}): {}", player->GetName(),
                  ForcedExitName(why), detail);
        return true;
    }
    if (logIt)
    {
        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] cancelled a teleport out of the dungeon mid-run: {}", detail);
        if (leaderAI)
            DungeonLead::RecordEvent(leaderAI, "unexpected_teleport", detail);
    }
    return false;
}

bool DungeonLead::InFiveMan(Player* bot)
{
    Map* map = bot ? bot->GetMap() : nullptr;
    return map && map->IsNonRaidDungeon();
}

bool DungeonLead::IsOn(PlayerbotAI* botAI)
{
    return botAI && botAI->HasStrategy("dungeon lead", BOT_STATE_NON_COMBAT);
}

bool DungeonLead::HasSession(PlayerbotAI* botAI)
{
    return botAI && sDungeonRouteMgr.HasState(botAI->GetBot()->GetGUID());
}

bool DungeonLead::IsBotActor(Player* p)
{
    // A simulated player (test tool) is a player here, like a real one.
    return p && !IsRealPlayer(p) && !IsSelfBot(p) && !IsSimulatedPlayer(p);
}

DungeonLeadKernel::RunContext const& DungeonLead::Context()
{
    static DungeonLeadKernel::RunContext ctx;
    static std::once_flag once;
    std::call_once(once, [] {
        ctx.moduleSha = DUNGEONLEAD_COMMIT_SHA;
        ctx.coreSha = GitRevision::GetHash();
        ctx.playerbotsSha = DUNGEONLEAD_PLAYERBOTS_SHA;
        ctx.routeDigest = sDungeonRouteMgr.RouteDigest();
        ctx.routeRows = sDungeonRouteMgr.RouteRows();

        // the keys set in the config files; everything else is the code default of this module commit
        std::vector<std::string> keys = sConfigMgr->GetKeysByString("AiPlayerbot.DungeonLead.");
        std::sort(keys.begin(), keys.end());
        std::string cfg;
        for (std::string const& k : keys)
            cfg += k + "=" + sConfigMgr->GetOption<std::string>(k, "", false) + "\n";
        ctx.configDigest = DungeonLeadKernel::Hex64(DungeonLeadKernel::Fnv1a64(cfg));
        ctx.configKeys = uint32(keys.size());

        // mmaps: file names and sizes (a re-extraction changes them); "unknown" if unreadable
        try
        {
            std::vector<std::string> files;
            for (auto const& e : std::filesystem::directory_iterator(sWorld->GetDataPath() + "mmaps"))
                if (e.is_regular_file())
                    files.push_back(e.path().filename().string() + " " + std::to_string(e.file_size()));
            std::sort(files.begin(), files.end());
            std::string list;
            for (std::string const& f : files)
                list += f + "\n";
            if (!files.empty())
            {
                ctx.mmapDigest = DungeonLeadKernel::Hex64(DungeonLeadKernel::Fnv1a64(list));
                ctx.mmapFiles = uint32(files.size());
            }
        }
        catch (std::exception const& ex)
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] run context: mmaps not readable ({})", ex.what());
        }
        LOG_INFO("playerbots.dungeonlead",
                 "[DungeonLead] run context {}: module={} core={} playerbots={} routes={}({} rows) config={}({} keys) "
                 "mmaps={}({} files){}",
                 ctx.Id(), ctx.moduleSha, ctx.coreSha, ctx.playerbotsSha, ctx.routeDigest, ctx.routeRows,
                 ctx.configDigest, ctx.configKeys, ctx.mmapDigest, ctx.mmapFiles, ctx.Incomplete() ? " INCOMPLETE" : "");
    });
    return ctx;
}

std::string DungeonLead::ContextJson()
{
    DungeonLeadKernel::RunContext const& c = Context();
    return DungeonLeadKernel::JsonLine()
        .Str("context_id", c.Id())
        .Str("module_sha", c.moduleSha)
        .Str("core_sha", c.coreSha)
        .Str("playerbots_sha", c.playerbotsSha)
        .Str("route_digest", c.routeDigest)
        .Num("route_rows", c.routeRows)
        .Str("config_digest", c.configDigest)
        .Num("config_keys", c.configKeys)
        .Str("mmap_digest", c.mmapDigest)
        .Num("mmap_files", c.mmapFiles)
        .Bool("incomplete", c.Incomplete())
        .Done();
}

bool DungeonLead::GroupInCombat(PlayerbotAI* botAI)
{
    return DungeonLeadKernel::AnyInCombat(DungeonPartyState::Evaluate(botAI).facts);
}

Creature* DungeonLead::FindBossNear(PlayerbotAI* botAI, float range)
{
    Player* bot = botAI->GetBot();
    GuidVector targets = botAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets")->Get();

    Creature* best = nullptr;
    float bestDist = range;
    for (ObjectGuid const& guid : targets)
    {
        Creature* c = botAI->GetCreature(guid);
        if (!c || !c->IsAlive() || !c->IsInWorld())
            continue;

        CreatureTemplate const* ct = c->GetCreatureTemplate();
        bool isBoss = c->IsDungeonBoss() || (ct && ct->rank == CREATURE_ELITE_WORLDBOSS) ||
                      RouteHasEntry(botAI, c->GetEntry());
        if (!isBoss)
            continue;

        float d = bot->GetDistance(c);
        if (d < bestDist)
        {
            bestDist = d;
            best = c;
        }
    }
    return best;
}

namespace
{
    // A party bot is casting a crowd control spell (one that applies the aura types
    // Unit::HasBreakableByDamageCrowdControlAura() looks for) at `target` right now.
    bool CcCastInProgress(Group* group, Creature* target)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != target->GetMap() || !DungeonLead::IsBotActor(m))
                continue;
            Spell const* spell = m->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if (!spell || spell->m_targets.GetUnitTargetGUID() != target->GetGUID())
                continue;
            SpellInfo const* info = spell->m_spellInfo;
            if (info->HasAura(SPELL_AURA_MOD_CONFUSE) || info->HasAura(SPELL_AURA_MOD_FEAR) ||
                info->HasAura(SPELL_AURA_MOD_STUN) || info->HasAura(SPELL_AURA_MOD_ROOT) ||
                info->HasAura(SPELL_AURA_TRANSFORM))
                return true;
        }
        return false;
    }
}

void DungeonLead::CheckCcMark(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !sDungeonRouteMgr.HasState(bot->GetGUID()))
        return;

    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    if (st.ccGuid.IsEmpty())
        return;

    Creature* c = botAI->GetCreature(st.ccGuid);
    if (!c || !c->IsAlive())
    {
        // dead/gone - our job is done, free the icon for whatever comes next. Logged: a silent
        // clear here would read like a multi-minute stall in the CSV/log, when really the target
        // died to something else (cleave, an add) and cleared itself here.
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} cc target gone (dead/despawned), clearing mark", bot->GetName());
        DungeonLead::RecordEvent(botAI, "cc_target_gone", "");
        if (group->GetTargetIcon(RtiTargetValue::moonIndex) == st.ccGuid)
            group->SetTargetIcon(RtiTargetValue::moonIndex, bot->GetGUID(), ObjectGuid::Empty);
        st.ccGuid.Clear();
        return;
    }

    if (c->HasBreakableByDamageCrowdControlAura())
    {
        // actually crowd controlled right now: reset the grace window so a later break gets a
        // fresh chance instead of instantly expiring. Logged once per landing (not every tick
        // it stays up) so the CSV can distinguish "never landed at all" from "landed, then broke
        // and was never reapplied" - the two have different causes (the first is a casting/
        // targeting problem, the second more likely something damaging it early, e.g. cleave/
        // AoE splash from the party's own attacks on an adjacent target).
        if (!st.ccLandedTold)
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} CC landed on {}", bot->GetName(), c->GetName());
            DungeonLead::RecordEvent(botAI, "cc_landed", c->GetName());
            DungeonTargetManager::RecordCcOutcome(botAI, c, "landed", GetMSTimeDiffToNow(st.ccMarkedAbsoluteTs));
            st.ccLandedTold = true;
        }
        st.ccMarkedTs = getMSTime();
        return;
    }

    // Absolute ceiling, independent of the combat-aware wait below: if this creature has been
    // marked for a long time and STILL never got crowd controlled - whether because it's stuck
    // waiting to enter combat (see below) or because it did enter combat and the timeout window
    // just kept getting hit - stop waiting on it unconditionally. Without this, a candidate that
    // never aggros onto anyone (picked by proximity to the boss, not confirmed to actually be part
    // of the pull) would hold the grace window open forever under the combat-aware wait below,
    // permanently excluding it from normal DPS targeting.
    bool const absoluteExpired =
        GetMSTimeDiffToNow(st.ccMarkedAbsoluteTs) >= sDungeonLeadConfig.dungeonLeadCcAbsoluteTimeoutSeconds * IN_MILLISECONDS;
    if (absoluteExpired)
    {
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} CC on {} never landed within the absolute ceiling ({}s since marked), releasing mark",
                 bot->GetName(), c->GetName(), sDungeonLeadConfig.dungeonLeadCcAbsoluteTimeoutSeconds);
        DungeonLead::RecordEvent(botAI, "cc_released", c->GetName());
        DungeonTargetManager::RecordCcOutcome(botAI, c, "released_absolute", GetMSTimeDiffToNow(st.ccMarkedAbsoluteTs));
        if (group->GetTargetIcon(RtiTargetValue::moonIndex) == st.ccGuid)
            group->SetTargetIcon(RtiTargetValue::moonIndex, bot->GetGUID(), ObjectGuid::Empty);
        st.ccFailed.push_back(st.ccGuid);
        st.ccGuid.Clear();
        return;
    }

    // The base mod-playerbots CC pipeline (CcTargetValue::Calculate -> TargetValue::FindTarget)
    // only ever considers creatures already in the bot's own "attackers" list, so a moon-marked
    // creature that isn't yet fighting anyone is invisible to it regardless of the RTI icon.
    // DungeonLeadMarkAction marks a CC candidate as soon as one is found near the skulled boss (by
    // proximity, via "possible targets"), routinely before that creature has aggroed onto anyone.
    // Hold the grace window open (instead of counting down) until the marked creature itself is in
    // combat, so the caster gets the full configured window from the moment it's first eligible -
    // bounded by the absolute ceiling just above. Gating on the party's combat state instead would
    // be too loose: the party can be fighting something else nearby while the marked creature is
    // still unaggroed.
    if (!c->IsInCombat())
    {
        st.ccMarkedTs = getMSTime();
        return;
    }

    bool const graceExpired =
        getMSTime() - st.ccMarkedTs >= sDungeonLeadConfig.dungeonLeadCcTimeoutSeconds * IN_MILLISECONDS;
    if (!DungeonLeadKernel::ReleaseUnlandedMoon(graceExpired, absoluteExpired, CcCastInProgress(group, c)))
        return;  // still within the grace window, or a CC cast at it is under way

    // nobody managed to land CC on it (no CC-capable class in the group, spell unusable on this
    // creature, on cooldown, ...): stop excluding it from normal DPS targeting
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} CC on {} never landed, releasing mark", bot->GetName(), c->GetName());
    DungeonLead::RecordEvent(botAI, "cc_released", c->GetName());
    DungeonTargetManager::RecordCcOutcome(botAI, c, "released_timeout", GetMSTimeDiffToNow(st.ccMarkedAbsoluteTs));
    if (group->GetTargetIcon(RtiTargetValue::moonIndex) == st.ccGuid)
        group->SetTargetIcon(RtiTargetValue::moonIndex, bot->GetGUID(), ObjectGuid::Empty);
    st.ccFailed.push_back(st.ccGuid);
    st.ccGuid.Clear();
}

std::string DungeonLead::DiagnosePath(Player* bot, float dx, float dy, float dz)
{
    std::ostringstream out;
    out << bot->GetName() << " at (" << bot->GetPositionX() << "," << bot->GetPositionY() << ","
        << bot->GetPositionZ() << ") -> (" << dx << "," << dy << "," << dz << "): ";

    float const disToDest = bot->GetExactDist(dx, dy, dz);
    out << "straight-line dist=" << disToDest << ". ";

    PathGenerator path(bot);
    path.CalculatePath(dx, dy, dz);
    PathType const type = path.GetPathType();

    std::ostringstream typeStr;
    if (type & PATHFIND_NORMAL) typeStr << "NORMAL ";
    if (type & PATHFIND_SHORTCUT) typeStr << "SHORTCUT ";
    if (type & PATHFIND_INCOMPLETE) typeStr << "INCOMPLETE ";
    if (type & PATHFIND_NOPATH) typeStr << "NOPATH ";
    if (type & PATHFIND_NOT_USING_PATH) typeStr << "NOT_USING_PATH ";
    if (type & PATHFIND_SHORT) typeStr << "SHORT ";
    if (type & PATHFIND_FARFROMPOLY_START) typeStr << "FARFROMPOLY_START ";
    if (type & PATHFIND_FARFROMPOLY_END) typeStr << "FARFROMPOLY_END ";
    if (typeStr.str().empty()) typeStr << "BLANK ";
    out << "type=" << typeStr.str();

    uint32 const typeOk = PATHFIND_NORMAL | PATHFIND_INCOMPLETE | PATHFIND_FARFROMPOLY;
    bool const canReach = !(type & (~typeOk));
    out << "canReach=" << canReach << ". ";

    G3D::Vector3 const& endPos = path.GetActualEndPosition();
    float const actualToDest = std::sqrt((endPos.x - dx) * (endPos.x - dx) + (endPos.y - dy) * (endPos.y - dy) +
                                          (endPos.z - dz) * (endPos.z - dz));
    out << "actualEnd=(" << endPos.x << "," << endPos.y << "," << endPos.z << ") "
        << "actualEndToDest=" << actualToDest << " "
        << "wouldImprove=" << (actualToDest + 5.0f < disToDest) << ". ";

    Movement::PointsArray const& pts = path.GetPath();
    out << "waypoints=" << pts.size();
    if (!pts.empty())
    {
        out << " [";
        size_t const step = pts.size() > 8 ? pts.size() / 8 : 1;
        for (size_t i = 0; i < pts.size(); i += step)
            out << "(" << pts[i].x << "," << pts[i].y << "," << pts[i].z << ") ";
        out << "]";
    }
    return out.str();
}

void DungeonLead::KeepInstanceValid(PlayerbotAI* botAI)
{
    // AzerothCore marks a player's instance invalid when a group is left or disbanded while inside
    // (Group::_homebindIfInstance) and sends them out 60 s later - and only re-validates on rejoining
    // that same group. Test characters can log back into their previous run's group, which then
    // gets disbanded while they are already in the new dungeon. A member who is in the leader's
    // group and the leader's instance does belong there - the same condition AzerothCore's own
    // Group::_cancelHomebindIfInstance applies.
    Player* leader = botAI->GetBot();
    Group* group = leader->GetGroup();
    if (!group || !InFiveMan(leader))
        return;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member->m_InstanceValid || member->IsGameMaster() || member->GetMap() != leader->GetMap())
            continue;
        member->m_InstanceValid = true;
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {}: instance marked invalid while in the party's own "
                 "instance - restored", member->GetName());
        DungeonLead::RecordEvent(botAI, "instance_validity_restored", member->GetName());
    }
}

namespace
{
    // Scripted, non-teleport area triggers per map, built once from ObjectMgr (ids are small - same
    // bounded scan as DungeonRouteMgr::GetEntrance). World thread only (GuardActiveSessions).
    std::vector<AreaTrigger const*> const& ScriptedAreaTriggers(uint32 mapId)
    {
        static std::unordered_map<uint32, std::vector<AreaTrigger const*>> cache;
        auto it = cache.find(mapId);
        if (it != cache.end())
            return it->second;
        std::vector<AreaTrigger const*>& list = cache[mapId];
        for (uint32 id = 1; id < 20000; ++id)
        {
            AreaTrigger const* at = sObjectMgr->GetAreaTrigger(id);
            if (at && at->map == mapId && sObjectMgr->GetAreaTriggerScriptId(id) &&
                !sObjectMgr->GetAreaTriggerTeleport(id))
                list.push_back(at);
        }
        return list;
    }
}

void DungeonLead::FireAreaTriggers(PlayerbotAI* botAI, DungeonLeadState& st)
{
    // Some bosses turn hostile from a scripted area trigger (SmartTrigger) on their spot. Only a
    // client sends that; with bots alone the boss stays friendly and every pull fails.
    Player* leader = botAI->GetBot();
    if (!leader->IsAlive() || leader->IsInFlight() || !InFiveMan(leader))
        return;
    for (AreaTrigger const* at : ScriptedAreaTriggers(leader->GetMapId()))
    {
        if (st.firedAreaTriggers.count(at->entry) || !leader->IsInAreaTriggerRadius(at))
            continue;
        st.firedAreaTriggers.insert(at->entry);
        bool const handled = sScriptMgr->OnAreaTrigger(leader, at);
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} area trigger {} fired (handled={})", leader->GetName(),
                 at->entry, handled);
        DungeonLead::RecordEvent(botAI, "area_trigger", std::to_string(at->entry) + " handled=" + std::to_string(handled));
    }
}

void DungeonLead::AssistEvent(PlayerbotAI* botAI, DungeonLeadState& st)
{
    // A talk step's event fights on whatever the session is doing - if the party sits in a recovery,
    // the escorted NPC can die with its crew fighting alone. Out of combat and not wiped, the party
    // joins the fight.
    using DungeonLeadKernel::LeadState;
    Player* bot = botAI->GetBot();
    if (!bot->IsAlive() || DungeonPartyState::LeaderFightsEnemy(bot) || st.paused || !DungeonLeadKernel::IsActive(st.state) ||
        st.state == LeadState::WipeRecovery || st.state == LeadState::Completing)
        return;
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    if (!route || st.stepIndex >= route->steps.size())
        return;
    // ... and so does the event of an event row that someone else started, while the leader holds for it
    DungeonRouteKind const kind = route->steps[st.stepIndex].kind;
    if (kind != DungeonRouteKind::Talk &&
        !(kind == DungeonRouteKind::Event && st.eventHold.stepSet && st.eventHold.step == st.stepIndex && st.eventHold.started))
        return;
    Creature* npc = bot->FindNearestCreature(route->steps[st.stepIndex].entry, 250.0f, /*alive*/ true);
    Unit* attacker = npc ? FindEventAttacker(botAI, npc) : nullptr;
    if (!attacker)
        return;
    if (Group* group = bot->GetGroup())
        group->SetTargetIcon(RtiTargetValue::skullIndex, bot->GetGUID(), attacker->GetGUID());
    botAI->DoSpecificAction("attack rti target", Event(), /*silent*/ true);
    DungeonLead::RecordEvent(botAI, "event_assist", npc->GetName() + " attacker=" + attacker->GetName() +
                                                        " state=" + DungeonLeadKernel::ToString(st.state));
}

void DungeonLead::RecoverStrandedMembers(PlayerbotAI* botAI, DungeonLeadState& st)
{
    Player* leader = botAI ? botAI->GetBot() : nullptr;
    if (!leader || !st.mapId)
        return;

    Group* group = leader->GetGroup();
    if (!group)
        return;

    // Where the dead bots are and what they are doing (every 15 s per bot): a healer dead for two
    // minutes after a fight - no wipe, no teleport back - needs the evidence of whether it is a
    // ghost on the instance map, how far from its corpse, or somewhere else altogether.
    {
        static std::map<uint64, uint32> lastDeadLog;
        uint32 const nowMs = getMSTime();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || m->IsAlive() || !IsBotActor(m))
                continue;
            uint32& last = lastDeadLog[m->GetGUID().GetRawValue()];
            if (last && getMSTimeDiff(last, nowMs) < 15000)
                continue;
            last = nowMs;
            Corpse* corpse = m->GetCorpse();
            RecordEventV2(botAI, "dead_member_state",
                          DungeonLeadKernel::JsonLine()
                              .Str("name", m->GetName())
                              .Str("role", PlayerbotAI::IsTank(m) ? "tank" : PlayerbotAI::IsHeal(m) ? "healer" : "dps")
                              .Num("map", m->GetMapId())
                              .Bool("ghost", m->HasAuraType(SPELL_AURA_GHOST))
                              .Num("x", m->GetPositionX())
                              .Num("y", m->GetPositionY())
                              .Num("z", m->GetPositionZ())
                              .Bool("moving", m->isMoving())
                              .Bool("has_corpse", corpse != nullptr)
                              .Num("corpse_map", corpse ? corpse->GetMapId() : 0u)
                              .Num("corpse_dist", corpse && corpse->GetMapId() == m->GetMapId() ? m->GetDistance(corpse) : -1.0f)
                              .Num("leader_dist", m->GetMapId() == leader->GetMapId() ? m->GetDistance(leader) : -1.0f)
                              .Done());
        }
    }

    // A bot that fell through the world is put back (DungeonLeadKernel::ObserveFall): the run back
    // below only brings the dead and the stragglers, and a leader with no ground under it fails
    // every path.
    DungeonLead::RescueFallenMembers(botAI, st);

    // Bringing them back is the run back's (DungeonLead::RunBackMembers): resurrection in place,
    // release, the ghost's walk to the portal and the walk to the party.
    DungeonLead::RunBackMembers(botAI, st);
}

namespace
{
    // The terminal event of a run whose leader left the world (logged out, or out of the world past
    // the limit): no AI is left to stop the session, so the guard pass writes it - with what the
    // session last knew of the leader - before the run summary closes the run. Without it the run
    // has no terminal event and its replay cannot tell it from a cut record.
    void RecordLeaderDisconnected(ObjectGuid guid, DungeonLeadState& st, std::string const& how, uint32 msGone)
    {
        if (st.runSummaryRecorded)
            return;  // the run already has its terminal result
        if (st.outcome == DungeonRunOutcome::Running)
        {
            st.outcome = DungeonRunOutcome::Failed;
            st.failureDomain = DungeonFailureDomain::Infrastructure;
            st.failureReason = DungeonFailureReason::LeaderDisconnected;
        }
        LeaderEnvelope e;
        e.mapId = st.mapId;
        e.instanceId = st.instanceId;
        e.guid = std::to_string(guid.GetCounter());
        e.name = st.tankName;
        if (st.sampleHave)
        {
            e.x = st.sampleX;
            e.y = st.sampleY;
            e.z = st.sampleZ;
        }
        std::string const detail = how + " state=" + DungeonLeadKernel::ToString(st.state);
        g_telemetry.Push(DungeonLeadKernel::TelemetryFile::EventsV2,
                         BuildV2Line(e, st, "leader_disconnected", &detail,
                                     DungeonLeadKernel::JsonLine()
                                         .Str("how", how)
                                         .Str("last_state", DungeonLeadKernel::ToString(st.state))
                                         .Num("ms_gone", msGone)
                                         .Bool("position_known", st.sampleHave)
                                         .Done()));
    }

    // Closes out the session of a leader that has left the world, from the session's state alone
    // (its AI is gone): followers are put back by GUID, the run gets its terminal event and row.
    // Called by the guard pass for a leader the object map no longer has, and for a leader whose
    // logout the player hook saw (DungeonLead::OnPlayerLogout). World thread only.
    void CloseOutGoneLeader(ObjectGuid guid, char const* how)
    {
        bool const has = sDungeonRouteMgr.HasState(guid);
        DungeonLeadKernel::GoneLeaderStep const step = DungeonLeadKernel::DecideGoneLeader(
            has, has ? sDungeonRouteMgr.State(guid).state : DungeonLeadKernel::LeadState::Stopping);
        if (step == DungeonLeadKernel::GoneLeaderStep::Nothing)
            return;
        DungeonLeadState& goneSt = sDungeonRouteMgr.State(guid);
        if (step == DungeonLeadKernel::GoneLeaderStep::DropOnly)
        {
            // run summary was already written when Stop() ran - only the handback was pending
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} disconnected before the leader "
                      "handback was confirmed (run={})", goneSt.tankName, goneSt.runId);
            sDungeonRouteMgr.ResetState(guid);
            return;
        }
        LOG_INFO("playerbots.dungeonlead",
                 "[DungeonLead] {} left the world while leading ({}, run={}) - closing out the "
                 "session instead of leaving it silently active", goneSt.tankName, how, goneSt.runId);
        // The leader's own PlayerbotAI is gone (nothing to RestoreMember() it with),
        // but its followers are not - restore whichever of them are still resolvable before
        // the snapshots disappear with ResetState() below.
        RestoreSessionFollowers(goneSt.memberSnapshots, guid);
        ApplyNotedForcedExit(guid, goneSt);
        RecordLeaderDisconnected(guid, goneSt, "hard_disconnect", 0);
        DungeonLead::RecordRunSummary(guid, goneSt.tankName, "hard_disconnect");
        sDungeonRouteMgr.ResetState(guid);
    }

    // Leaders whose logout the player hook saw (it may run in a map thread), for the world thread.
    std::mutex g_logoutMtx;
    std::vector<ObjectGuid> g_loggedOut;

    // True only in the world thread (set by RunDeferredRequests(), which the world update calls
    // first): the thread a session is started and changed in. A bot's own AI tick runs in a map
    // update thread and hands its requests over (RequestStart / RequestStop).
    thread_local bool t_worldThread = false;
    bool OnWorldThread() { return t_worldThread; }

    // A "startdungeon" / "stopdungeon" heard in a bot's AI tick, for the world thread.
    struct DeferredRequest
    {
        enum class Kind : uint8_t { Start, Stop };
        Kind kind = Kind::Start;
        ObjectGuid bot;
        ObjectGuid master;  // who asked
        bool testMode = false;
        uint32 firstTs = 0;  // getMSTime() when it was heard
    };
    std::mutex g_requestMtx;
    std::vector<DeferredRequest> g_requests;

    constexpr uint32 kOrphanSweepMs = 5000;

    // The session's strategy on a bot, in either engine ("dungeon lead" is what IsOn() reads in the
    // non-combat engine; the combat engine has it too while a session runs).
    bool LeaderStrategyOn(PlayerbotAI* botAI)
    {
        return botAI->HasStrategy("dungeon lead", BOT_STATE_NON_COMBAT) ||
               botAI->HasStrategy("dungeon lead", BOT_STATE_COMBAT);
    }

    // A bot with the leader strategy and no session loses what a session adds (the lists of
    // DungeonLeadKernel::Orphan*Strips) and nothing else: a session's snapshot is gone with it, so
    // what the session switched off cannot be told from what the owner had off, and an owner's own
    // strategies stay. The bot store would otherwise give the strategy back at the next login, so
    // the cleaned set is written back (PlayerbotRepository::Save, the same call mod-playerbots makes
    // after a strategy change in chat). That is a synchronous database write, which is why only the
    // world thread's sweep and requests do it, never a bot's AI tick, and at most a few per pass.
    void CleanOrphanStrategies(PlayerbotAI* botAI)
    {
        using namespace DungeonLeadKernel;
        auto has = [botAI](BotState state) { return [botAI, state](char const* n) { return botAI->HasStrategy(n, state); }; };
        std::string const nonCombat = StrategyDelta(OrphanNonCombatStrips(), has(BOT_STATE_NON_COMBAT));
        std::string const combat = StrategyDelta(OrphanCombatStrips(), has(BOT_STATE_COMBAT));
        std::string const dead = StrategyDelta(OrphanDeadStrips(), has(BOT_STATE_DEAD));
        LOG_INFO("playerbots.dungeonlead",
                 "[DungeonLead] {} has the leader strategy but no session - removing non_combat='{}' combat='{}' "
                 "dead='{}' and saving the strategies", botAI->GetBot()->GetName(), nonCombat, combat, dead);
        if (!nonCombat.empty())
            botAI->ChangeStrategy(nonCombat, BOT_STATE_NON_COMBAT);
        if (!combat.empty())
            botAI->ChangeStrategy(combat, BOT_STATE_COMBAT);
        if (!dead.empty())
            botAI->ChangeStrategy(dead, BOT_STATE_DEAD);
        PlayerbotRepository::instance().Save(botAI);
    }

    DungeonLeadKernel::DeferredStartFacts StartFacts(Player* bot, PlayerbotAI* botAI, Player* master)
    {
        DungeonLeadKernel::DeferredStartFacts f;
        f.botPresent = bot && bot->IsInWorld() && botAI;
        f.masterPresent = master && master->IsInWorld();
        Group* group = f.botPresent ? bot->GetGroup() : nullptr;
        f.hasGroup = group != nullptr;
        f.inFiveMan = f.botPresent && DungeonLead::InFiveMan(bot);
        f.requesterMayLead = group && f.masterPresent &&
                             (group->GetLeaderGUID() == bot->GetGUID() || group->GetLeaderGUID() == master->GetGUID());
        return f;
    }

    // What the player is told when a start is refused; null where nobody is left to tell.
    char const* StartRefusal(DungeonLeadKernel::DeferredStart verdict)
    {
        switch (verdict)
        {
            case DungeonLeadKernel::DeferredStart::NoGroup:       return "startdungeon: I'm not in a group";
            case DungeonLeadKernel::DeferredStart::NotInDungeon:  return "startdungeon: only works inside a 5-man dungeon";
            case DungeonLeadKernel::DeferredStart::NotLeader:     return "startdungeon: only the current party leader can start this";
            default:                                              return nullptr;
        }
    }

    // Queues a request for the world thread; a repeat of the request just before it is not queued.
    DungeonLeadKernel::DeferredEnqueue Enqueue(DeferredRequest request)
    {
        request.firstTs = getMSTime();
        std::lock_guard<std::mutex> lock(g_requestMtx);
        std::vector<DungeonLeadKernel::DeferredKey> waiting;
        waiting.reserve(g_requests.size());
        for (DeferredRequest const& r : g_requests)
            waiting.push_back({uint8(r.kind), r.bot.GetRawValue()});
        DungeonLeadKernel::DeferredEnqueue const verdict = DungeonLeadKernel::DecideDeferredEnqueue(
            uint32(g_requests.size()),
            DungeonLeadKernel::IsDuplicateRequest(waiting, {uint8(request.kind), request.bot.GetRawValue()}));
        if (verdict == DungeonLeadKernel::DeferredEnqueue::Queue)
            g_requests.push_back(request);
        else if (verdict == DungeonLeadKernel::DeferredEnqueue::Full)
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} requests waiting for the world thread - request dropped",
                      g_requests.size());
        return verdict;
    }
}

void DungeonLead::RequestStart(PlayerbotAI* botAI, Player* master, bool testMode)
{
    DeferredRequest r;
    r.kind = DeferredRequest::Kind::Start;
    r.bot = botAI->GetBot()->GetGUID();
    r.master = master ? master->GetGUID() : ObjectGuid::Empty;
    r.testMode = testMode;
    // a repeated whisper is the request already waiting; only a full list is "busy"
    if (Enqueue(r) == DungeonLeadKernel::DeferredEnqueue::Full)
        botAI->TellMaster("startdungeon: busy - ask again in a moment");
}

void DungeonLead::RequestStop(PlayerbotAI* botAI, Player* master)
{
    DeferredRequest r;
    r.kind = DeferredRequest::Kind::Stop;
    r.bot = botAI->GetBot()->GetGUID();
    r.master = master ? master->GetGUID() : ObjectGuid::Empty;
    if (Enqueue(r) == DungeonLeadKernel::DeferredEnqueue::Full)
        botAI->TellMaster("stopdungeon: busy - ask again in a moment");
}

void DungeonLead::RunDeferredRequests()
{
    t_worldThread = true;
    std::vector<ObjectGuid> loggedOut;
    std::vector<DeferredRequest> requests;
    {
        std::lock_guard<std::mutex> lock(g_logoutMtx);
        loggedOut.swap(g_loggedOut);
    }
    {
        std::lock_guard<std::mutex> lock(g_requestMtx);
        requests.swap(g_requests);
    }

    // A leader that logged out has no AI to stop its session: closed out from its state, at once
    // (also when the bot is already back, which the orphan sweep then finds with its strategies).
    for (ObjectGuid const& guid : loggedOut)
        CloseOutGoneLeader(guid, "logout");

    std::vector<DeferredRequest> again;  // bots mid-teleport: tried again next tick, in their order
    for (DeferredRequest const& r : requests)
    {
        // FindPlayer only knows players in the world; a bot in a teleport is still connected
        Player* bot = ObjectAccessor::FindConnectedPlayer(r.bot);
        Player* master = r.master.IsEmpty() ? nullptr : ObjectAccessor::FindPlayer(r.master);
        PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
        DungeonLeadKernel::DeliveryFacts delivery;
        delivery.connected = bot != nullptr;
        delivery.inWorld = bot && bot->IsInWorld();
        delivery.hasAi = botAI != nullptr;
        delivery.waitedMs = getMSTimeDiff(r.firstTs, getMSTime());
        switch (DungeonLeadKernel::DecideDelivery(delivery))
        {
            case DungeonLeadKernel::Delivery::Run:
                break;
            case DungeonLeadKernel::Delivery::Retry:
                again.push_back(r);
                continue;
            case DungeonLeadKernel::Delivery::GiveUp:
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} request not carried out: out of the world for {} ms",
                         bot->GetName(), delivery.waitedMs);
                if (botAI)
                    botAI->TellMasterNoFacing(r.kind == DeferredRequest::Kind::Start
                                                  ? "startdungeon: I was out of the world - ask again"
                                                  : "stopdungeon: I was out of the world - ask again");
                continue;
            case DungeonLeadKernel::Delivery::Gone:
                continue;
        }

        if (r.kind == DeferredRequest::Kind::Start)
        {
            DungeonLeadKernel::DeferredStart const verdict =
                DungeonLeadKernel::DecideDeferredStart(StartFacts(bot, botAI, master));
            if (verdict != DungeonLeadKernel::DeferredStart::Start)
            {
                if (char const* text = StartRefusal(verdict))
                    botAI->TellMaster(text);
                continue;
            }
            // whoever started it, the same checks ran when the request was heard
            if (!DungeonLead::StartSession(botAI, bot->GetGroup(), DungeonLeadSessionOrigin::Manual, master, r.testMode))
                botAI->TellMaster("startdungeon: a dungeon lead session is already running in this group");
            continue;
        }

        switch (DungeonLeadKernel::DecideStopRequest(DungeonLead::HasSession(botAI), LeaderStrategyOn(botAI)))
        {
            case DungeonLeadKernel::StopRequest::Nothing:
                break;  // nothing was running here: no event, no run row, no reset
            case DungeonLeadKernel::StopRequest::CleanOrphan:
                CleanOrphanStrategies(botAI);
                ResetPositions(botAI);
                break;
            case DungeonLeadKernel::StopRequest::StopSession:
                // log BEFORE Stop() - it erases the route/session state RecordEvent reads
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} STOP by master", bot->GetName());
                DungeonLead::RecordEvent(botAI, "stop", "");
                // A human explicitly typing "stopdungeon" is a deliberate end to a run too - it reads
                // the same in DungeonLeadRuns.csv as any other terminal reason.
                DungeonLead::RecordRunSummary(botAI, "stopdungeon_by_master");
                DungeonLead::Stop(botAI, true);
                ResetPositions(botAI);
                break;
        }
        botAI->TellMaster("Dungeon lead: OFF");
    }

    if (!again.empty())
    {
        std::lock_guard<std::mutex> lock(g_requestMtx);
        g_requests.insert(g_requests.begin(), again.begin(), again.end());
    }
}

void DungeonLead::SweepOrphanStrategies()
{
    // A bot that comes back from a logout can carry the leader strategy the bot store kept while the
    // session it belonged to is long gone; the strategy would drive a bot that leads nothing. The
    // players are collected under the holder's lock and acted on after it is released.
    static uint32 lastTs = 0;
    uint32 const now = getMSTime();
    if (lastTs && getMSTimeDiff(lastTs, now) < kOrphanSweepMs)
        return;
    lastTs = now;

    std::vector<ObjectGuid> found;
    {
        std::shared_lock<std::shared_mutex> lock(*HashMapHolder<Player>::GetLock());
        for (auto const& kv : ObjectAccessor::GetPlayers())
        {
            Player* p = kv.second;
            if (!p || !p->IsInWorld())
                continue;
            PlayerbotAI* ai = GET_PLAYERBOT_AI(p);
            if (ai && LeaderStrategyOn(ai) && !DungeonLead::HasSession(ai))
                found.push_back(kv.first);
        }
    }
    // each one is a database write: a few per pass, the rest at the next
    constexpr uint32 kMaxCleanedPerPass = 4;
    uint32 cleaned = 0;
    for (ObjectGuid const& guid : found)
    {
        if (cleaned >= kMaxCleanedPerPass)
        {
            lastTs = 0;  // the next world tick continues
            break;
        }
        Player* p = ObjectAccessor::FindPlayer(guid);
        PlayerbotAI* ai = p && p->IsInWorld() ? GET_PLAYERBOT_AI(p) : nullptr;
        if (ai && DungeonLeadKernel::DecideOrphan(DungeonLead::HasSession(ai), LeaderStrategyOn(ai)) ==
                      DungeonLeadKernel::OrphanStep::StripStrategies)
        {
            CleanOrphanStrategies(ai);
            ++cleaned;
        }
    }
}

void DungeonLead::OnPlayerLogout(Player* player)
{
    // Only a session's leader has an entry; this is a read under the manager's own lock, so it is
    // safe whichever thread the logout runs in. The close-out itself is the world thread's.
    //
    // What a logout means for the others of a session:
    //  - a member bot: nothing here; it leaves the group (mod-playerbots) and the party's recovery
    //    deals with a lost member; when the session stops, its snapshot is restored if it is online.
    //  - the session's player: nothing here either. A dropped connection leaves the player a group
    //    member and is what the wait for the player covers; a clean logout takes a non-dungeon-finder
    //    player out of the group (the normal recovery windows then apply) and logs out the bots that
    //    player added himself (mod-playerbots' LogoutAllBots) - if one of them is the session's
    //    leader, that is a leader's logout above and the session ends with it. Bots the server runs
    //    stay, and so does their session.
    if (!player || !sDungeonRouteMgr.HasState(player->GetGUID()))
        return;
    std::lock_guard<std::mutex> lock(g_logoutMtx);
    if (std::find(g_loggedOut.begin(), g_loggedOut.end(), player->GetGUID()) == g_loggedOut.end())
        g_loggedOut.push_back(player->GetGUID());
}

// The crowd control of a fight that no pull plan covers (AiPlayerbot.DungeonLead.CcInFight), from the guard pass right after the
// target plan was updated, so that the skull and the cross of this pass are known and are not held. The units are the creatures
// that attack members of the party, as the combat evidence counts them. Cheap where the setting is off or nobody fights.
static void PlanFightCc(PlayerbotAI* botAI, DungeonLeadState& st, Group* group)
{
    Player* bot = botAI->GetBot();
    if ((!sDungeonLeadConfig.dungeonLeadCcInFight && !sDungeonLeadConfig.dungeonLeadCcExtras) || !bot->IsInCombat() || !st.fightStartTs)
        return;
    std::vector<Creature*> fightCreatures;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member->GetMapId() != bot->GetMapId())
            continue;
        for (Unit* a : member->getAttackers())
            if (Creature* c = a ? a->ToCreature() : nullptr)
                if (!DungeonLeadKernel::StuckIgnored(st.stuckIgnored, c->GetGUID().GetRawValue()) &&
                    std::find(fightCreatures.begin(), fightCreatures.end(), c) == fightCreatures.end())
                    fightCreatures.push_back(c);
    }
    if (!fightCreatures.empty())
    {
        DungeonLead::CcOpen::PlanInFight(botAI, st, fightCreatures);
        DungeonLead::CcOpen::PlanExtras(botAI, st, fightCreatures);
    }
}

void DungeonLead::GuardActiveSessions()
{
    // Called every world tick from PlayerbotsWorldScript::OnUpdate - throttle internally so the
    // call site there stays a single unconditional line, not something that needs its own timer.
    //
    // Thread-affinity: this mutates bot AI state from the WORLD thread while bots' own AI ticks run
    // on MAP UPDATE threads. They cannot race because of AC's own fork-join barrier:
    // World::Update() calls sMapMgr->Update(diff) (World.cpp) BEFORE sScriptMgr->OnWorldUpdate(diff)
    // (the hook that invokes PlayerbotsWorldScript::OnUpdate, i.e. this function). MapMgr::Update()
    // (MapMgr.cpp) schedules every map's update and then calls m_updater.wait(), which blocks
    // (MapUpdater.cpp) until every dispatched map-update task has finished. So no map thread is
    // still ticking any bot's AI when this runs for the same world tick. Needs re-checking only if
    // AC's fork-join ordering in World::Update() ever changes.
    static uint32 lastRunTs = 0;
    uint32 now = getMSTime();
    if (lastRunTs && now - lastRunTs < 2000)
        return;
    lastRunTs = now;

    // Wall time of this pass, whatever path it leaves by (heartbeat guard_us)
    struct PassTimer
    {
        std::chrono::steady_clock::time_point const start = std::chrono::steady_clock::now();
        ~PassTimer()
        {
            auto const us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
            g_guardCost.Add(uint32(std::min<int64>(us.count(), std::numeric_limits<uint32>::max())));
        }
    } passTimer;

    // Where the time goes (heartbeat guard_parts_us): each Mark() charges the time since the last one to the section
    // that was running and starts the next. A `continue` below needs no care: the next session begins with a Mark.
    struct SectionClock
    {
        using Section = DungeonLeadKernel::GuardSection;
        std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
        Section current = Section::Setup;

        void Mark(Section next)
        {
            auto const t = std::chrono::steady_clock::now();
            auto const us = std::chrono::duration_cast<std::chrono::microseconds>(t - last).count();
            g_guardParts.Charge(current, uint32(std::min<int64>(us, std::numeric_limits<uint32>::max())));
            last = t;
            current = next;
        }

        ~SectionClock()
        {
            Mark(Section::Setup);
            g_guardParts.EndPass();
        }
    } sections;

    for (ObjectGuid const& guid : sDungeonRouteMgr.GetActiveSessionGuids())
    {
        sections.Mark(DungeonLeadKernel::GuardSection::Setup);
        if (!sDungeonRouteMgr.HasState(guid))
            continue;  // closed out earlier in this pass
        Player* bot = ObjectAccessor::FindPlayer(guid);
        // A bot that hard-disconnects (logs out, character deleted from memory - ObjectAccessor can
        // no longer find it at all, distinct from bot->IsInWorld()==false, which a bot mid-teleport
        // hits routinely and is NOT a reason to tear anything down) never runs any Stop() call
        // site. Close it out here instead: record it as its own terminal reason and stop tracking
        // it.
        if (!bot)
        {
            CloseOutGoneLeader(guid, "not found");
            continue;
        }
        // A leader out of the world (mid-teleport) is skipped - routinely for a second or two - but
        // not forever: past kNotInWorldLimitMs the session is closed out like a hard disconnect,
        // instead of staying active with no events until a campaign timeout.
        if (!bot->IsInWorld() || !GET_PLAYERBOT_AI(bot))
        {
            DungeonLeadState& absentSt = sDungeonRouteMgr.State(guid);
            uint32 const absentNow = getMSTime();
            if (!absentSt.notInWorldSince)
                absentSt.notInWorldSince = absentNow;
            uint32 const absentMs = getMSTimeDiff(absentSt.notInWorldSince, absentNow);
            if (absentMs >= kNotInWorldWarnMs && !absentSt.notInWorldLogged)
            {
                absentSt.notInWorldLogged = true;
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} not in world for {} ms while leading (run={}, "
                          "in_world={}, map={}, pos=({:.1f},{:.1f},{:.1f}))", bot->GetName(), absentMs, absentSt.runId,
                          bot->IsInWorld(), bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
            }
            if (absentMs < kNotInWorldLimitMs)
                continue;
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} still not in world after {} ms - closing out the "
                      "session (run={})", bot->GetName(), absentMs, absentSt.runId);
            if (absentSt.state != DungeonLeadKernel::LeadState::Stopping)
            {
                RestoreSessionFollowers(absentSt.memberSnapshots, guid);
                ApplyNotedForcedExit(guid, absentSt);
                RecordLeaderDisconnected(guid, absentSt, "leader_not_in_world", absentMs);
                DungeonLead::RecordRunSummary(guid, absentSt.tankName, "leader_not_in_world");
            }
            sDungeonRouteMgr.ResetState(guid);
            continue;
        }
        PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
        {
            DungeonLeadState& present = sDungeonRouteMgr.State(guid);
            present.notInWorldSince = 0;
            present.notInWorldLogged = false;
        }

        // The party was taken out of the dungeon (the core reset the instance, or a teleport kept coming
        // and was let through): the run ends here, with that as its reason.
        if (DungeonLead::EndForcedExit(botAI))
            continue;

        // Starting/Stopping sessions only wait for a leadership change - none of the strategy
        // reassertion or wipe handling below applies until (or after) the tank actually leads.
        if (!DungeonLeadKernel::IsActive(sDungeonRouteMgr.State(guid).state))
        {
            ReconcileLeadership(botAI);
            continue;
        }

        Group* group = bot->GetGroup();
        if (!group)
        {
            // A groupless active session (disband, or the leader was removed) is terminated the
            // same way every other guarded ending is: record why, then Stop() - which, since this
            // group is gone, restores the leader's own snapshot and every follower it can still
            // resolve by GUID (see RestoreSessionFollowers), skips the group-only
            // mark-clearing/handback work, and releases the session.
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead] {} has no group while leading (run={}) - ending the session",
                     bot->GetName(), sDungeonRouteMgr.State(guid).runId);
            DungeonLead::RecordRunSummary(botAI, "group_lost");
            DungeonLead::Stop(botAI, /*giveLeaderBack*/ false);
            continue;
        }

        // The route-walk action does not run while the leader is dead, so death and wipe recovery
        // are driven from here, through DungeonLeadBrain::Update() below (WipeRecovery state,
        // WipeRecoverySeconds / MaxWipesPerRun give-up). Upstream's own dead-state chain (release,
        // corpse run, resurrect) works but needs minutes.
        DungeonLeadState& st = sDungeonRouteMgr.State(guid);

        // Latch which dungeon this session is actually in, as soon as the leader is standing in
        // one. st.mapId is otherwise only set by ResolveRoute(), which runs from the route-walk
        // action - and that action is deliberately suppressed while the party is in combat. A
        // party that wipes on the first pull would never reach it, leaving st.mapId at 0 with
        // nothing for the recovery below to compare against. ResolveRoute() still owns the value
        // afterwards - it re-derives map and instance together on its first pass.
        if (!st.mapId && bot->IsAlive() && DungeonLead::InFiveMan(bot))
        {
            st.mapId = bot->GetMapId();
            st.instanceId = bot->GetInstanceId();
        }
        sections.Mark(DungeonLeadKernel::GuardSection::Observe);
        DungeonLead::SamplePosition(botAI, st);
        DungeonLead::ObserveCombatEvidence(botAI, st, group);
        DungeonLead::ObserveEvades(botAI, st);
        DungeonLead::ObserveFirstHits(botAI, st);

        // Dead party bots - leader included - come back the way players do (DungeonRunBack.cpp):
        // a resurrection in place, or release, a ghost's walk to the portal and the walk to the party.
        sections.Mark(DungeonLeadKernel::GuardSection::Recover);
        DungeonLead::RecoverStrandedMembers(botAI, st);
        DungeonLead::SimPlayerTick(botAI, st);
        DungeonLead::KeepInstanceValid(botAI);
        DungeonLead::FireAreaTriggers(botAI, st);
        DungeonLead::AssistEvent(botAI, st);

        // Death, wipe recovery and its give-up live in the brain (WipeRecovery state).
        sections.Mark(DungeonLeadKernel::GuardSection::Party);
        DungeonPartySnapshot const party = DungeonPartyState::Evaluate(botAI);
        // The hold for a dead player is judged on every pass, also while the leader is dead (it ends
        // then): before the checks that skip a corpse.
        DungeonLead::HoldForPlayer(botAI, st, party);
        // The player's own "oom" hold and the healer's word about its drinking, from party chat.
        DungeonLead::StepPartyChat(botAI, st, party);
        DungeonLead::StepDrinkOrder(botAI, st, party);
        // The moon's lifecycle runs here, every pass: as an action of the leader's own AI it
        // competes with the tank's combat actions and in a fight rarely gets a turn, so landings
        // went unseen and releases came late or early.
        DungeonLead::CheckCcMark(botAI);
        sections.Mark(DungeonLeadKernel::GuardSection::Target);
        DungeonTargetManager::Update(botAI);
        DungeonTargetManager::PeelHealer(botAI);
        DungeonTargetManager::GoToFarFight(botAI);
        PlanFightCc(botAI, st, group);
        sections.Mark(DungeonLeadKernel::GuardSection::Pull);
        DungeonPullController::Update(botAI, party);
        sections.Mark(DungeonLeadKernel::GuardSection::Controllers);
        // The pull controller can end the session (out of attempts -> FailObjective -> Stop). The
        // rest of this pass must not run for it: the "strategy missing" repair below would take the
        // stopped session for an external AI reset and switch it back on.
        if (!sDungeonRouteMgr.HasState(guid) || !DungeonLeadKernel::IsActive(sDungeonRouteMgr.State(guid).state))
            continue;
        if (!DungeonInteractionController::Update(botAI))
            continue;  // session ended (blocked for good)
        if (!DungeonRecoveryController::Update(botAI, party))
            continue;  // session ended (recovery failed)
        if (!DungeonLeadBrain::Update(botAI, party))
            continue;  // session ended (wipe give-up)
        // Telemetry of a member that is hurt and not healed: from here only, the world thread while no map updates
        // (it reads other bots' AI and engines), never from the leader's own AI tick.
        DungeonLead::NoteActionsPass(party);
        DungeonLead::HealProbePass(botAI, st, party);
        if (!DungeonLead::CheckRouteEnd(botAI, st, party))
            continue;  // session ended (the route is over)
        if (!DungeonLead::WatchSessionLiveness(botAI, st, party))
            continue;  // session ended (stalled)
        if (!bot->IsAlive())
            continue;  // nothing below applies to a corpse
        DungeonLead::FollowDrop(botAI, st);
        DungeonLead::TickJumpStep(botAI, st, party);
        DungeonLead::UpdateJumpHolds(botAI, st);

        // Observability only - the reapply below is unconditional regardless of this check (a
        // FOLLOWER-only wipe wouldn't show up here at all, see below), but logging specifically
        // when the LEADER's own strategy was found missing gives a direct, queryable confirmation
        // that a wipe actually happened and was healed here, instead of having to infer it by
        // elimination from "AI was reset to defaults" chat lines plus "nothing else could have
        // reapplied it".
        sections.Mark(DungeonLeadKernel::GuardSection::Strategies);
        if (!DungeonLead::IsOn(botAI))
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} strategy was missing (external AI reset) - "
                     "reconciliation loop restoring it", bot->GetName());
            DungeonLead::RecordEvent(botAI, "strategy_restored", "external reset detected");
        }

        // Snapshot any current member this session does not already own, before the (possibly
        // first) mutation below - StartSession() only snapshots who was in the group at
        // "startdungeon"; a bot who joined afterward must be restorable by Stop() too.
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == bot || DungeonLead::IsSimulatedPlayer(member))
                continue;
            PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
            if (!memberAI || !memberAI->GetAiObjectContext())
                continue;
            bool const owned = std::any_of(st.memberSnapshots.begin(), st.memberSnapshots.end(),
                [&](DungeonLeadMemberSnapshot const& s) { return s.guid == member->GetGUID(); });
            if (!owned)
                st.memberSnapshots.push_back(SnapshotMember(member, memberAI));
        }

        // Unconditional, not "only if something looks wrong": ApplyLeaderFollowerStrategies is
        // idempotent, and checking only the leader's own HasStrategy("dungeon lead") would miss the
        // case where only a FOLLOWER's strategy got wiped (its own independent packet-processing
        // tick, not tied to the leader's at all) while the leader's own happened to survive - hence
        // logWipeDetection=true here, which checks and logs each follower individually too. Cheap
        // enough at the handful of concurrent sessions a server actually has running at once.
        ApplyLeaderFollowerStrategies(botAI, group, /*logWipeDetection*/ true);
    }
}

void DungeonLead::Stop(PlayerbotAI* botAI, bool giveLeaderBack)
{
    Player* bot = botAI->GetBot();
    if (!sDungeonRouteMgr.HasState(bot->GetGUID()))
        return;  // nothing to stop

    switch (sDungeonRouteMgr.State(bot->GetGUID()).state)
    {
        case DungeonLeadKernel::LeadState::Stopping:
            return;  // already stopped, handback in flight - GuardActiveSessions() finishes it
        case DungeonLeadKernel::LeadState::Starting:
            // nothing applied yet (strategies wait for confirmed leadership), so nothing to restore
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} stopped while still acquiring leadership",
                     bot->GetName());
            sDungeonRouteMgr.ResetState(bot->GetGUID());
            return;
        default:
            break;
    }

    // capture what we own BEFORE the state disappears below - ResetState() erases ccGuid/skullGuid/
    // memberSnapshots: an active moon mark must be released (or its target stays excluded from
    // normal DPS priority) and followers need their way back to what they were doing before
    // "startdungeon".
    DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
    ObjectGuid const ownedCc = st.ccGuid;
    ObjectGuid const ownedSkull = st.skullGuid;
    ObjectGuid const ownedCross = st.crossGuid;
    ObjectGuid const ownedSquare = st.squareGuid;
    std::vector<DungeonLeadMemberSnapshot> const snapshots = st.memberSnapshots;
    DungeonLeadMemberSnapshot const leaderSnap = st.leaderSnapshot;
    bool const hasLeaderSnap = st.hasLeaderSnapshot;
    if (st.shotRangeGiven)
        botAI->GetAiObjectContext()->GetValue<float>("range", "shoot")->Set(0.0f);  // it had none before
    ObjectGuid handbackTo;

    // Full Reset() rather than just stripping "-dungeon lead,-dungeon lead pull"/"-mark rti": "startdungeon"
    // itself calls Reset() before adding its own strategies, so anything the leader had beyond
    // dungeon-lead's own additions (e.g. "+cc"/"+mark rti", also added to the leader's own combat
    // state at start) is not tracked and would not be removed by the narrow -/- pair alone.
    botAI->Reset();

    // Upstream Reset() alone does not reliably strip an active strategy back off, so IsOn() could
    // still read true here. Restore the leader to its exact pre-"startdungeon" snapshot (the same
    // RestoreMember() path used for every follower below) rather than trusting Reset()'s side
    // effects, then verify the postcondition explicitly.
    if (hasLeaderSnap)
        RestoreMember(botAI, leaderSnap);
    if (DungeonLead::IsOn(botAI))
        LOG_ERROR("playerbots.dungeonlead",
                   "[DungeonLead] {} Stop() completed but IsOn() is still true (hasLeaderSnapshot={}) "
                   "- dungeon lead did not actually turn off",
                   bot->GetName(), hasLeaderSnap);

    // Restore every member this session actually touched, resolved by GUID rather than live
    // GroupReference traversal - this restores a member who already left the group, and still runs
    // when the group itself is gone (GuardActiveSessions' group-loss guard calls Stop() too).
    RestoreSessionFollowers(snapshots, bot->GetGUID());
    DungeonLead::PetHold::Forget(bot);
    // the party's bots stay watched for a while (and held on the ground when a real player of the party is in the water)
    {
        std::vector<DungeonLeadMemberSnapshot> tailSnaps = snapshots;
        if (hasLeaderSnap)
            tailSnaps.push_back(leaderSnap);
        DungeonLead::DrownGuardSessionEnded(bot->GetGUID(), MakeRunTag(sDungeonRouteMgr.State(bot->GetGUID())), bot->GetGroup(),
                                            tailSnaps);
    }

    if (Group* group = bot->GetGroup())
    {
        // A current member with no snapshot joined (and was mutated by the reconciliation loop)
        // before GuardActiveSessions' own snapshot-on-sight pass ever got to it - possible only in
        // the same tick a bot joins and this session is stopped. Fall back to the default rather
        // than leaving it stuck on dungeon-lead's own formation.
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == bot || DungeonLead::IsSimulatedPlayer(member))
                continue;
            bool const hasSnapshot = std::any_of(snapshots.begin(), snapshots.end(),
                [&](DungeonLeadMemberSnapshot const& s) { return s.guid == member->GetGUID(); });
            if (hasSnapshot)
                continue;
            PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
            if (!memberAI || !memberAI->GetAiObjectContext())
                continue;
            if (FormationValue* fv = dynamic_cast<FormationValue*>(
                    memberAI->GetAiObjectContext()->GetValue<Formation*>("formation")))
                fv->Load("chaos");
        }

        // only clear marks we actually placed - never touch one the player set/changed since
        if (group->GetTargetIcon(RtiTargetValue::starIndex) == bot->GetGUID())
            group->SetTargetIcon(RtiTargetValue::starIndex, bot->GetGUID(), ObjectGuid::Empty);
        if (!ownedSkull.IsEmpty() && group->GetTargetIcon(RtiTargetValue::skullIndex) == ownedSkull)
            group->SetTargetIcon(RtiTargetValue::skullIndex, bot->GetGUID(), ObjectGuid::Empty);
        if (!ownedCross.IsEmpty() && group->GetTargetIcon(RtiTargetValue::crossIndex) == ownedCross)
            group->SetTargetIcon(RtiTargetValue::crossIndex, bot->GetGUID(), ObjectGuid::Empty);
        if (!ownedSquare.IsEmpty() && group->GetTargetIcon(RtiTargetValue::squareIndex) == ownedSquare)
            group->SetTargetIcon(RtiTargetValue::squareIndex, bot->GetGUID(), ObjectGuid::Empty);
        if (!ownedCc.IsEmpty() && group->GetTargetIcon(RtiTargetValue::moonIndex) == ownedCc)
            group->SetTargetIcon(RtiTargetValue::moonIndex, bot->GetGUID(), ObjectGuid::Empty);

        Player* master = botAI->GetMaster();
        if (giveLeaderBack && master && master != bot && group->IsMember(master->GetGUID()) &&
            group->GetLeaderGUID() == bot->GetGUID())
            handbackTo = master->GetGUID();
    }

    if (handbackTo.IsEmpty())
    {
        sDungeonRouteMgr.ResetState(bot->GetGUID());
        return;
    }

    // Stopping is a WAIT for the original leader to be confirmed back, not the end of this run's
    // life - ReconcileLeadership() calls ResetState() once the handback concludes (Confirmed, or
    // GiveUp/Abandon). The existing state is mutated in place, so the run's telemetry lineage
    // (eventSeq, sessionStartTs, campaign/scenario/route identity, outcome and failure fields)
    // stays intact for any event or RecordRunSummary while the handback is pending.
    DungeonLeadState& stopping = sDungeonRouteMgr.State(bot->GetGUID());
    DungeonLeadBrain::TransitionTo(botAI, stopping, DungeonLeadKernel::LeadState::Stopping,
                                   DungeonLeadKernel::TransitionReason::StopRequested);
    // Queueing the handback is not the handback: the session stays registered
    // as Stopping - strategies are already restored above, so nothing else runs for it - until
    // GuardActiveSessions() observes the original owner as leader again, retrying a bounded
    // number of times. A failed enqueue counts as an attempt and is retried the same way.
    BeginLeadershipTransfer(bot, stopping, handbackTo, bot->GetGUID());
    RequestLeadership(bot, stopping);
}

bool DungeonLead::EndForcedExit(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    ObjectGuid const guid = bot->GetGUID();
    if (!sDungeonRouteMgr.HasState(guid))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(guid);
    ForcedExitNote note;
    if (!PeekForcedExit(guid, st.runId, note))
        return false;
    ForgetForcedExit(guid);
    if (DungeonLeadKernel::DecideForcedExit(note.why, st.runSummaryRecorded) != DungeonLeadKernel::ForcedExitStep::End)
        return false;  // the run has its result already

    ApplyForcedExitOutcome(st, note.why);
    char const* const name = ForcedExitName(note.why);
    LOG_INFO("playerbots.dungeonlead",
             "[DungeonLead] {} {} - ending the run (run={}, map={} instance={}, first seen on {})", bot->GetName(), name,
             st.runId, note.mapId, note.instanceId, note.who);
    DungeonLead::RecordEvent(botAI, name,
                             "who=" + note.who + " map=" + std::to_string(note.mapId) + " instance=" +
                                 std::to_string(note.instanceId) + " state=" + DungeonLeadKernel::ToString(st.state),
                             DungeonLeadKernel::JsonLine()
                                 .Str("who", note.who)
                                 .Num("map", note.mapId)
                                 .Num("instance", note.instanceId)
                                 .Str("last_state", DungeonLeadKernel::ToString(st.state))
                                 .Num("step", uint32_t(st.stepIndex))
                                 .Done());

    // A real player's party hears one line; a party of bots is told nothing.
    bool realPlayer = false;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->GetSource())
                realPlayer = realPlayer || IsRealPlayer(member);
    std::string const say = DungeonLeadKernel::ForcedExitSay(note.why, realPlayer);
    if (!say.empty())
        botAI->SayToParty(say);

    DungeonLead::RecordRunSummary(botAI, name);
    DungeonLead::Stop(botAI, true);
    return true;
}

namespace
{
    // The spellbook of a bot against the capability table (ValidationSpellbookCheck): what it has for the table's
    // categories, and what differs from what a pool bot of its class, talent tree and level has. A druid whose tree is
    // read as a cat is the Feral tree. Pet spells are not in the table and not read.
    DungeonLeadKernel::SpellbookDiff ReadSpellbook(Player* member, int& tab)
    {
        uint32 const tabRead = AiFactory::GetPlayerSpecTab(member);
        tab = tabRead <= 2 ? int(tabRead) : (member->getClass() == CLASS_DRUID ? 1 : 0);
        return DungeonLeadKernel::DiffSpellbook(sDungeonLeadConfig.dungeonLeadCapabilityTable, member->getClass(), tab,
                                                member->GetLevel(), [member](uint32 spell) { return member->HasSpell(spell); });
    }

    // The party fit check of a validation run's start (ValidationFitCheck): every member of the group that stands on
    // the leader's map, a real player's character as well as a bot, read off the player object: its level, what it
    // wears (the numbers of the party_roster event), the highest level any item of it needs and, with the gear band file
    // in use, the items that no row of the tier's band names. With `bookMode` (ValidationSpellbookCheck) a bot's
    // spellbook is compared with the capability table as well: with 1 a difference is the reason `spellbook`, with 2 it
    // is only written down; without `checkFit` that is all that is checked. Returns false when a member does not fit; `json` is the run context either
    // way: one object per member, `why` the members and the words of what does not fit.
    bool PartyFits(Group* group, Player* leader, uint32 tier, bool checkFit, uint32 bookMode, std::string& json,
                   std::string& why)
    {
        DungeonLeadKernel::GearBands const& bands = sDungeonLeadConfig.dungeonLeadGearBands;
        DungeonLeadKernel::BandTier const* const band = bands.Tier(tier);
        bool const checkItems = checkFit && sDungeonLeadConfig.dungeonLeadValidationGearBands && band;
        bool all = true;
        std::string members;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || !member->IsInWorld() || member->GetMapId() != leader->GetMapId())
                continue;
            std::vector<DungeonLeadKernel::GearItem> worn;
            DungeonLeadKernel::FitFacts facts;
            facts.level = member->GetLevel();
            facts.offBand = checkItems ? 0 : -1;
            bool const isBot = GET_PLAYERBOT_AI(member) != nullptr && !DungeonLead::IsSimulatedPlayer(member);
            std::string bookJson;
            if (bookMode && GET_PLAYERBOT_AI(member) != nullptr)
            {
                int tab = 0;
                DungeonLeadKernel::SpellbookDiff const diff = ReadSpellbook(member, tab);
                // mode 2 only records: the difference is in the dump, not a reason
                if (bookMode == 1)
                    facts.spellbook = int(diff.missing.size() + diff.extra.size());
                bookJson = DungeonLeadKernel::SpellbookJson(diff, tab);
                if (diff.Differs() || !diff.extraKnown.empty())
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} spellbook against the capability table (tree {}): "
                             "{} missing, {} extra, {} extra_known{}", member->GetName(), tab, diff.missing.size(),
                             diff.extra.size(), diff.extraKnown.size(), bookMode == 2 ? " (log only)" : "");
            }
            for (uint8 slot = EQUIPMENT_SLOT_START; checkFit && slot < EQUIPMENT_SLOT_END; ++slot)
            {
                Item const* item = member->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
                ItemTemplate const* tpl = item ? item->GetTemplate() : nullptr;
                if (!tpl)
                    continue;
                DungeonLeadKernel::GearItem g;
                g.slot = slot;
                g.itemLevel = tpl->ItemLevel;
                g.quality = uint8(std::min<uint32>(tpl->Quality, 7));
                g.inventoryType = uint8(tpl->InventoryType);
                worn.push_back(g);
                if (DungeonLeadKernel::GearSlotCounts(slot))
                {
                    facts.maxReqLevel = std::max<uint32>(facts.maxReqLevel, tpl->RequiredLevel);
                    if (checkItems)
                    {
                        auto const inBand = bands.items.find(tier);
                        if (inBand == bands.items.end() || !inBand->second.count(tpl->ItemId))
                            ++facts.offBand;
                    }
                }
            }
            facts.gear = DungeonLeadKernel::SummarizeGear(worn.data(), worn.size());
            std::vector<std::string> const reasons =
                checkFit ? DungeonLeadKernel::FitReasons(facts, tier, band)
                         : facts.spellbook > 0 ? std::vector<std::string>{"spellbook"} : std::vector<std::string>();
            std::string words;
            for (std::string const& r : reasons)
                words += (words.empty() ? "" : ",") + r;
            if (!reasons.empty())
            {
                all = false;
                why += (why.empty() ? "" : "; ") + member->GetName() + ":" + words;
            }
            DungeonLeadKernel::JsonLine memberLine;
            memberLine.Str("name", member->GetName())
                .Num("class", uint32_t(member->getClass()))
                .Bool("bot", isBot)
                .Num("level", facts.level);
            if (!bookJson.empty())
                memberLine.Raw("spellbook", bookJson);
            members += (members.empty() ? "" : ",") +
                       memberLine
                           .Num("item_level_avg", facts.gear.avgItemLevel)
                           .Num("items", facts.gear.items)
                           .Num("max_req_level", facts.maxReqLevel)
                           .Num("off_band", int32_t(facts.offBand))
                           .Raw("items_by_quality", DungeonLeadKernel::JsonLine()
                                                        .Num("common", facts.gear.common)
                                                        .Num("uncommon", facts.gear.uncommon)
                                                        .Num("rare", facts.gear.rare)
                                                        .Num("epic", facts.gear.epic)
                                                        .Num("higher", facts.gear.higher)
                                                        .Done())
                           .Bool("fits", reasons.empty())
                           .Str("why", words)
                           .Done();
        }
        json = DungeonLeadKernel::JsonLine()
                   .Num("tier", tier)
                   .Num("band_ilvl_lo", band ? band->ilvlLo : 0)
                   .Num("band_ilvl_hi", band ? band->ilvlHi : 0)
                   .Num("band_max_blue", band ? band->maxBlue : 0)
                   .Num("band_min_items", band ? band->minItems : 0)
                   .Bool("fits", all)
                   .Raw("members", "[" + members + "]")
                   .Done();
        return all;
    }
}

namespace
{
    // The plan check (CapabilityPlan): the needs of the dungeon's route, stated as categories (data/route_needs.tsv), against
    // the tools of the party. A need is resolved to a concrete spell only from the capability table and the spellbook of a
    // member (the highest rank of a spell the table lists for its class, talent tree and level that it has). The plan is
    // spellbook-only: it does not look at the member's gear, reagents or stance, so a pick whose row has a need of that kind
    // (a ranged weapon, ammunition, a reagent, a shield) carries `needs_unchecked`. A need no member
    // has a spell for is `no_tool`: the plan goes on with its fallback (kill order, line of sight, tank positioning), which
    // is what the module does without the tool anyway. One `capability_plan` event says what was resolved and by whom; one
    // `no_tool` event per category and type says what was not, with the fallback and the route steps.
    void RecordCapabilityPlan(PlayerbotAI* botAI, Group* group, Player* leader, uint32 lfgId)
    {
        std::vector<DungeonLeadKernel::CapNeed> const needs =
            DungeonLeadKernel::CapNeedsOf(sDungeonLeadConfig.dungeonLeadCapabilityNeeds, lfgId);
        if (needs.empty())
            return;
        std::vector<DungeonLeadKernel::CapMember> members;
        std::vector<std::string> names;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || !member->IsInWorld() || member->GetMapId() != leader->GetMapId())
                continue;
            DungeonLeadKernel::CapMember m;
            m.classId = member->getClass();
            uint32 const tab = AiFactory::GetPlayerSpecTab(member);
            m.tab = tab <= 2 ? int(tab) : (member->getClass() == CLASS_DRUID ? 1 : 0);
            m.level = member->GetLevel();
            m.role = PlayerbotAI::IsTank(member, true)   ? DungeonLeadKernel::CapRole::Tank
                     : PlayerbotAI::IsHeal(member, true) ? DungeonLeadKernel::CapRole::Healer
                                                         : DungeonLeadKernel::CapRole::Dps;
            m.has = [member](uint32 spell) { return member->HasSpell(spell); };
            members.push_back(std::move(m));
            names.push_back(member->GetName());
        }
        std::vector<DungeonLeadKernel::CapResolution> const resolved =
            DungeonLeadKernel::CapResolve(sDungeonLeadConfig.dungeonLeadCapabilityTable, needs, members);
        uint32 ok = 0;
        std::set<std::string> listed;
        std::string picks;
        for (DungeonLeadKernel::CapResolution const& r : resolved)
        {
            if (!r.Resolved())
                continue;
            ++ok;
            if (!listed.insert(r.need.category + "/" + r.need.subtype).second)
                continue;
            picks += (picks.empty() ? "" : ",") + DungeonLeadKernel::JsonLine()
                                                        .Str("category", r.need.category)
                                                        .Str("subtype", r.need.subtype)
                                                        .Str("member", names[size_t(r.member)])
                                                        .Num("spell", r.row->spell)
                                                        .Str("name", r.row->name)
                                                        .Bool("needs_unchecked", DungeonLeadKernel::CapNeedsUnchecked(*r.row))
                                                        .Done();
        }
        std::vector<DungeonLeadKernel::CapNoTool> const missing = DungeonLeadKernel::CapNoTools(resolved);
        uint32 mustMissing = 0;
        for (DungeonLeadKernel::CapNoTool const& m : missing)
            mustMissing += m.must ? 1 : 0;
        DungeonLead::RecordEvent(botAI, "capability_plan",
                                 "lfg=" + std::to_string(lfgId) + " needs=" + std::to_string(needs.size()) +
                                     " resolved=" + std::to_string(ok) + " no_tool=" + std::to_string(missing.size()),
                                 DungeonLeadKernel::JsonLine()
                                     .Num("lfg_id", lfgId)
                                     .Num("needs", uint32(needs.size()))
                                     .Num("resolved", ok)
                                     .Num("no_tool", uint32(missing.size()))
                                     .Num("no_tool_must", mustMissing)
                                     .Raw("picks", "[" + picks + "]")
                                     .Done());
        for (DungeonLeadKernel::CapNoTool const& m : missing)
        {
            std::string steps;
            for (uint32 step : m.steps)
                steps += (steps.empty() ? "" : ",") + std::to_string(step);
            DungeonLead::RecordEvent(botAI, "no_tool", m.category + "/" + m.subtype + " fallback=" + m.fallback,
                                     DungeonLeadKernel::JsonLine()
                                         .Num("lfg_id", lfgId)
                                         .Str("category", m.category)
                                         .Str("subtype", m.subtype)
                                         .Str("severity", m.must ? "must" : "want")
                                         .Str("fallback", m.fallback)
                                         .Raw("steps", "[" + steps + "]")
                                         .Done());
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} lfg {}: no tool for {}/{} ({}), fallback {}, steps {}",
                     leader->GetName(), lfgId, m.category, m.subtype, m.must ? "must" : "want", m.fallback, steps);
        }
    }
}

// Shared tail of both "startdungeon" and the AutoBot Canary controller - see the declaration
// comment in DungeonLeadActions.h for the split of responsibilities. `bot` must already be a
// member of `group`; the caller has already decided this bot should lead.
namespace
{
    bool g_lastStartSetupMismatch = false;
}

bool DungeonLead::LastStartWasSetupMismatch()
{
    return g_lastStartSetupMismatch;
}

bool DungeonLead::StartSession(PlayerbotAI* botAI, Group* group, DungeonLeadSessionOrigin origin, Player* master,
                                bool testMode, uint32 requestedLfgId, int expectedDifficulty)
{
    Player* bot = botAI->GetBot();
    g_lastStartSetupMismatch = false;
    if (!OnWorldThread())
        LOG_ERROR("playerbots.dungeonlead",
                  "[DungeonLead] {} StartSession called outside the world thread - a request heard in a bot's "
                  "own AI tick has to go through RequestStart()", bot->GetName());

    // Reject a start on a bot that is already leading a session instead of re-initializing over
    // it - re-snapshotting a bot whose "current" strategies are already dungeon-lead's own would
    // capture the WRONG baseline for Stop() to restore to. Caller must Stop() (or the run must
    // terminate) before starting again.
    if (DungeonLead::HasSession(botAI) || DungeonLead::IsOn(botAI))
    {
        LOG_ERROR("playerbots.dungeonlead",
                   "[DungeonLead] {} StartSession refused - already has a session (call Stop() first)",
                   bot->GetName());
        return false;
    }

    // The check above only looks at THIS bot's own state; a second member of the SAME group could
    // otherwise independently become a second active leader for it (this function runs
    // single-threaded on the world thread - see GuardActiveSessions()' fork-join note; a chat
    // request is handed over by RequestStart() - so this is about two start requests, not a data
    // race). Scan the group directly: if any OTHER member is
    // already leading, refuse - a group has at most one active leader, whichever member asked
    // first.
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == bot)
            continue;
        PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
        if (memberAI && (DungeonLead::HasSession(memberAI) || DungeonLead::IsOn(memberAI)))
        {
            LOG_ERROR("playerbots.dungeonlead",
                       "[DungeonLead] {} StartSession refused - {} is already leading this group "
                       "(call Stop() on them first)", bot->GetName(), member->GetName());
            return false;
        }
    }

    // snapshot every follower's current formation/strategies BEFORE touching anything (and before
    // any leadership change below), so Stop() can put them back to what they *actually* had going
    // in, not to whatever an external reset leaves them at - see Stop() above.
    std::vector<DungeonLeadMemberSnapshot> snapshots;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == bot || DungeonLead::IsSimulatedPlayer(member))
            continue;
        PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
        if (!memberAI || !memberAI->GetAiObjectContext())
            continue;
        snapshots.push_back(SnapshotMember(member, memberAI));
    }

    // Snapshot the leader's own pre-"startdungeon" state too, same as every follower above and for
    // the same reason (see DungeonLeadState::leaderSnapshot) - taken here, before
    // ApplyLeaderFollowerStrategies below makes its first change to the leader's own engine.
    DungeonLeadMemberSnapshot const leaderSnap = SnapshotMember(bot, botAI);

    sDungeonRouteMgr.ResetState(bot->GetGUID());
    uint32 fitTier = 0;
    // A session outside a campaign that is no test run (a real player's party, whatever tier the setting names) is only
    // judged, never refused: the party of a player is what the finder made of it
    bool fitAdvisory = false;
    {
        DungeonLeadState& st = sDungeonRouteMgr.Begin(bot->GetGUID());
        st.debugMode = sDungeonLeadConfig.dungeonLeadDebugDefault;
        st.memberSnapshots = std::move(snapshots);
        st.leaderSnapshot = leaderSnap;
        st.hasLeaderSnapshot = true;
        st.runId = NextRunId();
        st.origin = origin;
        st.sessionStartTs = getMSTime();
        st.tankName = bot->GetName();
        uint32 runLevel = 0, runTier = 0;
        DungeonLead::ValidationLineage(st.tankName, st.campaignId, st.scenarioId, st.partyId, runLevel, runTier);
        st.tierLevel = runTier;
        // the level the party fit check holds the members to: the run's tier, else the level its party was made at,
        // else the tier named for runs outside a campaign
        fitTier = runTier ? runTier : runLevel ? runLevel : sDungeonLeadConfig.dungeonLeadValidationFitTier;
        fitAdvisory = st.campaignId.empty() && !testMode;
        st.requestedLfgId = requestedLfgId;
        st.expectedDifficulty = expectedDifficulty;
        if (testMode)
        {
            st.testMode = true;
            st.testStartTs = getMSTime();
        }
    }

    // A party that was sent in for one difficulty must be on it: the instance's own difficulty is
    // read here, whatever was set on the group, since the core falls back to a lower difficulty when
    // a map has no data for the requested one. Nothing was applied to the party yet, so ending the
    // run here leaves it as it was; the run's record says why. Never run the wrong mode.
    // only a session that asked for a difficulty reads the map; an unreadable map cannot be verified
    // and does not start either
    Map const* diffMap = expectedDifficulty != DungeonLeadKernel::kNoExpectedDifficulty ? bot->FindMap() : nullptr;
    uint32 const actual = diffMap ? uint32(diffMap->GetDifficulty()) : 0xFFu;
    if (expectedDifficulty != DungeonLeadKernel::kNoExpectedDifficulty &&
        (!diffMap || DungeonLeadKernel::VerifyDungeonDifficulty(expectedDifficulty, actual) ==
                         DungeonLeadKernel::DifficultyVerdict::Mismatch))
    {
        DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
        LOG_ERROR("playerbots.dungeonlead",
                  "[DungeonLead] {} lfg {} was asked for {} but map {} instance {} runs on {} - not starting (run={})",
                  bot->GetName(), requestedLfgId, DungeonLeadKernel::DungeonDifficultyName(uint32(expectedDifficulty)),
                  bot->GetMapId(), bot->GetInstanceId(), DungeonLeadKernel::DungeonDifficultyName(actual), st.runId);
        st.lfgId = requestedLfgId;  // the run's record names the dungeon it was asked to run
        st.outcome = DungeonRunOutcome::Failed;
        st.failureDomain = DungeonFailureDomain::Infrastructure;
        st.failureReason = DungeonFailureReason::DifficultyMismatch;
        DungeonLead::RecordEvent(botAI, "difficulty_mismatch",
                                 "lfg=" + std::to_string(requestedLfgId) + " expected=" +
                                     DungeonLeadKernel::DungeonDifficultyName(uint32(expectedDifficulty)) +
                                     " actual=" + DungeonLeadKernel::DungeonDifficultyName(actual),
                                 DungeonLeadKernel::JsonLine()
                                     .Num("lfg_id", requestedLfgId)
                                     .Num("expected_difficulty", uint32_t(expectedDifficulty))
                                     .Num("difficulty", actual)
                                     .Num("map", bot->GetMapId())
                                     .Num("instance", bot->GetInstanceId())
                                     .Done());
        DungeonLead::RecordRunSummary(botAI, "difficulty_mismatch");
        sDungeonRouteMgr.ResetState(bot->GetGUID());
        return false;
    }

    // A validation run's party fits the tier it was sent in for, or the run is not a run of that tier: a member at
    // another level, or in gear outside the band, ends it here as setup_mismatch, which the evaluation leaves out of
    // its counts. With ValidationSpellbookCheck a bot whose spellbook differs from the capability table for its class,
    // talent tree and level is a mismatch as well (reason `spellbook`; mode 2 only records the difference), whatever
    // the tier. The same facts go into the run's context.
    // A tier the band file has no band for cannot be judged: the fit check is off for it (said once, and when a campaign
    // starts), so that no run is ended for the file's lack.
    bool fitCheck = sDungeonLeadConfig.dungeonLeadValidationFitCheck && fitTier;
    if (fitCheck && !sDungeonLeadConfig.dungeonLeadGearBands.Tier(fitTier))
    {
        fitCheck = false;
        static std::set<uint32> told;
        if (told.insert(fitTier).second)
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] the gear band file has no band for level {} - the party fit "
                      "check is off for runs at that level", fitTier);
    }
    uint32 const bookMode = sDungeonLeadConfig.dungeonLeadValidationSpellbookCheck &&
                                    (testMode || !sDungeonRouteMgr.State(bot->GetGUID()).campaignId.empty())
                                ? sDungeonLeadConfig.dungeonLeadValidationSpellbookCheck
                                : 0;
    if (fitCheck || bookMode)
    {
        DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
        std::string why;
        bool const fits = PartyFits(group, bot, fitTier, fitCheck, bookMode, st.fitJson, why);
        // what was checked: the tier's fit, or the spellbooks alone (no tier, or none the band file can judge)
        std::string const checked = fitCheck ? "tier " + std::to_string(fitTier) : std::string("the spellbook check");
        if (!fits && fitAdvisory && !bookMode)
        {
            // said, and kept in the run's context (st.fitJson), but the run starts
            LOG_WARN("playerbots.dungeonlead", "[DungeonLead] {}: the party does not fit {} ({}) - starting all the same, "
                     "a party outside a campaign is not refused (run={})", bot->GetName(), checked, why, st.runId);
        }
        else if (!fits)
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {}{}: the party does not fit {} ({}) - not starting "
                      "(run={})", bot->GetName(), requestedLfgId ? " lfg " + std::to_string(requestedLfgId) : std::string(),
                      checked, why, st.runId);
            st.lfgId = requestedLfgId;
            st.outcome = DungeonRunOutcome::Failed;
            st.failureDomain = DungeonFailureDomain::Infrastructure;
            st.failureReason = DungeonFailureReason::SetupMismatch;
            DungeonLead::RecordEvent(botAI, "setup_mismatch", "tier=" + std::to_string(fitTier) + " " + why,
                                     DungeonLeadKernel::JsonLine()
                                         .Num("lfg_id", requestedLfgId)
                                         .Num("tier", fitTier)
                                         .Str("why", why)
                                         .Raw("fit", st.fitJson)
                                         .Done());
            DungeonLead::RecordRunSummary(botAI, "setup_mismatch");
            sDungeonRouteMgr.ResetState(bot->GetGUID());
            g_lastStartSetupMismatch = true;
            return false;
        }
        if (fits)
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} the party fits {}", bot->GetName(), checked);
    }

    // The route's needs against the party's tools (CapabilityPlan): what has no tool is logged, the fallback is the plan
    if (sDungeonLeadConfig.dungeonLeadCapabilityPlan && requestedLfgId)
        RecordCapabilityPlan(botAI, group, bot, requestedLfgId);

    // whoever started it, the queue start leaves this group in this instance alone from now on
    DungeonLead::NoteSessionStart(group, bot->GetInstanceId());

    if (group->GetLeaderGUID() == bot->GetGUID())
    {
        ActivateSession(botAI, group, master, DungeonLeadKernel::TransitionReason::SessionStart);
        return true;
    }

    // Not leader yet: a queued GroupSetLeaderOperation is not leadership - it
    // runs later on the world thread and can be dropped or overtaken. The session waits in
    // Starting, with no strategies applied, until GuardActiveSessions() observes the tank as
    // leader; the request is retried a bounded number of times and the start abandoned if it
    // never lands.
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    DungeonLeadBrain::TransitionTo(botAI, st, DungeonLeadKernel::LeadState::Starting,
                                   DungeonLeadKernel::TransitionReason::SessionStart);
    BeginLeadershipTransfer(bot, st, bot->GetGUID(), group->GetLeaderGUID());
    RequestLeadership(bot, st);
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} STARTING by {} origin={} - waiting to become group leader",
             bot->GetName(), master ? master->GetName() : "canary", ToString(origin));
    DungeonLead::RecordEvent(botAI, "starting", "origin=" + std::string(ToString(origin)));
    if (master)
        botAI->TellMaster("Dungeon lead: taking the lead...");
    return true;
}

// Starting -> Active, once the tank is confirmed as group leader (or already was).
void DungeonLead::ActivateSession(PlayerbotAI* botAI, Group* group, Player* master,
                                  DungeonLeadKernel::TransitionReason reason)
{
    Player* bot = botAI->GetBot();
    DungeonLeadSessionOrigin origin;
    {
        DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
        DungeonLeadBrain::TransitionTo(botAI, st, DungeonLeadKernel::LeadState::WaitingReady, reason);
        DungeonLeadBrain::ArmBuffUp(botAI, st);  // the party buffs before the first step (not a session of bots alone)
        st.leadershipTarget = ObjectGuid::Empty;
        st.leadershipFrom = ObjectGuid::Empty;
        st.leadershipGroup = ObjectGuid::Empty;
        st.leadershipGeneration = 0;  // a request still queued for this acquire is now stale
        st.leadershipRequestTs = 0;
        st.leadershipAttempts = 0;
        origin = st.origin;
    }

    ApplyLeaderFollowerStrategies(botAI, group);
    botAI->Reset();
    ResetPositions(botAI);
    ApplyLeaderFollowerStrategies(botAI, group);  // Reset() above wipes the leader's own strategies again

    // mark self with the star icon: a visible "I'm leading, follow me" signal for the party
    group->SetTargetIcon(RtiTargetValue::starIndex, bot->GetGUID(), bot->GetGUID());

    if (master)
        botAI->TellMaster("Dungeon lead: ON - taking the lead, the others will follow me");
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} START by {} origin={} in map={} instance={} (tank={})",
             bot->GetName(), master ? master->GetName() : "canary", ToString(origin), bot->GetMapId(),
             bot->GetInstanceId(), PlayerbotAI::IsTank(bot));
    // tier and fit are in the event only for a run held to a tier (party fit settings on); otherwise it has the
    // fields it always had
    DungeonLeadState const& startState = sDungeonRouteMgr.State(bot->GetGUID());
    DungeonLeadKernel::JsonLine startLine;
    startLine.Raw("context", DungeonLead::ContextJson())
        .Num("difficulty", uint32_t(bot->GetMap() ? bot->GetMap()->GetDifficulty() : 0))
        .Str("party_id", startState.partyId);
    DungeonLeadKernel::AddStartFit(startLine, startState.tierLevel, startState.fitJson);
    startLine.Bool("run_back", true);  // dead and straggling bots come back on foot
    DungeonLead::RecordEvent(botAI, "start",
                              "tank=" + std::string(PlayerbotAI::IsTank(bot) ? "yes" : "no") +
                              " origin=" + ToString(origin),
                              startLine.Done());

    // A group leadership change (needed above whenever the tank wasn't already leader) makes every
    // bot in the group receive SMSG_GROUP_LIST, which the base module's WorldPacketHandlerStrategy
    // maps straight to ResetAiAction ("reset botAI" - wipes ALL strategies back to class/spec
    // defaults; see WorldPacketHandlerStrategy.cpp's "group list" trigger).
    // GroupSetLeaderOperation runs asynchronously on the world thread, and every other bot
    // processes that packet on ITS OWN AI tick, so no fixed delay is guaranteed long enough. See
    // DungeonLead::GuardActiveSessions() (called every ~2s from the world update, independent of
    // any bot's own Strategy/Engine state - the wipe removes the "dungeon lead" strategy object
    // itself, so nothing owned by that strategy could detect its own absence) for the actual fix:
    // continuously reassert the desired strategy state for every active session for as long as
    // it's active, so this self-heals whenever the external reset lands, however long that takes.
}

namespace
{
    std::atomic<uint32> sLeadershipGeneration{0};

    // mod-playerbots' GroupSetLeaderOperation with the session checks redone when the world thread
    // runs it (DecideQueuedLeaderChange). The stock one only checks that both players exist and
    // the target is in the bot's current group, so a request could outlive a cancelled start, a
    // restarted session, a group change or a player taking the lead meanwhile.
    class DungeonLeadSetLeaderOperation : public PlayerbotOperation
    {
    public:
        DungeonLeadSetLeaderOperation(ObjectGuid owner, ObjectGuid newLeader, ObjectGuid group, ObjectGuid fromLeader,
                                      uint32 generation)
            : m_owner(owner), m_newLeader(newLeader), m_group(group), m_fromLeader(fromLeader), m_generation(generation)
        {
        }

        bool Execute() override
        {
            Player* bot = ObjectAccessor::FindPlayer(m_owner);
            Player* newLeader = ObjectAccessor::FindPlayer(m_newLeader);
            if (!bot || !newLeader)
                return false;
            Group* group = bot->GetGroup();
            DungeonLeadKernel::QueuedLeaderFacts f;
            f.requestCurrent = sDungeonRouteMgr.LeadershipRequestCurrent(m_owner, m_generation);
            f.sameGroup = group && group->GetGUID() == m_group;
            f.targetMember = f.sameGroup && group->IsMember(m_newLeader);
            f.targetIsLeader = f.sameGroup && group->GetLeaderGUID() == m_newLeader;
            f.leaderAsExpected = f.sameGroup && group->GetLeaderGUID() == m_fromLeader;
            DungeonLeadKernel::QueuedLeaderChange const decision = DungeonLeadKernel::DecideQueuedLeaderChange(f);
            if (decision == DungeonLeadKernel::QueuedLeaderChange::Apply)
            {
                group->ChangeLeader(m_newLeader);
                group->SendUpdate();
                return true;
            }
            if (decision == DungeonLeadKernel::QueuedLeaderChange::AlreadyDone)
                return true;
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} queued leader change to {} rejected: {} (generation {})",
                     bot->GetName(), newLeader->GetName(), DungeonLeadKernel::ToString(decision), m_generation);
            // only into a session that still exists - a rejected request of a finished one has no run
            if (decision != DungeonLeadKernel::QueuedLeaderChange::RejectSuperseded)
                if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
                    DungeonLead::RecordEvent(botAI, "leadership_request_rejected",
                                             std::string(DungeonLeadKernel::ToString(decision)) +
                                                 " generation=" + std::to_string(m_generation));
            return false;
        }

        ObjectGuid GetBotGuid() const override { return m_owner; }
        uint32 GetPriority() const override { return 50; }  // same as GroupSetLeaderOperation
        std::string GetName() const override { return "DungeonLeadSetLeader"; }
        bool IsValid() const override
        {
            return ObjectAccessor::FindPlayer(m_owner) && ObjectAccessor::FindPlayer(m_newLeader);
        }

    private:
        ObjectGuid m_owner;
        ObjectGuid m_newLeader;
        ObjectGuid m_group;
        ObjectGuid m_fromLeader;
        uint32 m_generation;
    };
}

// A new leadership transfer (acquire or handback): its own generation, the group it is for.
void DungeonLead::BeginLeadershipTransfer(Player* bot, DungeonLeadState& st, ObjectGuid target, ObjectGuid from)
{
    st.leadershipTarget = target;
    st.leadershipFrom = from;
    st.leadershipGroup = bot->GetGroup() ? bot->GetGroup()->GetGUID() : ObjectGuid::Empty;
    st.leadershipGeneration = ++sLeadershipGeneration;
    if (!st.leadershipGeneration)  // wrapped: 0 means "none"
        st.leadershipGeneration = ++sLeadershipGeneration;
    st.leadershipAttempts = 0;
}

// One leadership request. Counted as an attempt whether or not the enqueue itself succeeds - a
// full queue is just a request that will not be observed, and is retried on the same schedule.
void DungeonLead::RequestLeadership(Player* bot, DungeonLeadState& st)
{
    ++st.leadershipAttempts;
    st.leadershipRequestTs = getMSTime();
    auto op = std::make_unique<DungeonLeadSetLeaderOperation>(bot->GetGUID(), st.leadershipTarget, st.leadershipGroup,
                                                             st.leadershipFrom, st.leadershipGeneration);
    bool const queued = PlayerbotWorldThreadProcessor::instance().QueueOperation(std::move(op));
    if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
        DungeonLead::RecordEvent(botAI, "leadership_request",
                                 std::string(st.state == DungeonLeadKernel::LeadState::Stopping ? "handback" : "acquire") +
                                     " attempt=" + std::to_string(st.leadershipAttempts) +
                                     " queued=" + (queued ? "1" : "0"));
    if (!queued)
        LOG_ERROR("playerbots.dungeonlead",
                  "[DungeonLead] {} could not queue leader change (attempt {}, world thread queue full)",
                  bot->GetName(), st.leadershipAttempts);
}

// Drives a Starting or Stopping session to its end: observe the group leader, then confirm,
// wait, retry or give up. The decision itself is DungeonLeadKernel::DecideLeadership (tests/).
void DungeonLead::ReconcileLeadership(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    bool const starting = st.state == DungeonLeadKernel::LeadState::Starting;
    Group* group = bot->GetGroup();

    DungeonLeadKernel::LeadershipObservation obs;
    if (group)
    {
        ObjectGuid const leader = group->GetLeaderGUID();
        obs.targetIsLeader = leader == st.leadershipTarget;
        obs.targetEligible =
            ObjectAccessor::FindPlayer(st.leadershipTarget) && group->IsMember(st.leadershipTarget);
        obs.thirdPartyIsLeader = leader != st.leadershipTarget && leader != st.leadershipFrom;
    }
    else
        obs.targetEligible = false;  // no group left - nothing to lead or hand back
    obs.msSinceRequest = GetMSTimeDiffToNow(st.leadershipRequestTs);
    obs.attempts = st.leadershipAttempts;

    DungeonLeadKernel::LeadershipPolicy policy;
    policy.timeoutMs = (starting ? sDungeonLeadConfig.dungeonLeadLeadershipAcquireTimeoutSeconds
                                 : sDungeonLeadConfig.dungeonLeadLeadershipReturnTimeoutSeconds) * IN_MILLISECONDS;
    policy.maxAttempts = uint8(sDungeonLeadConfig.dungeonLeadLeadershipMaxAttempts);

    char const* const what = starting ? "leadership" : "leader handback";
    switch (DungeonLeadKernel::DecideLeadership(obs, policy))
    {
        case DungeonLeadKernel::LeadershipStep::Wait:
            return;
        case DungeonLeadKernel::LeadershipStep::Retry:
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} {} not observed after {} ms - retrying ({}/{})",
                     bot->GetName(), what, obs.msSinceRequest, st.leadershipAttempts + 1, policy.maxAttempts);
            RequestLeadership(bot, st);
            return;
        case DungeonLeadKernel::LeadershipStep::Confirmed:
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} {} confirmed after {} attempt(s) (run={})",
                     bot->GetName(), what, st.leadershipAttempts, st.runId);
            DungeonLead::RecordEvent(botAI, "leadership_confirmed",
                                     std::string(starting ? "acquire" : "handback") +
                                         " attempts=" + std::to_string(st.leadershipAttempts));
            if (starting)
                ActivateSession(botAI, group,
                                st.origin != DungeonLeadSessionOrigin::AutoCanary ? botAI->GetMaster() : nullptr,
                                DungeonLeadKernel::TransitionReason::LeadershipConfirmed);
            else
                sDungeonRouteMgr.ResetState(bot->GetGUID());
            return;
        case DungeonLeadKernel::LeadershipStep::GiveUp:
        case DungeonLeadKernel::LeadershipStep::Abandon:
            break;
    }

    std::string const reason = !obs.targetEligible ? "target no longer in the group"
                             : obs.thirdPartyIsLeader ? "someone else became leader"
                             : "not observed after " + std::to_string(st.leadershipAttempts) + " attempt(s)";
    if (starting)
    {
        // Fail safe: no strategies were applied yet, so dropping the session leaves the party as it was.
        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} could not become group leader ({}) - not starting (run={})",
                  bot->GetName(), reason, st.runId);
        st.outcome = DungeonRunOutcome::Failed;
        st.failureDomain = DungeonFailureDomain::PartyCoordination;
        DungeonLead::RecordEvent(botAI, "leadership_failed", "acquire " + reason);
        DungeonLead::RecordRunSummary(botAI, "leadership_not_acquired");
        if (st.origin != DungeonLeadSessionOrigin::AutoCanary)
            botAI->TellMaster("Dungeon lead: could not take the party lead - not starting");
    }
    else
    {
        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} leader handback failed ({}) (run={})",
                  bot->GetName(), reason, st.runId);
        DungeonLead::RecordEvent(botAI, "leadership_failed", "handback " + reason);
    }
    sDungeonRouteMgr.ResetState(bot->GetGUID());
}

// ---------------------------------------------------------------------------------------------
// dungeon lead next: walk to the next route step
// ---------------------------------------------------------------------------------------------
// The route walk's "useful?" is the brain's per-tick drive: it runs the state machine
// (DungeonLeadBrain::Update), then reports why the leader is not walking. The engine asks once per
// tick - the action queue holds one entry per action name and a pass takes each entry once, and
// this action has no prerequisite, alternative or continuer that could put it back - but a second
// question in the same world tick (a caller that runs the action by name, a queue refilled by another
// strategy) must not run the transitions and the one-shot tells again, so it is answered with the
// first answer.
// The verdict is kept in the session's state, which ends with the session.
bool DungeonLeadNextAction::isUseful()
{
    // a bot without a session is nobody's leader: nothing here may create one
    if (!bot || !botAI || !DungeonLead::HasSession(botAI))
        return false;
    int64_t const tick = GameTime::GetGameTimeMS().count();
    {
        DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
        if (DungeonLeadKernel::MemoHolds(st.nextActionMemo, tick))
            return st.nextActionMemo.verdict;
    }
    bool const verdict = EvaluateUseful();
    // the evaluation may have ended the session: its state is gone with it
    if (DungeonLead::HasSession(botAI))
        DungeonLeadKernel::MemoRemember(sDungeonRouteMgr.State(bot->GetGUID()).nextActionMemo, tick, verdict);
    return verdict;
}

bool DungeonLeadNextAction::EvaluateUseful()
{
    if (!bot || !botAI || !bot->IsAlive() || DungeonPartyState::LeaderFightsEnemy(bot))
        return false;
    if (!DungeonLead::InFiveMan(bot))
        return false;

    // The brain decides whether to walk (Travelling); this only reports why not.
    DungeonPartySnapshot const party = DungeonPartyState::Evaluate(botAI);
    if (!DungeonLeadBrain::Update(botAI, party))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    // A combat flag without an enemy only lets a walk the brain wants run; in any other state the
    // fight's own movement must not be cancelled below.
    if (bot->IsInCombat() && st.state != DungeonLeadKernel::LeadState::Travelling)
        return false;
    if (st.paused)
    {
        // "startdungeon pause": stand still until "startdungeon continue" (out of combat here)
        if (bot->isMoving() && !DungeonLead::MidJump(st, bot, getMSTime()))  // never cut a jump short in the air
            bot->StopMoving();
        return false;
    }
    if (st.state == DungeonLeadKernel::LeadState::Travelling && DungeonPullController::StopForPull(botAI, st))
    {
        if (bot->isMoving() && !DungeonLead::MidJump(st, bot, getMSTime()))  // never cut a jump short in the air
            bot->StopMoving();
        return false;  // in pull range: the pull controller takes it from here
    }

    // "waiting for you": a one-shot chat ping on the transition into master-too-far, not spammed
    // every tick, and cleared as soon as the player is back in range.
    DungeonLeadKernel::ReadinessPolicy const policy = DungeonPartyState::Policy();
    bool masterTooFar = DungeonLeadKernel::MasterTooFar(party.facts, policy);
    if (masterTooFar && !st.farFromMasterTold)
    {
        st.farFromMasterTold = true;
        // not again within kFarTellMinMs: a player who swims along the edge of the range goes in and out of it
        uint32 const tellNow = getMSTime() ? getMSTime() : 1;
        if (DungeonLeadKernel::ThrottleOpen(st.farFromMasterTellTs != 0,
                                            st.farFromMasterTellTs ? getMSTimeDiff(st.farFromMasterTellTs, tellNow) : 0,
                                            DungeonLeadKernel::kFarTellMinMs))
        {
            st.farFromMasterTellTs = tellNow;
            botAI->TellMaster("We're waiting for you!");
        }
    }
    else if (!masterTooFar)
        st.farFromMasterTold = false;

    // Same one-shot idea for a specific bot falling behind: name WHO the group is waiting on (e.g.
    // one bot stuck on terrain), not only "group too spread".
    Player* spreadMember =
        masterTooFar ? nullptr : party.Member(DungeonLeadKernel::FindSpreadMember(party.facts, policy));
    std::string const spreadName = spreadMember ? spreadMember->GetName() : std::string();
    if (spreadMember && st.spreadOffenderTold != spreadName)
    {
        st.spreadOffenderTold = spreadName;
        botAI->TellMaster("We're waiting for " + spreadName + " to catch up!");
    }
    else if (!spreadMember)
        st.spreadOffenderTold.clear();

    DungeonLeadKernel::Readiness const ready =
        DungeonLeadKernel::EvaluateReadiness(party.facts, policy, DungeonLeadKernel::ReadyPurpose::Walk);
    char const* wait = ready.status == DungeonLeadKernel::ReadyStatus::Ready ? nullptr : DungeonLeadKernel::ToString(ready.status);
    std::string waitDetail;
    if (Player* offender = party.Member(ready.offender))
    {
        waitDetail = offender->GetName();
        // a fight that doesn't end: who is it with, and how far away
        if (ready.status == DungeonLeadKernel::ReadyStatus::PartyInCombat)
        {
            Unit* nearest = nullptr;
            for (Unit* a : offender->getAttackers())
                if (!nearest || offender->GetDistance(a) < offender->GetDistance(nearest))
                    nearest = a;
            waitDetail += " attackers=" + std::to_string(offender->getAttackers().size());
            if (nearest)
                waitDetail += " nearest=" + nearest->GetName() + " dist=" + std::to_string(int(offender->GetDistance(nearest))) +
                              " evading=" + std::to_string(nearest->ToCreature() && nearest->ToCreature()->IsInEvadeMode());
            if (Unit* victim = offender->GetVictim())
                waitDetail += " victim=" + victim->GetName();
        }
    }

    // The party holds for a player in the water out of reach: a leader that stands in the water is led out of it, onto dry ground,
    // and waits there (the readiness says the player is too far); it is not stopped on the way
    bool const leavingWater = party.facts.waterHold && DungeonLead::WaterHoldLeaveWater(botAI, st);

    if (st.state != DungeonLeadKernel::LeadState::Travelling)
    {
        // throttled: one line per 10 s per bot
        uint32 now = getMSTime();
        if (wait && (!st.lastWaitLogTs || now - st.lastWaitLogTs > 10000))
        {
            st.lastWaitLogTs = now;

            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} waiting: {}{}{}", bot->GetName(), wait,
                     waitDetail.empty() ? "" : " - ", waitDetail);
            DungeonLead::RecordEvent(botAI, "waiting", waitDetail.empty() ? wait : std::string(wait) + " - " + waitDetail);

            // "startdungeon debug": enough detail on every wait to reconstruct a run from a plain
            // file alone - positions, distances to the whole group, current step - without needing
            // a verbal bug report. Meant to be turned on for one troubleshooting run and attached
            // to a bug report (see README "Debugging" section), not left on permanently. Written
            // via plain file I/O (not the AC logger config) so it works the same on every server
            // regardless of worldserver.conf logger setup.
            if (st.debugMode)
            {
                std::ostringstream dbg;
                dbg << "run=" << st.runId << " " << bot->GetName() << " pos=(" << bot->GetPositionX() << ","
                    << bot->GetPositionY() << "," << bot->GetPositionZ() << ") step=" << st.stepIndex
                    << " moving=" << bot->isMoving() << " inCombat=" << bot->IsInCombat();
                if (Player* master = botAI->GetMaster())
                    if (master != bot)
                        dbg << " masterDist=" << bot->GetDistance(master);
                if (Group* group = bot->GetGroup())
                {
                    dbg << " members:";
                    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    {
                        Player* member = ref->GetSource();
                        if (!member || member == bot)
                            continue;
                        dbg << " " << member->GetName() << "@"
                            << (member->GetMap() == bot->GetMap() ? bot->GetDistance(member) : -1.0f);
                    }
                }
                DungeonLead::RecordDebug(botAI, dbg.str());
            }
        }
        // don't just refuse a new move - a move already committed on a previous tick keeps
        // playing out on its own spline otherwise, so the tank visibly "runs off" from a party
        // member who just sat down to drink or pulled something
        if (bot->isMoving() && !leavingWater && !DungeonLead::MidJump(st, bot, getMSTime()))  // never cut a jump short in the air
            bot->StopMoving();
        return false;
    }
    return true;
}

DungeonRoute const* DungeonLeadNextAction::ResolveRoute(DungeonLeadState& st)
{
    uint32 mapId = bot->GetMapId();
    uint32 instanceId = bot->GetInstanceId();

    if (st.mapId == mapId && st.instanceId == instanceId && st.lfgId)
        return sDungeonRouteMgr.GetByLfgId(st.lfgId);
    if (st.mapId == mapId && st.instanceId == instanceId && st.noRouteTold)
        return nullptr;

    // route fields only - NOT a full Reset(): debugMode/paused/owned marks must survive the first
    // route-resolution tick after every "startdungeon" (this branch always runs once right after a
    // fresh state, since lfgId starts at 0) - see DungeonLeadState's own comment.
    st.ResetRouteProgress();
    st.mapId = mapId;
    st.instanceId = instanceId;

    DungeonRoute const* route = nullptr;
    // A directly formed test party is no dungeon finder group: the route is the one of the entry it
    // was formed for (a heroic entry has its own rows), checked against the map it stands on.
    if (st.requestedLfgId)
    {
        route = sDungeonRouteMgr.GetByLfgId(st.requestedLfgId);
        if (route && route->mapId != mapId)
            route = nullptr;
    }
    if (Group* group = route ? nullptr : bot->GetGroup())
    {
        uint32 lfgId = sLFGMgr->GetDungeon(group->GetGUID(), true);
        if (lfgId)
        {
            route = sDungeonRouteMgr.GetByLfgId(lfgId);
            if (route && route->mapId != mapId)
                route = nullptr;
        }
    }

    if (!route)
    {
        // entered on foot (no LFD id): pick the route on this map/difficulty whose first walkable
        // step is closest — for multi-wing dungeons that is the wing we are standing in
        uint32 difficulty = bot->GetMap() ? uint32(bot->GetMap()->GetDifficulty()) : 0;
        float best = 1e9f;
        for (DungeonRoute const* cand : sDungeonRouteMgr.GetByMap(mapId, difficulty))
        {
            for (DungeonRouteStep const& s : cand->steps)
            {
                if (!s.IsWalkable())
                    continue;
                float d = bot->GetExactDist(s.x, s.y, s.z);
                if (d < best)
                {
                    best = d;
                    route = cand;
                }
                break;
            }
        }
    }

    if (!route)
        return nullptr;

    st.lfgId = route->lfgId;
    st.visited.assign(route->steps.size(), 0);
    st.wipesAtStep.assign(route->steps.size(), 0);

    uint32 walkable = 0;
    for (DungeonRouteStep const& s : route->steps)
        if (s.IsWalkable())
            ++walkable;

    std::ostringstream out;
    out << "Dungeon lead: route '" << route->name << "', " << walkable << " stops";
    botAI->TellMasterNoFacing(out);
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} route lfg={} '{}' map={} steps={} walkable={}", bot->GetName(),
             route->lfgId, route->name, route->mapId, route->steps.size(), walkable);
    DungeonLead::RecordEvent(botAI, "route_selected", std::to_string(walkable) + " stops",
                             RouteScopeJson(*route));
    return route;
}

namespace
{
    // The completed-encounter mask of the instance the session runs in (false when the bot is not in
    // it, or the map has no instance script). Read on the map's own thread or after the map updates.
    bool InstanceEncounterMask(Player* bot, DungeonLeadState const& st, uint32& mask)
    {
        Map* map = bot->GetMap();
        if (!map || !map->IsDungeon() || map->GetInstanceId() != st.instanceId)
            return false;
        InstanceScript* script = bot->GetInstanceScript();
        if (!script)
            return false;
        mask = script->GetCompletedEncounterMask();
        return true;
    }

    // A boss spawn of the row alive in the map (the spawn store holds every creature of an instance).
    bool BossSpawnAlive(Map* map, DungeonRouteStep const& step)
    {
        Map::CreatureBySpawnIdContainer& store = map->GetCreatureBySpawnIdStore();
        for (uint32 spawnId : step.bossSpawnIds)
        {
            auto const range = store.equal_range(spawnId);
            if (std::any_of(range.first, range.second, [](auto const& kv) { return kv.second && kv.second->IsAlive(); }))
                return true;
        }
        return false;
    }

    std::string BossStatePayload(DungeonRouteStep const& step, size_t index, DungeonLeadKernel::BossStateFacts const& f,
                                 DungeonLeadKernel::BossStateVerdict verdict)
    {
        return DungeonLeadKernel::JsonLine()
            .Str("name", step.boss)
            .Num("step", uint32_t(index))
            .Num("entry", uint32_t(step.entry))
            .Num("bit", int32_t(f.encounterBit))
            .Str("verdict", DungeonLeadKernel::ToString(verdict))
            .Bool("alive_in_map", f.aliveInMap)
            .Num("alive_seen", f.aliveSeen)
            .Num("spawns", uint32_t(step.bossSpawnIds.size()))
            .Done();
    }

    // Writes a row's verdict when it differs from the last one written; a conflict also gets its own event.
    void TellBossState(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRouteStep const& step, size_t index,
                       DungeonLeadKernel::BossStateFacts const& f, DungeonLeadKernel::BossStateVerdict verdict)
    {
        if (verdict == DungeonLeadKernel::BossStateVerdict::Unmapped || index >= st.bossStateTold.size() ||
            !DungeonLeadKernel::BossStateChanged(st.bossStateTold[index], verdict))
            return;
        st.bossStateTold[index] = DungeonLeadKernel::BossStateTold(verdict);
        std::string const payload = BossStatePayload(step, index, f, verdict);
        DungeonLead::RecordEventV2(botAI, "boss_state", payload);
        if (verdict == DungeonLeadKernel::BossStateVerdict::Conflict)
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} boss '{}': the instance credits it as done, yet one is alive",
                     botAI->GetBot()->GetName(), step.boss);
            DungeonLead::RecordEventV2(botAI, "boss_state_conflict", payload);
        }
    }
}

void DungeonLead::SyncBossStates(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRoute const& route)
{
    Player* bot = botAI->GetBot();
    if (!sDungeonLeadConfig.dungeonLeadBossStateFromInstance ||
        !DungeonLeadKernel::BossStateSyncAllowed(!st.fightUnits.empty(), bot->IsInCombat()))
        return;
    uint32 mask = 0;
    if (!InstanceEncounterMask(bot, st, mask))
        return;
    if (st.bossStateTold.size() != route.steps.size())
        st.bossStateTold.assign(route.steps.size(), 0);
    for (size_t i = 0; i < route.steps.size(); ++i)
    {
        DungeonRouteStep const& step = route.steps[i];
        if (step.encounterBit < 0)
            continue;
        DungeonLeadKernel::BossStateFacts f;
        f.encounterBit = step.encounterBit;
        f.completedMask = mask;
        f.aliveInMap = BossSpawnAlive(bot->GetMap(), step);
        DungeonLeadKernel::BossStateVerdict const verdict = DungeonLeadKernel::DecideBossState(f);
        TellBossState(botAI, st, step, i, f, verdict);
        // A summoned boss has no spawn to look at: the walk settles it only on sight (TrackPack).
        if (DungeonLeadKernel::BossStateClears(verdict) && !step.bossSpawnIds.empty() &&
            !sDungeonRouteMgr.IsStepKilled(st.instanceId, step.entry))
            sDungeonRouteMgr.MarkStepKilled(st.instanceId, step.entry);
        else if (DungeonLeadKernel::BossStateUnmarks(verdict) && sDungeonRouteMgr.IsStepKilled(st.instanceId, step.entry))
            sDungeonRouteMgr.ClearStepKilled(st.instanceId, step.entry);
    }
}

void DungeonLead::SetPackState(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack,
                               DungeonLeadKernel::PackState next)
{
    if (st.packId != pack.id)
    {
        st.packId = pack.id;  // a new pack: its state starts over
        st.packState = DungeonLeadKernel::PackState::Unknown;
        st.packLocked.clear();
        st.packResolutionKey = 0;
    }
    if (st.packState == next)
        return;
    std::string const line = "#" + std::to_string(pack.id) + " " + pack.name + " (" + ToString(pack.type) + ") " +
                             DungeonLeadKernel::ToString(st.packState) + "->" + DungeonLeadKernel::ToString(next);
    std::string const payload = DungeonLeadKernel::JsonLine()
                                    .Num("pack_id", uint32_t(pack.id))
                                    .Str("name", pack.name)
                                    .Str("type", ToString(pack.type))
                                    .Bool("boss", pack.bossPack)
                                    .Bool("optional", pack.optional)
                                    .Str("from", DungeonLeadKernel::ToString(st.packState))
                                    .Str("to", DungeonLeadKernel::ToString(next))
                                    .Done();
    st.packState = next;
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} pack {}", botAI->GetBot()->GetName(), line);
    DungeonLead::RecordEvent(botAI, "pack_state", line, payload);
}

DungeonPackSighting DungeonLead::TrackPack(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack)
{
    bool const samePack = st.packId == pack.id;
    // The lock names creature objects; a group that is respawned (its leader resets) comes back as new
    // ones, and a pack locked to creatures that are gone sees nothing at its spot and waits for the stuck
    // timeout (DungeonLeadKernel::PackLockStale). Once the locked creatures have all been out of the world for
    // kPackLockGoneMs in a row (a respawn takes a few seconds to come back) the lock goes: the pack is resolved
    // by its spawn area again. The tick it goes does not settle the pack by the kill memory (below).
    bool lockReleased = false;
    if (samePack && st.packState == DungeonLeadKernel::PackState::Engaged && !st.packLocked.empty())
    {
        size_t inWorld = 0;
        for (ObjectGuid const& g : st.packLocked)
            if (ObjectAccessor::GetCreature(*botAI->GetBot(), g))
                ++inWorld;
        bool const fighting = botAI->GetBot()->IsInCombat() || !st.fightUnits.empty();
        uint32 goneMs = 0;
        if (inWorld == 0 && !fighting)
            goneMs = DungeonLeadKernel::ObserveGapClock(st.packLockGone, getMSTime());
        else
            st.packLockGone = DungeonLeadKernel::GapClock();
        if (DungeonLeadKernel::PackLockStale(st.packLocked.size(), inWorld, fighting, goneMs))
        {
            DungeonLead::RecordEventV2(botAI, "pack_lock_released",
                                       DungeonLeadKernel::JsonLine()
                                           .Num("pack_id", uint32_t(pack.id))
                                           .Str("name", pack.name)
                                           .Num("locked", uint32_t(st.packLocked.size()))
                                           .Num("gone_ms", goneMs)
                                           .Done());
            st.packLocked.clear();
            st.packLockGone = DungeonLeadKernel::GapClock();
            st.packResolutionKey = 0;
            SetPackState(botAI, st, pack, DungeonLeadKernel::PackState::Unknown);
            lockReleased = true;
        }
    }
    else
        st.packLockGone = DungeonLeadKernel::GapClock();
    std::vector<ObjectGuid> const noLock;
    DungeonPackSighting sighting =
        DungeonPacks::Observe(botAI->GetBot(), pack, st.instanceId, samePack ? st.packLocked : noLock);
    DungeonLeadKernel::PackState const prev = samePack ? st.packState : DungeonLeadKernel::PackState::Unknown;
    if (!lockReleased && !sighting.observation.rememberedKilled && prev != DungeonLeadKernel::PackState::Cleared &&
        prev != DungeonLeadKernel::PackState::Skipped)
    {
        bool killedAtSpot = false;
        for (uint32 entry : pack.expectedEntries)
            killedAtSpot = killedAtSpot ||
                           sDungeonRouteMgr.KilledNear(st.instanceId, entry, pack.x, pack.y, pack.z, DungeonPacks::kMemberRadius);
        if (DungeonLeadKernel::RememberedKillClears(killedAtSpot, prev == DungeonLeadKernel::PackState::Engaged,
                                                    sighting.observation.alive,
                                                    botAI->GetBot()->GetExactDist(pack.x, pack.y, pack.z)))
        {
            sighting.observation.rememberedKilled = true;
            DungeonLead::RecordEventV2(botAI, "pack_killed_elsewhere",
                                       DungeonLeadKernel::JsonLine()
                                           .Num("pack_id", uint32_t(pack.id))
                                           .Str("name", pack.name)
                                           .Num("entry", uint32_t(pack.expectedEntries.empty() ? 0 : pack.expectedEntries.front()))
                                           .Done());
        }
    }
    // A boss the instance credits as done, with nothing of it alive or found: done, wherever the
    // leader stands (the memory above only knows kills it saw).
    if (!lockReleased && sDungeonLeadConfig.dungeonLeadBossStateFromInstance && pack.bossPack && !sighting.observation.rememberedKilled && prev != DungeonLeadKernel::PackState::Cleared &&
        prev != DungeonLeadKernel::PackState::Skipped && sighting.observation.found == 0 &&
        pack.id >= 1 && DungeonLeadKernel::BossStateSyncAllowed(!st.fightUnits.empty(), botAI->GetBot()->IsInCombat()))
    {
        DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        uint32 mask = 0;
        if (route && pack.id <= route->steps.size() && InstanceEncounterMask(botAI->GetBot(), st, mask))
        {
            size_t const index = pack.id - 1;
            DungeonRouteStep const& step = route->steps[index];
            if (st.bossStateTold.size() != route->steps.size())
                st.bossStateTold.assign(route->steps.size(), 0);
            DungeonLeadKernel::BossStateFacts f;
            f.encounterBit = step.encounterBit;
            f.completedMask = mask;
            f.aliveSeen = sighting.observation.alive;
            f.aliveInMap = BossSpawnAlive(botAI->GetBot()->GetMap(), step);
            DungeonLeadKernel::BossStateVerdict const verdict = DungeonLeadKernel::DecideBossState(f);
            TellBossState(botAI, st, step, index, f, verdict);
            if (DungeonLeadKernel::BossStateClears(verdict))
            {
                sighting.observation.rememberedKilled = true;
                DungeonLead::RecordEventV2(botAI, "pack_killed_by_state",
                                           DungeonLeadKernel::JsonLine()
                                               .Num("pack_id", uint32_t(pack.id))
                                               .Str("name", pack.name)
                                               .Num("entry", uint32_t(step.entry))
                                               .Num("bit", int32_t(step.encounterBit))
                                               .Done());
            }
        }
    }
    sighting.observation.displaced = DungeonPartyState::DisplacedEnemyAlive(botAI->GetBot());
    SetPackState(botAI, st, pack, DungeonLeadKernel::DecidePackState(prev, sighting.observation));

    // a unit of the row that dropped off its floor is not followed: once per pack
    if (sighting.fallen && st.packFallenTold != pack.id)
    {
        st.packFallenTold = pack.id;
        DungeonLead::RecordEventV2(botAI, "pack_unit_fallen",
                                   DungeonLeadKernel::JsonLine()
                                       .Num("pack_id", uint32_t(pack.id))
                                       .Str("name", pack.name)
                                       .Num("entry", uint32_t(pack.expectedEntries.empty() ? 0 : pack.expectedEntries.front()))
                                       .Num("units", sighting.fallen)
                                       .Str("state", DungeonLeadKernel::ToString(st.packState))
                                       .Done());
    }

    // a far group of the same entry that was not taken for this row, because the row's own group is
    // dead: once per pack
    if (sighting.farRejected && st.packFarTold != pack.id)
    {
        st.packFarTold = pack.id;
        DungeonLead::RecordEventV2(botAI, "pack_far_unit_ignored",
                                   DungeonLeadKernel::JsonLine()
                                       .Num("pack_id", uint32_t(pack.id))
                                       .Str("name", pack.name)
                                       .Num("entry", uint32_t(pack.expectedEntries.empty() ? 0 : pack.expectedEntries.front()))
                                       .Num("units", sighting.farRejected)
                                       .Num("nearest_dist", sighting.farRejectedYd)
                                       .Str("state", DungeonLeadKernel::ToString(st.packState))
                                       .Done());
    }

    // Once the pack itself is fighting, its membership is fixed - a neighbouring group with the
    // same entry can't join it afterwards except by actually attacking the party (as an add).
    if (st.packState == DungeonLeadKernel::PackState::Engaged && st.packLocked.empty())
    {
        st.packLocked = sighting.members;
        // schema v2: the pack's own members at engage - what joins the fight beyond them is an add
        std::string members;
        for (ObjectGuid const& g : sighting.members)
            if (Creature* c = ObjectAccessor::GetCreature(*botAI->GetBot(), g))
                members += (members.empty() ? "" : ",") + UnitJson(c);
        DungeonLead::RecordEventV2(botAI, "pull_members_resolved",
                                   DungeonLeadKernel::JsonLine()
                                       .Num("pack_id", uint32_t(pack.id))
                                       .Str("objective", pack.name)
                                       .Str("requirement", pack.optional ? "optional" : "mandatory")
                                       .Bool("boss", pack.bossPack)
                                       .Num("expected_entry", uint32_t(pack.expectedEntries.empty() ? 0 : pack.expectedEntries.front()))
                                       .Num("pack_x", pack.x)
                                       .Num("pack_y", pack.y)
                                       .Num("pack_z", pack.z)
                                       .Raw("core_members", "[" + members + "]")
                                       .Done());
    }

    if (st.debugMode)
    {
        // membership, rejections and the lock - not the add count, which changes all fight long
        uint32 const key = uint32(sighting.members.size()) | (sighting.rejected << 16) |
                           (uint32(st.packLocked.empty() ? 0 : 1) << 24);
        if (key != st.packResolutionKey)
        {
            st.packResolutionKey = key;
            std::string entries;
            for (uint32 e : pack.expectedEntries)
                entries += (entries.empty() ? "" : "/") + std::to_string(e);
            DungeonLead::RecordEvent(botAI, "pack_resolution",
                                     "#" + std::to_string(pack.id) + " entries=" + entries +
                                         " members=" + std::to_string(sighting.members.size()) +
                                         " adds=" + std::to_string(sighting.engagedAdds) +
                                         " rejected=" + std::to_string(sighting.rejected) +
                                         " reason=" + (st.packLocked.empty() ? "spawn_area" : "locked_on_engage"));
        }
    }
    return sighting;
}

void DungeonLead::AdvanceStep(DungeonLeadState& st, bool confirmed)
{
    if (confirmed)
        st.checkpointStep = int32(st.stepIndex);
    if (st.stepIndex < st.visited.size())
        st.visited[st.stepIndex] = 1;
    ++st.stepIndex;
    st.bestDist = 0.f;
    st.stuckAttempts = 0;
    st.stuckTs = 0;
    st.walkKillSeen = false;
    st.unstuckUsed = false;
    st.dropAttempts = 0;
    st.dropLastRefused = 0;
    st.meshEndTs = 0;
    st.ResetJump();
    st.eventWaitMs = st.eventWaitLastTs = st.talkTriedTs = 0;
    st.eventHold = DungeonLeadKernel::EventHoldClock();
    st.eventHoldEndTold = false;
    st.talkNpcStillSince = 0;
    st.talkGoneTold = false;
    st.talkGoneAtSpotMs = st.talkGoneLastTs = 0;
    st.talkSeen = false;
    st.useAttempts = 0;
    st.useAttemptTs = 0;
    st.ritualSeenTs = st.ritualGoneTs = 0;
    st.interactionIssued = false;
    st.interactionAskedPlayer = false;
    // the next step's pack and pull (if any) start from scratch
    st.packId = 0;
    st.packState = DungeonLeadKernel::PackState::Unknown;
    st.packLocked.clear();
    st.packLockGone = DungeonLeadKernel::GapClock();
    st.pullState = DungeonLeadKernel::PullState::None;
    st.pullStateTs = 0;
    st.pullAttempts = 0;
    st.pullOrderRefused = false;
    st.pullOrderGiven = false;
    st.pullFormSince = 0;
    st.pullFights = 0;
    st.pullPackFought = false;
    st.pullNoSightSince = 0;
    st.pullPatrolSince = 0;
    st.pullStopSince = 0;
    st.scriptHold = DungeonLeadKernel::ScriptHold();
    st.leaderHoldReleased = false;
    st.leaderHoldReadySince = 0;
    st.objectiveFailures = 0;
    st.interactionType = DungeonLeadKernel::InteractionType::None;
    st.interactionState = DungeonLeadKernel::InteractionState::None;
    st.targetPrimary = st.targetSecondary = st.targetCc = st.targetThird = ObjectGuid::Empty;  // that fight's plan is done
    st.ccFailed.clear();
}

void DungeonLead::SkipStep(DungeonLeadState& st, DungeonRouteStep const& step, DungeonFailureDomain domain,
                           DungeonFailureReason reason)
{
    st.skippedSteps.push_back(step.boss);
    if (step.IsMandatory())
    {
        st.mandatorySkipped = true;
        st.outcome = DungeonRunOutcome::Partial;
        st.failureDomain = domain;
        st.failureReason = reason;
    }
    AdvanceStep(st, /*confirmed*/ false);
}

void DungeonLead::ResetStepState(DungeonLeadState& st)
{
    st.packId = 0;
    st.packState = DungeonLeadKernel::PackState::Unknown;
    st.packLocked.clear();
    st.packLockGone = DungeonLeadKernel::GapClock();
    st.pullState = DungeonLeadKernel::PullState::None;
    st.pullStateTs = 0;
    st.pullAttempts = 0;
    st.pullOrderRefused = false;
    st.pullOrderGiven = false;
    st.pullFormSince = 0;
    st.pullFights = 0;
    st.pullPackFought = false;
    st.pullNoSightSince = 0;
    st.pullPatrolSince = 0;
    st.pullStopSince = 0;
    st.scriptHold = DungeonLeadKernel::ScriptHold();
    st.leaderHoldReleased = false;
    st.leaderHoldReadySince = 0;
    st.standIdleMs = st.standIdleLastTs = st.standOtherSince = 0;
    st.standHoldTold = false;
    st.anchorLatch = 0;
    st.firstHitTold = false;
    st.markHoldTold = false;
    st.anchorSet = false;
    st.anchorFightId = 0;
    st.targetPrimary = st.targetSecondary = st.targetCc = st.targetThird = ObjectGuid::Empty;
    st.arrivedTold = false;
    st.spotIndex = 0;
    st.bestDist = 0.f;
    st.stuckTs = 0;
    st.stuckAttempts = 0;
    st.walkKillSeen = false;
    st.unstuckUsed = false;
    st.dropAttempts = 0;
    st.dropLastRefused = 0;
    st.meshEndTs = 0;
    st.ResetJump();
    st.eventWaitMs = st.eventWaitLastTs = st.talkTriedTs = 0;
    st.talkNpcStillSince = 0;
    st.talkGoneTold = false;
    st.talkGoneAtSpotMs = st.talkGoneLastTs = 0;
    st.talkSeen = false;
    st.useAttempts = 0;
    st.useAttemptTs = 0;
    st.ritualSeenTs = st.ritualGoneTs = 0;
    st.interactionIssued = false;
    st.interactionAskedPlayer = false;
    st.ccFailed.clear();
    st.eventHold = DungeonLeadKernel::EventHoldClock();
    st.eventHoldEndTold = false;
    st.interactionType = DungeonLeadKernel::InteractionType::None;
    st.interactionState = DungeonLeadKernel::InteractionState::None;
}

bool DungeonLead::FailObjective(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRouteStep const& step,
                                DungeonFailureDomain domain, DungeonFailureReason reason, std::string const& why)
{
    DungeonObjectiveRequirement const requirement = step.Requirement();
    ++st.objectiveFailures;
    DungeonLeadKernel::ObjectiveFailureAction const action = DungeonLeadKernel::DecideObjectiveFailure(
        requirement, st.objectiveFailures, sDungeonLeadConfig.dungeonLeadObjectiveRetryRounds);
    std::string const detail = step.boss + " requirement=" + ToString(requirement) + " why=" + why +
                               " round=" + std::to_string(st.objectiveFailures) + " action=" +
                               DungeonLeadKernel::ToString(action);
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} objective failed: {}", botAI->GetBot()->GetName(), detail);
    std::string const payload = DungeonLeadKernel::JsonLine()
                                    .Str("name", step.boss)
                                    .Num("step", uint32_t(st.stepIndex))
                                    .Str("requirement", ToString(requirement))
                                    .Str("why", why)
                                    .Num("round", uint32_t(st.objectiveFailures))
                                    .Str("action", DungeonLeadKernel::ToString(action))
                                    .Done();

    switch (action)
    {
        case DungeonLeadKernel::ObjectiveFailureAction::Skip:
        {
            if (DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr)
            {
                DungeonPack const pack = DungeonPacks::ForStep(*route, st.stepIndex, st.spotIndex);
                if (pack.Exists())
                    SetPackState(botAI, st, pack, DungeonLeadKernel::PackState::Skipped);
            }
            DungeonLead::RecordEvent(botAI, "objective_skipped", detail, payload);
            botAI->TellMasterNoFacing("Dungeon lead: can't do " + step.boss + ", moving on");
            SkipStep(st, step, domain, reason);
            return false;
        }
        case DungeonLeadKernel::ObjectiveFailureAction::Retry:
            DungeonLead::RecordEvent(botAI, "objective_retry", detail, payload);
            botAI->TellMasterNoFacing("Dungeon lead: " + step.boss + " didn't work out, trying again");
            ResetStepState(st);
            return false;
        case DungeonLeadKernel::ObjectiveFailureAction::Abort:
            break;
    }

    // Out of rounds on something that must not be skipped: stop here rather than walk past it.
    st.outcome = DungeonRunOutcome::Partial;
    st.failureDomain = domain;
    st.failureReason = reason;
    st.skippedSteps.push_back(step.boss);
    st.mandatorySkipped = true;
    DungeonLead::RecordEvent(botAI, "objective_failed", detail, payload);
    DungeonLead::RecordRunSummary(botAI, "objective_failed");
    botAI->TellMasterNoFacing("Dungeon lead: can't get past " + step.boss + " - stopping here");
    Stop(botAI, /*giveLeaderBack*/ true);
    return true;
}

void DungeonLead::RestoreCheckpoint(PlayerbotAI* botAI, DungeonLeadState& st)
{
    st.ForgetStuckEnemies();
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    uint32 const from = st.stepIndex;
    uint32 const to = DungeonLeadKernel::ResumeStepAfterWipe(st.checkpointStep, st.stepIndex);

    // The wipes of each step are counted; an optional pack that has wiped the party twice is left
    // alone for the rest of the run (DungeonLeadKernel::SkipAfterWipe), as an optional objective that
    // failed is.
    if (route && from < route->steps.size() && from < st.wipesAtStep.size())
    {
        DungeonRouteStep const& wiped = route->steps[from];
        if (st.wipesAtStep[from] < 255)
            ++st.wipesAtStep[from];
        uint8 const wipes = st.wipesAtStep[from];
        if (DungeonLeadKernel::SkipAfterWipe(SkipOptionalEligible(wiped.kind, wiped.entry), wipes))
        {
            DungeonPack const pack = DungeonPacks::ForStep(*route, from, st.spotIndex);
            if (pack.Exists())
                SetPackState(botAI, st, pack, DungeonLeadKernel::PackState::Skipped);
            st.skippedSteps.push_back(wiped.boss);
            std::string const detail = wiped.boss + " requirement=optional why=wiped round=" + std::to_string(wipes) +
                                       " action=skip";
            DungeonLead::RecordEvent(botAI, "objective_skipped", detail,
                                     DungeonLeadKernel::JsonLine()
                                         .Str("name", wiped.boss)
                                         .Num("step", uint32_t(from))
                                         .Str("requirement", "optional")
                                         .Str("why", "wiped")
                                         .Num("round", uint32_t(wipes))
                                         .Str("action", "skip")
                                         .Done());
            botAI->TellMasterNoFacing("Dungeon lead: can't do " + wiped.boss + ", moving on");
        }
    }

    if (route && to < from)
    {
        // Reopen what was only passed over since the checkpoint; drop those from the skipped list
        // and take back a Partial verdict that only they caused - they get a fresh try.
        for (uint32 i = to; i < from && i < route->steps.size(); ++i)
        {
            if (i < st.wipesAtStep.size() &&
                DungeonLeadKernel::SkipAfterWipe(SkipOptionalEligible(route->steps[i].kind, route->steps[i].entry),
                                                 st.wipesAtStep[i]))
                continue;  // left alone after its wipes, whatever a wipe on a later step reopens
            if (i < st.visited.size())
                st.visited[i] = 0;
            std::string const& name = route->steps[i].boss;
            st.skippedSteps.erase(std::remove(st.skippedSteps.begin(), st.skippedSteps.end(), name),
                                  st.skippedSteps.end());
        }
        bool mandatoryLeft = false;
        for (std::string const& name : st.skippedSteps)
            for (DungeonRouteStep const& s : route->steps)
                if (s.boss == name && s.IsMandatory())
                    mandatoryLeft = true;
        if (st.mandatorySkipped && !mandatoryLeft && st.outcome == DungeonRunOutcome::Partial)
        {
            st.outcome = DungeonRunOutcome::Running;
            st.failureDomain = DungeonFailureDomain::None;
            st.failureReason = DungeonFailureReason::None;
        }
        st.mandatorySkipped = mandatoryLeft;
        st.stepIndex = to;
    }

    // A route with path anchors is walked anchor by anchor: its mesh is too long for one path query
    // and the tiles load as the party gets there. After a wipe the party stands at the entrance and
    // the resume step can be hundreds of yards away with no path to it. Walk the anchors again from
    // the first; what was cleared or passed over is still visited and skipped.
    if (route && st.stepIndex > 0 && st.stepIndex < route->steps.size())
    {
        bool anchors = false;
        for (DungeonRouteStep const& r : route->steps)
            anchors = anchors || r.IsPathAnchor();
        DungeonRouteStep const& resume = route->steps[st.stepIndex];
        Player* leader = botAI->GetBot();
        // a leader that stands below the authored jump (revived there) has no way back up to walk
        DungeonRouteStep const* jumpStep = route->JumpStep();
        bool const leaderBelowJump = jumpStep && leader->GetMapId() == route->mapId &&
                                     DungeonLeadKernel::BelowDrop(leader->GetPositionZ(), jumpStep->dropZ);
        if (!leaderBelowJump &&
            DungeonLeadKernel::WalkBackFromEntrance(anchors, st.stepIndex, resume.HasPosition(),
                                                    leader->GetExactDist(resume.x, resume.y, resume.z),
                                                    resume.z - leader->GetPositionZ()))
        {
            // the dead ends the party is past are not walked again
            std::vector<bool> isAnchor;
            std::vector<DungeonLeadKernel::AnchorSpot> spots;
            for (DungeonRouteStep const& r : route->steps)
            {
                isAnchor.push_back(r.IsPathAnchor());
                spots.push_back({r.IsPathAnchor() && r.HasPosition(), r.hasNear, r.x, r.y, r.z});
            }
            std::vector<bool> const deadEnd = DungeonLeadKernel::AnchorsInDeadEnds(spots, st.stepIndex);
            uint32_t leftOut = 0;
            for (size_t i = 0; i < isAnchor.size(); ++i)
                if (deadEnd[i])
                {
                    isAnchor[i] = false;
                    ++leftOut;
                }
            DungeonLeadKernel::ReopenPathAnchors(st.visited, isAnchor, st.stepIndex);
            DungeonLead::RecordEvent(botAI, "checkpoint_walk_back",
                                     "step " + std::to_string(st.stepIndex) + " -> 0, " + std::to_string(leftOut) +
                                         " anchors in dead ends left out, resume " +
                                         std::to_string(int(leader->GetExactDist(resume.x, resume.y, resume.z))) +
                                         " yd away");
            st.stepIndex = 0;
        }
    }

    // Whatever the current step is, look at it afresh: packs reset when the party wipes.
    ResetStepState(st);
    st.objectiveFailures = 0;

    std::string const checkpoint = route && st.checkpointStep >= 0 && size_t(st.checkpointStep) < route->steps.size()
                                       ? route->steps[st.checkpointStep].boss
                                       : std::string("none");
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} checkpoint restore: step {} -> {} (checkpoint {})",
             botAI->GetBot()->GetName(), from, st.stepIndex, checkpoint);
    DungeonLead::RecordEvent(botAI, "checkpoint_restore", "from=" + std::to_string(from) + " to=" +
                                                              std::to_string(st.stepIndex) + " checkpoint=" + checkpoint,
                             DungeonLeadKernel::JsonLine()
                                 .Num("from_step", int32_t(from))
                                 .Num("to_step", uint32_t(st.stepIndex))
                                 .Str("checkpoint", checkpoint)
                                 .Num("checkpoint_step", int32_t(st.checkpointStep))
                                 .Done());
}

// The faction the instance's scripts see the party as (InstanceScript::GetTeamIdInInstance: the creating player's team, the connected group leader's when there is one),
// which decides which unit a spawn turns into; the bot's own while the instance has none yet.
static bool PartyIsAlliance(Player* bot)
{
    if (InstanceScript* script = bot->GetInstanceScript())
        if (TeamId const team = script->GetTeamIdInInstance(); team != TEAM_NEUTRAL)
            return team == TEAM_ALLIANCE;
    return bot->GetTeamId() == TEAM_ALLIANCE;
}

// Whether the route walk passes the step without walking it: done, killed (a boss that died in a fight
// on another step), not walkable and not mandatory, an optional fight the config skips, or a row for the
// other faction (`team=`).
static bool StepPassed(DungeonLeadState const& st, DungeonRouteStep const& s, size_t index, bool partyAlliance)
{
    return (index < st.visited.size() && st.visited[index]) ||
           DungeonLeadKernel::RowAbsentForTeam(s.team, partyAlliance) || (index < st.wipesAtStep.size() &&
            DungeonLeadKernel::SkipAfterWipe(SkipOptionalEligible(s.kind, s.entry), st.wipesAtStep[index])) ||
           (!s.IsWalkable() && !s.IsMandatory()) ||
           (sDungeonLeadConfig.dungeonLeadSkipOptional && SkipOptionalEligible(s.kind, s.entry)) ||
           (s.entry && EntryKillMemoryEligible(s.kind, s.entry) && sDungeonRouteMgr.IsStepKilled(st.instanceId, s.entry)) ||
           DungeonPacks::HeroicRowKilled(st.instanceId, s);
}

// The route is over (no step left, or the guard pass ended it, CheckRouteEnd): says so, writes the run
// summary and, for a session nobody holds for a player, stops it.
void DungeonLead::FinishRoute(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRoute const& route)
{
    Player* bot = botAI->GetBot();
    if (!st.doneTold)
    {
        st.doneTold = true;
        // RunOutcome: a mandatory stop (IsMandatory()) that got skipped/stuck/not-found means
        // this run is PARTIAL, not COMPLETE, no matter how many optional stops were also
        // skipped. st.outcome was already set to Partial at the skip site if this applies; this
        // is only reached for Complete otherwise. The RecordEvent name itself carries the
        // outcome for anyone parsing the CSV, not just the wording of the chat line.
        //
        // A route with no IsMandatory() step AT ALL (every row is optional/event/door/skip)
        // reaches here having proven nothing - there was never a mandatory step to fail.
        // Downgrade that case to Blocked/UnsupportedEvent rather than Complete, so it cannot look
        // identical to a real full clear.
        bool const hadNothingToVerify = !route.HasAnyMandatory();
        if (hadNothingToVerify)
        {
            st.outcome = DungeonRunOutcome::Blocked;
            st.failureDomain = DungeonFailureDomain::Encounter;
            st.failureReason = DungeonFailureReason::UnsupportedEvent;
        }
        else if (!st.mandatorySkipped)
            st.outcome = DungeonRunOutcome::Complete;
        char const* outcome = hadNothingToVerify ? "BLOCKED (no mandatory objective on this route)"
                               : st.mandatorySkipped ? "PARTIAL" : "complete";
        std::ostringstream out;
        if (st.skippedSteps.empty() && !hadNothingToVerify)
            out << "Dungeon lead: route complete";
        else
        {
            out << "Dungeon lead: route " << outcome << " (" << st.skippedSteps.size() << " stop(s) skipped:";
            for (size_t i = 0; i < st.skippedSteps.size(); ++i)
                out << (i ? ", " : " ") << st.skippedSteps[i];
            out << ")";
        }
        // A completed route is the modeled route - say when that is not the whole dungeon
        if (route.Scope() == DungeonRouteScope::PartialModel)
            out << " - modeled route only, " << route.UnmodeledSteps().size() << " part(s) of this dungeon not modeled";
        botAI->TellMasterNoFacing(out);
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} route {} ({} skipped, scope {})", bot->GetName(), outcome,
                 st.skippedSteps.size(), ToString(route.Scope()));
        DungeonLead::RecordEvent(botAI, hadNothingToVerify ? "route_blocked" :
                                  st.mandatorySkipped ? "route_partial" : "route_complete",
                                  std::to_string(st.skippedSteps.size()) + " skipped", RouteScopeJson(route));
        DungeonLead::RecordRunSummary(botAI, "route_end");

        // Capture what Stop() below will erase before it erases it - same reasoning as
        // RecordRunSummary/RecordEvent needing to run before Stop() elsewhere in this file.
        bool const wasTestMode = st.testMode;
        DungeonLeadSessionOrigin const origin = st.origin;
        bool const routeDone = st.outcome == DungeonRunOutcome::Complete;

        // "startdungeon test": report a structured RunResult at the terminal outcome, then clear
        // test mode so any further play this session isn't mislabeled as a test. One line, not
        // several - TellMasterNoFacing sends a single WoW chat packet, and a whisper does not
        // reliably render as multiple lines client-side.
        if (st.testMode)
        {
            uint32 durationMs = GetMSTimeDiffToNow(st.testStartTs);
            std::ostringstream report;
            report << "DungeonLead Test #" << st.runId << ": " << (route.name)
                   << " -> " << ToString(st.outcome);
            if (st.outcome == DungeonRunOutcome::Partial || st.outcome == DungeonRunOutcome::Blocked)
                report << " (" << ToString(st.failureDomain) << "/" << ToString(st.failureReason) << ")";
            report << " | duration " << (durationMs / 60000) << "m" << ((durationMs / 1000) % 60) << "s"
                   << " | skipped " << st.skippedSteps.size()
                   << " | manual interventions " << st.manualInterventions
                   << " | wipes " << st.wipeCount;
            botAI->TellMasterNoFacing(report);
            DungeonLead::RecordEvent(botAI, "test_result",
                std::string(ToString(st.outcome)) + " duration_ms=" + std::to_string(durationMs) +
                " manual_interventions=" + std::to_string(st.manualInterventions));
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} TEST RESULT run={} outcome={} duration_ms={}",
                     bot->GetName(), st.runId, ToString(st.outcome), durationMs);
            st.testMode = false;
        }

        // Every AutoCanary session (organic or targeted) is always testMode=true (see the
        // StartSession() call sites in DungeonLeadCanary.cpp/DungeonTestBotPool.cpp), so
        // wasTestMode covers "this was a canary run": a finished canary session is stopped here
        // so it frees its CanaryMaxConcurrent slot and is not later force-stopped and mislabeled
        // as "canary_timeout". A non-test "startdungeon" from a real human (origin==Manual,
        // wasTestMode==false) is left running - a player who typed that command may still want
        // the group held/formed after the pathed content runs out (farming, waiting on
        // something the route doesn't model).
        if (origin == DungeonLeadSessionOrigin::Queue)
        {
            // The route has ended: the lead goes back to the player. Whether the dungeon is done
            // is the dungeon finder's to say, not the route's - a route may end short of the
            // dungeon's real end - so how the run ended is told, and the bots leave the group,
            // from the queue start's own update once the finder reports the dungeon finished.
            Player* player = botAI->GetMaster();
            if (Group* group = bot->GetGroup())
            {
                DungeonLead::QueueRunReport report;
                report.group = group->GetGUID();
                report.player = player ? player->GetGUID() : ObjectGuid::Empty;
                report.tank = bot->GetGUID();
                report.tag = MakeRunTag(st);
                report.routeComplete = routeDone;
                report.fullScope = route.Scope() == DungeonRouteScope::Full;
                report.scope = ToString(route.Scope());
                report.unmodeledParts = uint32(route.UnmodeledSteps().size());
                DungeonLead::WatchQueueRun(report);
            }
            DungeonLead::Stop(botAI, /*giveLeaderBack*/ true);
        }
        else if (wasTestMode || origin != DungeonLeadSessionOrigin::Manual)
            DungeonLead::Stop(botAI, /*giveLeaderBack*/ true);
    }
}

// The route walk ends the route only while the party is ready to walk (it runs in the Travelling
// state), so a member that is dead or on its way back, a recovery or a wait for readiness held the end
// for as long as that lasted. The route ends from here too, once its last mandatory step is done
// (DungeonLeadKernel::DecideRouteEnd): not in a fight, the leader up, a bot still on its way back
// waited for for a bounded time, optional steps still to walk skipped once the party has been held
// from walking them for too long. What happens to a bot that is dead then: a test, canary or queue
// session is stopped (its bots get their strategies back and come back on their own - upstream's own
// corpse run, free inside the dungeon); a session a player started goes on holding, and its run back
// goes on. No bot is moved by the end.
bool DungeonLead::CheckRouteEnd(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party)
{
    Player* bot = botAI->GetBot();
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    if (st.doneTold || st.runSummaryRecorded || !route || !route->HasAnyMandatory() ||
        st.visited.size() != route->steps.size() || st.stepIndex >= route->steps.size() || !bot->IsAlive() ||
        bot->GetMapId() != st.mapId || !DungeonLead::InFiveMan(bot))
        return true;

    std::vector<DungeonLeadKernel::RouteStepFacts> stepFacts(route->steps.size());
    bool const partyAlliance = PartyIsAlliance(bot);
    for (size_t i = st.stepIndex; i < route->steps.size(); ++i)
    {
        DungeonRouteStep const& step = route->steps[i];
        stepFacts[i].passed = StepPassed(st, step, i, partyAlliance);
        stepFacts[i].mandatory = step.IsMandatory();
        stepFacts[i].pathAnchor = step.IsPathAnchor();
    }
    DungeonLeadKernel::RouteTail const tail = DungeonLeadKernel::ClassifyRouteTail(stepFacts, st.stepIndex);
    uint32 const now = getMSTime();
    // the pause after a fight (looting, a last heal) is the walk's too; the longer rest of a heroic
    // party is for the next pack, and at the end of the route there is none
    if (!tail.mandatoryLeft && st.state == DungeonLeadKernel::LeadState::PostCombat &&
        GetMSTimeDiffToNow(st.stateSinceTs) < sDungeonLeadConfig.dungeonLeadPostCombatMinSeconds * IN_MILLISECONDS)
        return true;
    DungeonLeadKernel::ObserveRouteEnd(st.routeEnd, tail.mandatoryLeft, DungeonLeadKernel::RouteEndHeldState(st.state), now);
    if (tail.mandatoryLeft)
        return true;

    DungeonLeadKernel::RouteEndFacts f;
    f.mandatoryLeft = false;
    f.optionalLeft = !tail.optional.empty();
    f.leaderAlive = true;
    f.leaderLeading = !st.paused && st.state != DungeonLeadKernel::LeadState::WipeRecovery &&
                      st.state != DungeonLeadKernel::LeadState::Completing;
    f.anyInCombat = DungeonLeadKernel::AnyInCombat(party.facts);
    // a bot that is dead or on its way back, or a real player who is missing (dead, offline, too far),
    // is waited for a bounded time
    f.membersBack = DungeonLeadKernel::RouteEndMembersBack(
        DungeonLead::RunBackAny(st), DungeonLeadKernel::AnyMemberDead(party.facts),
        party.facts.master.assigned && !DungeonLeadKernel::PlayerPresent(party.facts, DungeonPartyState::Policy()));
    f.msSinceMandatoryDone = getMSTimeDiff(st.routeEnd.since, now);
    f.msHeld = st.routeEnd.heldMs;
    DungeonLeadKernel::RouteEndWhy const why = DungeonLeadKernel::DecideRouteEnd(f);
    if (why == DungeonLeadKernel::RouteEndWhy::None)
        return true;

    // Who was still on the way back, for the record.
    std::string waiting;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* m = ref->GetSource(); m && m != bot && DungeonLead::RunBackActive(st, m))
                waiting += (waiting.empty() ? "" : ",") + m->GetName();
    std::string skipped;
    for (size_t i : tail.optional)
    {
        st.skippedSteps.push_back(route->steps[i].boss);
        skipped += (skipped.empty() ? "" : ",") + route->steps[i].boss;
    }
    DungeonLead::RecordEventV2(botAI, "route_end_early",
                               DungeonLeadKernel::JsonLine()
                                   .Str("why", DungeonLeadKernel::ToString(why))
                                   .Str("state", DungeonLeadKernel::ToString(st.state))
                                   .Num("since_ms", f.msSinceMandatoryDone)
                                   .Num("held_ms", f.msHeld)
                                   .Str("waiting", waiting)
                                   .Str("skipped", skipped)
                                   .Done());
    st.stepIndex = uint32(route->steps.size());
    DungeonLead::ResetStepState(st);
    DungeonLead::FinishRoute(botAI, st, *route);
    return sDungeonRouteMgr.HasState(bot->GetGUID()) &&
           DungeonLeadKernel::IsActive(sDungeonRouteMgr.State(bot->GetGUID()).state);
}

bool DungeonLeadNextAction::Execute(Event /*event*/)
{
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    // The run's terminal summary is written (a manual run held after its route ended):
    // only the formation is held. Re-resolving here (another instance) would walk a new route
    // under the finished run's id.
    if (st.runSummaryRecorded)
        return false;

    DungeonRoute const* route = ResolveRoute(st);
    // Waiting at a closed door (DungeonInteractionController): hold here until it opens or fails.
    if (route && DungeonLeadKernel::InteractionActive(st.interactionState))
        return false;
    if (!route)
    {
        if (!st.noRouteTold)
        {
            st.noRouteTold = true;
            botAI->TellMasterNoFacing(
                "Dungeon lead: no route for this dungeon (event/vehicle dungeon?) - I'll just grind what I see");
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} no route for map={} instance={}", bot->GetName(), bot->GetMapId(),
                     bot->GetInstanceId());
            DungeonLead::RecordEvent(botAI, "no_route", "map=" + std::to_string(bot->GetMapId()));
        }
        return false;
    }

    if (route)
        DungeonLead::SyncBossStates(botAI, st, *route);

    // advance to the next step that is worth walking to
    uint32 const stepBefore = st.stepIndex;
    bool const partyAlliance = PartyIsAlliance(bot);
    while (st.stepIndex < route->steps.size())
    {
        DungeonRouteStep const& s = route->steps[st.stepIndex];
        // SkipOptional skips optional fights only (SkipOptionalEligible) - a path anchor on an
        // optional row is a Travel node and must stay, or routes that need it stop being walkable;
        // `required` trash is a Pull node too but is mandatory.
        // Entry-wide kill memory only ever applies to boss rows (see EntryKillMemoryEligible) - a
        // trash step with the same entry as an earlier cleared pack must still be reached and
        // observed on its own.
        //
        // An unwalkable row (no resolved position) is only silently skippable here if it is ALSO
        // not mandatory. A mandatory-by-kind row (boss/required/door/use/talk, per IsMandatory())
        // that has no position is invalid route data, not harmless-to-skip content - this loop stops
        // advancing and leaves stepIndex pointing at it, so the dispatch below can run it through the
        // same objective-failure policy (retry rounds, then Partial) as any other mandatory
        // objective that can't be completed, instead of the route reporting Complete without it.
        // A row for the other faction's unit: passed at once, once told (it is no failure and no skipped stop)
        if (DungeonLeadKernel::RowAbsentForTeam(s.team, partyAlliance) && st.stepIndex < st.visited.size() &&
            !st.visited[st.stepIndex])
        {
            st.visited[st.stepIndex] = 1;
            DungeonLead::RecordEvent(botAI, "objective_absent", s.boss,
                                     DungeonLeadKernel::JsonLine()
                                         .Str("name", s.boss)
                                         .Num("step", uint32_t(st.stepIndex))
                                         .Num("entry", uint32_t(s.entry))
                                         .Num("spots", uint32_t(s.spawnSpots.size()))
                                         .Str("team", s.team == DungeonLeadKernel::TeamNoteKind::Alliance ? "alliance" : "horde")
                                         .Done());
        }
        if (!StepPassed(st, s, st.stepIndex, partyAlliance))
        {
            // A path anchor with a zone (near=) is walked from the zone only: a party that stands elsewhere
            // (the entrance after a wipe, a run started away from it) passes the row without a visit.
            if (!(s.IsPathAnchor() && s.hasNear))
                break;
            bool const latched = st.anchorLatch == st.stepIndex + 1;
            float const leaderDist = bot->GetExactDist(s.nearX, s.nearY, s.nearZ);
            if (DungeonLeadKernel::AnchorNeeded(true, leaderDist, s.nearR, latched))
            {
                st.anchorLatch = st.stepIndex + 1;
                break;
            }
            DungeonLead::RecordEventV2(botAI, "anchor_not_needed",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("name", s.boss)
                                           .Num("step", uint32_t(st.stepIndex))
                                           .Num("zone_dist", leaderDist)
                                           .Num("zone_r", s.nearR)
                                           .Done());
        }
        ++st.stepIndex;
    }
    // Skipped past steps (one already killed - e.g. a boss that died in a fight on its own step):
    // the new step starts from scratch, as AdvanceStep() would. Otherwise the pull counters of a
    // previous pack would carry over to it.
    if (st.stepIndex != stepBefore)
        DungeonLead::ResetStepState(st);

    if (st.stepIndex >= route->steps.size())
    {
        DungeonLead::FinishRoute(botAI, st, *route);
        return false;
    }

    DungeonRouteStep const& step = route->steps[st.stepIndex];

    // An authored jump (a path anchor with `drop=`): the party gathers at the take-off and goes down by
    // DungeonLead::TickJumpStep; once the leader is below, this step is done.
    if (step.hasDrop && DungeonLead::HandleJumpStep(botAI, st, step, /*arrived*/ false))
        return true;

    // Walking time on this step (AdvanceStepWalkClock): past StepWalkLimitSeconds it fails, so no
    // walk that keeps "making progress" in a circle holds the run forever. Walked steps only -
    // doors and use/talk steps have their own bounds (DoorWaitSeconds, EventWaitSeconds).
    if (step.NodeType() == DungeonRouteNodeType::Travel || step.NodeType() == DungeonRouteNodeType::Pull ||
        step.NodeType() == DungeonRouteNodeType::Boss)
    {
        uint32 const nowTs = getMSTime();
        if (st.walkStep != st.stepIndex)
        {
            st.walkStep = st.stepIndex;
            st.walkStepMs = 0;
        }
        else if (st.walkStepLastTs)
            st.walkStepMs = DungeonLeadKernel::AdvanceStepWalkClock(st.walkStepMs, getMSTimeDiff(st.walkStepLastTs, nowTs));
        st.walkStepLastTs = nowTs;
        if (st.walkStepMs >= sDungeonLeadConfig.dungeonLeadStepWalkLimitSeconds * IN_MILLISECONDS)
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': walked {} s without finishing it",
                     bot->GetName(), step.step, step.boss, st.walkStepMs / IN_MILLISECONDS);
            DungeonLead::RecordEvent(botAI, "step_walk_limit",
                                     step.boss + " walked_ms=" + std::to_string(st.walkStepMs));
            st.walkStepMs = 0;  // a retry round gets its own budget
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Navigation,
                                       DungeonFailureReason::ObjectiveTimeout, "step_walk_limit");
            return true;
        }
    }

    // The skip loop above only lets a mandatory-by-kind row through unwalkable (no resolved
    // position) - never an optional one, which it already skipped. Do NOT dispatch this to
    // WalkDoorStep/WalkUseStep/WalkTalkStep/the pack handling below: step.x/y/z are all 0.f
    // (HasPosition() is false), so there is nothing valid to path to or interact with. Route it
    // through the same objective-failure policy as any other mandatory objective that can't be
    // completed (DungeonLead::FailObjective: a few retry rounds, then the run stops as Partial).
    // Reuses stuckTs as the round timer, same as MoveRouteTo's own stuck detection - safe here
    // because this branch returns before MoveRouteTo (or anything else that reads/writes stuckTs
    // for this step) ever runs, and AdvanceStep()/ResetStepState() already clear it on every step
    // change or retry round, exactly the cadence a "round" needs.
    if (!step.IsWalkable() && step.IsMandatory())
    {
        if (st.stuckTs == 0)
            st.stuckTs = getMSTime();
        else if (GetMSTimeDiffToNow(st.stuckTs) >= sDungeonLeadConfig.dungeonLeadStuckSeconds * IN_MILLISECONDS)
        {
            DungeonLead::RecordEvent(botAI, "route_data_invalid", step.boss);
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Infrastructure,
                                       DungeonFailureReason::RouteDataInvalid, "unwalkable_no_position");
        }
        return true;
    }

    WorldPosition dest(bot->GetMapId(), step.x, step.y, step.z, 0.f);

    if (st.announcedStep != int32(st.stepIndex))
    {
        st.announcedStep = int32(st.stepIndex);
        st.arrivedTold = false;
        std::ostringstream headingOut;
        headingOut << "Dungeon lead: heading to " << step.boss << " (" << ToString(step.NodeType()) << ")";
        botAI->TellMasterNoFacing(headingOut);
        // the step names where the party holds its fight: the walk goes there, not to the unit
        if (step.hasStand)
            DungeonLead::RecordEventV2(botAI, "stand_spot",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("name", step.boss)
                                           .Num("step", uint32_t(st.stepIndex))
                                           .Num("entry", uint32_t(step.entry))
                                           .Num("x", step.standX)
                                           .Num("y", step.standY)
                                           .Num("z", step.standZ)
                                           .Num("row_dist", std::hypot(step.standX - step.x, step.standY - step.y))
                                           .Done());
    }

    if (step.NodeType() == DungeonRouteNodeType::Door)
        return WalkDoorStep(st, dest, step);
    if (step.kind == DungeonRouteKind::Use)
        return WalkUseStep(st, dest, step);
    if (step.kind == DungeonRouteKind::Talk)
        return WalkTalkStep(st, dest, step);

    // A row with several spawn points: stay on the point the walk is on while it has a living
    // creature; once it has none, go to the nearest point that has one, when the map has it loaded;
    // otherwise the walk visits the points nearest first (below).
    bool spawnLive = false;
    if (!step.spawnSpots.empty())
    {
        Map::CreatureBySpawnIdContainer& store = bot->GetMap()->GetCreatureBySpawnIdStore();
        std::vector<bool> spotLive(step.spawnSpots.size(), false);
        std::vector<float> spotDist(step.spawnSpots.size(), 0.f);
        for (uint32 i = 0; i < step.spawnSpots.size(); ++i)
        {
            auto const range = store.equal_range(step.spawnSpots[i].spawnId);
            spotLive[i] = std::any_of(range.first, range.second,
                                      [](auto const& kv) { return kv.second && kv.second->IsAlive(); });
            spawnLive = spawnLive || spotLive[i];
            spotDist[i] = bot->GetExactDist(step.spawnSpots[i].x, step.spawnSpots[i].y, step.spawnSpots[i].z);
        }
        size_t const chosen = DungeonLeadKernel::ChooseSpawnSpot(st.spotIndex, spotLive, spotDist);
        if (chosen != st.spotIndex)
        {
            st.spotIndex = uint8(chosen);
            st.arrivedTold = false;
            DungeonLead::RecordEventV2(botAI, "spawn_spot",
                          DungeonLeadKernel::JsonLine()
                              .Str("name", step.boss)
                              .Num("step", uint32_t(st.stepIndex))
                              .Num("spot", uint32_t(chosen))
                              .Num("spots", uint32_t(step.spawnSpots.size()))
                              .Str("how", "live")
                              .Done());
        }
    }
    if (st.spotIndex < step.spawnSpots.size())
        dest = WorldPosition(bot->GetMapId(), step.spawnSpots[st.spotIndex].x, step.spawnSpots[st.spotIndex].y,
                             step.spawnSpots[st.spotIndex].z, 0.f);

    // Pack nodes (pull/boss/interaction) advance only once their pack is Cleared (or Skipped
    // below) - never just because the tank reached the coordinate. Travel nodes have no pack.
    DungeonPack const pack = DungeonPacks::ForStep(*route, st.stepIndex, st.spotIndex);
    DungeonPackSighting sighting;
    if (pack.Exists())
    {
        sighting = DungeonLead::TrackPack(botAI, st, pack);
        if (sighting.firstAlive)
            dest = WorldPosition(sighting.firstAlive);  // prefer the live creature position
    }
    // A step with a stand spot walks to the spot, wherever the unit is: the fight is held there (the
    // party waits at it while the unit cannot be attacked, DungeonLeadKernel::StandHoldsParty).
    if (step.hasStand)
        dest = WorldPosition(bot->GetMapId(), step.standX, step.standY, step.standZ, 0.f);
    // the decision before the pull order sent the leader to another spot to pull from (DungeonPrePull.h)
    {
        // a walk to such a spot is not the walk to the row: its stuck clock starts again where the walk starts and
        // where it ends (else the route walk's clock runs over both and a later walk to the row ends as stuck)
        if (pack.Pulled() && DungeonPrePull::Live::BackWalkEdge(bot))
        {
            st.bestDist = 0.f;
            st.stuckTs = 0;
            st.stuckAttempts = 0;
            st.pullStopSince = 0;
        }
        float backX, backY, backZ;
        if (pack.Pulled() && DungeonPrePull::Live::BackSpot(bot, backX, backY, backZ))
            return MoveRouteTo(st, WorldPosition(bot->GetMapId(), backX, backY, backZ, 0.f), step);
    }
    if (st.packState == DungeonLeadKernel::PackState::Cleared && pack.Exists())
    {
        std::ostringstream out;
        out << "Dungeon lead: " << step.boss << " is down, moving on";
        botAI->TellMasterNoFacing(out);
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}' already dead, next", bot->GetName(), step.step, step.boss);
        DungeonLead::RecordEvent(botAI, "already_dead", step.boss);
        // Only remember a boss row's kill instance-wide; a cleared trash pack must not make a
        // later, still-live pack with the same entry look already dead too.
        if (step.entry && EntryKillMemoryEligible(step.kind, step.entry))
            sDungeonRouteMgr.MarkStepKilled(st.instanceId, step.entry);
        DungeonLead::AdvanceStep(st, /*confirmed*/ true);
        return true;
    }

    // An optional named mob that is not alive anywhere in this instance (a rare that did not spawn,
    // or one that died out of the party's sight): nothing to walk to or wait for. Instances load all
    // their grids, so the spawn store holds every creature the instance has.
    if (DungeonLeadKernel::SkipAbsentOptional(!step.IsMandatory(), !step.spawnSpots.empty(), spawnLive))
    {
        // Not a failure - there is nothing to fight: no failure round, not a skipped stop of the
        // route, only its own outcome.
        DungeonLead::RecordEvent(botAI, "objective_absent", step.boss,
                                 DungeonLeadKernel::JsonLine()
                                     .Str("name", step.boss)
                                     .Num("step", uint32_t(st.stepIndex))
                                     .Num("entry", uint32_t(step.entry))
                                     .Num("spots", uint32_t(step.spawnSpots.size()))
                                     .Done());
        if (DungeonRoute const* absentRoute = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr)
        {
            DungeonPack const absentPack = DungeonPacks::ForStep(*absentRoute, st.stepIndex, st.spotIndex);
            if (absentPack.Exists())
                DungeonLead::SetPackState(botAI, st, absentPack, DungeonLeadKernel::PackState::Skipped);
        }
        botAI->TellMasterNoFacing("Dungeon lead: " + step.boss + " is not here, moving on");
        DungeonLead::AdvanceStep(st, /*confirmed*/ false);
        return true;
    }

    // An event row whose NPC is in its event, started by someone else (a player picked the gossip option, the escort walks
    // and the waves come): the leader holds near it and the party defends it, and the walk goes on when the event is over
    // (its boss is dead, or the NPC is dead or gone) - the step is not given up on while it runs. An NPC nobody started
    // keeps the step's own bounds (below).
    if (step.kind == DungeonRouteKind::Event && pack.Exists() && sighting.observation.alive > 0)
        if (Creature* eventNpc = bot->FindNearestCreature(step.entry, 250.0f, /*alive*/ true))
        {
            switch (DungeonLead::TickEventHold(botAI, st, *route, step, eventNpc))
            {
                case DungeonLeadKernel::EventHold::Hold:
                    if (bot->GetExactDist(eventNpc) > DungeonLeadKernel::kEventFollowYd)
                        return MoveRouteTo(st, WorldPosition(eventNpc), step);
                    return true;
                case DungeonLeadKernel::EventHold::Done:
                    DungeonLead::AdvanceStep(st, /*confirmed*/ true);
                    return true;
                default:
                    break;
            }
        }

    float dist = bot->GetExactDist(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ());
    // a stand spot is reached closer than ArriveDistance: the party is held at it, away from the unit
    float const arriveDist = step.hasStand || step.hasDrop
                                 ? DungeonLeadKernel::StandArriveYd(sDungeonLeadConfig.dungeonLeadArriveDistance)
                                 : sDungeonLeadConfig.dungeonLeadArriveDistance;
    if (dist <= arriveDist)
    {
        if (!pack.Exists())
        {
            // An authored jump is not done by reaching it: the party goes down from here.
            if (step.hasDrop && DungeonLead::HandleJumpStep(botAI, st, step, /*arrived*/ true))
                return true;
            // A travel node is done once reached - there is nothing to fight or confirm.
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} passed step {} '{}'", bot->GetName(), step.step, step.boss);
            DungeonLead::RecordEvent(botAI, "travel_reached", step.boss);
            DungeonLead::AdvanceStep(st, /*confirmed*/ true);
            return true;
        }

        // Arriving next to a still-alive boss is NOT the same as completing this stop - a pull can
        // still evade, wipe, or just not happen this tick. Hold here (isUseful() already blocks
        // walking on while the group is in combat) and only advance once the "already_dead" branch
        // above confirms an actual kill on a later tick. The one exception: if nothing at all shows
        // up here (not even a corpse) after a while, there is nothing left to confirm a kill on, so
        // give up and move on rather than parking here forever.
        if (DungeonLeadKernel::NextSpawnSpot(sighting.observation.found, st.spotIndex, step.spawnSpots.size()))
        {
            ++st.spotIndex;
            st.arrivedTold = false;
            DungeonLead::RecordEventV2(botAI, "spawn_spot",
                          DungeonLeadKernel::JsonLine()
                              .Str("name", step.boss)
                              .Num("step", uint32_t(st.stepIndex))
                              .Num("spot", uint32_t(st.spotIndex))
                              .Num("spots", uint32_t(step.spawnSpots.size()))
                              .Str("how", "next")
                              .Done());
            return true;
        }
        // The leader holds at a stand spot with the row's unit alive: the hold is bounded, since nothing
        // else bounds it (the walk clock is for boss and pull rows, and a living unit exempts the step
        // from the stuck check below). Time at the spot with no pull under way counts; a fight starts
        // it over (DungeonLeadKernel::AdvanceStandIdle).
        if (pack.hasStand && sighting.observation.alive > 0)
        {
            uint32 const nowTs = getMSTime();
            st.standIdleMs = DungeonLeadKernel::AdvanceStandIdle(
                st.standIdleMs, st.standIdleLastTs ? getMSTimeDiff(st.standIdleLastTs, nowTs) : 0,
                DungeonLeadKernel::StandPullIdle(st.pullState));
            st.standIdleLastTs = nowTs;
            Creature const* unit = sighting.firstAlive;
            if (!st.standHoldTold)
            {
                st.standHoldTold = true;
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} holds at the stand spot of step {} '{}'",
                         bot->GetName(), step.step, step.boss);
                DungeonLead::RecordEventV2(botAI, "stand_hold_start",
                                           DungeonLeadKernel::JsonLine()
                                               .Str("name", step.boss)
                                               .Num("step", uint32_t(st.stepIndex))
                                               .Num("entry", uint32_t(step.entry))
                                               .Num("unit_dist", unit ? bot->GetExactDist(unit) : -1.f)
                                               .Bool("unit_los", unit && bot->IsWithinLOSInMap(unit))
                                               .Num("limit_ms", DungeonLeadKernel::kStandIdleMaxMs)
                                               .Done());
            }
            // a member of a formation walks when its leader does; a formation around a leader that stands still stands too
            Creature const* const leads = unit && unit->GetFormation() ? unit->GetFormation()->GetLeader() : nullptr;
            Creature const* const head = leads ? leads : unit;
            auto const stays = [](Creature const* c)
            {
                return DungeonLeadKernel::StandUnitStays(c->GetDefaultMovementType() == IDLE_MOTION_TYPE,
                                                         c->GetDefaultMovementType() == RANDOM_MOTION_TYPE,
                                                         c->GetWanderDistance(), c->isMoving());
            };
            bool const unitStill = unit && stays(unit) && stays(head) && !unit->IsInCombat();
            bool const unitInReach = unit && bot->GetDistance(unit) <= sDungeonLeadConfig.dungeonLeadPullRange &&
                                     bot->IsWithinLOSInMap(unit);
            uint32 const idleLimit = DungeonLeadKernel::StandIdleLimit(
                ClassifyRequirement(step.kind, step.entry) == DungeonObjectiveRequirement::Optional,
                unit && bot->IsValidAttackTarget(unit), unitStill, unitInReach);
            if (DungeonLeadKernel::StandIdleExpired(st.standIdleMs, idleLimit))
            {
                LOG_INFO("playerbots.dungeonlead",
                         "[DungeonLead] {} step {} '{}': {} s at the stand spot with nothing under way, giving up",
                         bot->GetName(), step.step, step.boss, st.standIdleMs / IN_MILLISECONDS);
                DungeonLead::RecordEventV2(botAI, "stand_hold_timeout",
                                           DungeonLeadKernel::JsonLine()
                                               .Str("name", step.boss)
                                               .Num("step", uint32_t(st.stepIndex))
                                               .Num("entry", uint32_t(step.entry))
                                               .Num("idle_ms", st.standIdleMs)
                                               .Num("limit_ms", idleLimit)
                                               .Str("pull_state", DungeonLeadKernel::ToString(st.pullState))
                                               .Bool("hold", st.standHold)
                                               .Num("unit_dist", unit ? bot->GetExactDist(unit) : -1.f)
                                               .Bool("unit_los", unit && bot->IsWithinLOSInMap(unit))
                                               .Done());
                DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::PullPlanning,
                                           DungeonFailureReason::ObjectiveTimeout, "stand_hold_timeout");
                return true;
            }
        }
        if (!st.arrivedTold)
        {
            st.arrivedTold = true;
            st.arrivedTs = getMSTime();
            std::ostringstream out;
            out << "Dungeon lead: reached " << step.boss;
            botAI->TellMasterNoFacing(out);
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} reached step {} '{}'", bot->GetName(), step.step, step.boss);
            DungeonLead::RecordEvent(botAI, "reached", step.boss);
        }
        // A live pull/boss pack is the pull controller's (bounded attempts and fights); this timeout
        // is for what it can't handle - an interaction it can't perform, or nothing there at all.
        else if (!(pack.Pulled() && sighting.observation.alive > 0) &&
                 GetMSTimeDiffToNow(st.arrivedTs) >= sDungeonLeadConfig.dungeonLeadStuckSeconds * IN_MILLISECONDS)
        {
            // A step whose target is found and stays alive - e.g. a friendly NPC that needs a
            // gossip interaction no route step performs - would otherwise never time out
            // (already_dead above only fires once the target dies). It gives up and reports Partial
            // within the same dungeonLeadStuckSeconds window as every other stuck case, instead of
            // occupying the session until something else notices.
            bool const stillAlive = sighting.observation.alive > 0;
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead] {} step {} '{}' - {}, giving up", bot->GetName(), step.step, step.boss,
                     stillAlive ? "target alive but not progressing (needs an interaction this module can't do)"
                                : "nothing at destination");
            DungeonLead::RecordEvent(botAI, stillAlive ? "stuck_alive" : "not_found", step.boss);
            if (!stillAlive && step.NodeType() == DungeonRouteNodeType::Boss)
            {
                // what the world says about a boss that is not there, for the record only
                uint32 spawnsTotal = 0, spawnsAlive = 0, spawnsCorpse = 0, respawnPending = 0;
                Map* map = bot->GetMap();
                time_t const now = GameTime::GetGameTime().count();
                for (uint32 spawnId : step.bossSpawnIds)
                {
                    auto const range = map->GetCreatureBySpawnIdStore().equal_range(spawnId);
                    for (auto it = range.first; it != range.second; ++it)
                    {
                        if (!it->second)
                            continue;
                        ++spawnsTotal;
                        if (it->second->IsAlive())
                            ++spawnsAlive;
                        else
                            ++spawnsCorpse;
                    }
                    if (map->GetCreatureRespawnTime(spawnId) > now)
                        ++respawnPending;
                }
                uint32 mask = 0;
                bool const haveMask = InstanceEncounterMask(bot, st, mask);
                DungeonLead::RecordEventV2(botAI, "boss_absent_diag",
                                           DungeonLeadKernel::JsonLine()
                                               .Str("name", step.boss)
                                               .Num("step", uint32_t(st.stepIndex))
                                               .Num("entry", uint32_t(step.entry))
                                               .Num("bit", int32_t(step.encounterBit))
                                               .Bool("done", haveMask && DungeonLeadKernel::EncounterDone(mask, step.encounterBit))
                                               .Num("spawn_ids", uint32_t(step.bossSpawnIds.size()))
                                               .Num("spawns_loaded", spawnsTotal)
                                               .Num("spawns_alive", spawnsAlive)
                                               .Num("spawns_corpse", spawnsCorpse)
                                               .Num("respawn_pending", respawnPending)
                                               .Done());
            }
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Navigation,
                                       DungeonFailureReason::ObjectiveTimeout, stillAlive ? "stuck_alive" : "not_found");
        }
        return true;
    }

    return MoveRouteTo(st, dest, step);
}

// A door step with its game object in the route data: done once the world shows that door open
// (seen from wherever the leader is); a closed one is waited for at the door by the interaction
// controller (DoorWaitSeconds, then the objective policy - a door is Required); no such object at
// the spot is progress only if the instance saved that spawn open (see below).
bool DungeonLeadNextAction::WalkDoorStep(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step)
{
    float const dist = bot->GetExactDist(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ());
    GameObject* door = nullptr;
    if (dist < kDoorSightRange)
        if (GameObject* go = bot->FindNearestGameObject(step.entry, kDoorSightRange))
            if (go->GetExactDist(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ()) < 10.0f)
                door = go;

    if (door && door->GetGoState() != GO_STATE_READY)
    {
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}' is open", bot->GetName(), step.step, step.boss);
        DungeonLead::RecordEvent(botAI, "door_open", step.boss + " entry=" + std::to_string(step.entry));
        DungeonLead::AdvanceStep(st, /*confirmed*/ true);
        return true;
    }
    if (dist > std::max(sDungeonLeadConfig.dungeonLeadArriveDistance, kDoorWaitDistance))
        return MoveRouteTo(st, dest, step);

    // No door at the spot is progress only if the instance saved that spawn open (a door
    // that despawns once opened); otherwise it is looked for again within EventWaitSeconds, then
    // the objective failure policy decides (a door is Required - retried, then the run is partial).
    if (!door)
    {
        InstanceScript* instance = bot->GetInstanceScript();
        bool const haveSpawn = step.doorSpawnId && instance;
        uint8 const stored = haveSpawn ? instance->GetStoredGameObjectState(step.doorSpawnId) : 3;
        bool const firstLook = st.eventWaitLastTs == 0;
        DungeonLeadKernel::MissingDoorStep const decision =
            DungeonLeadKernel::DecideMissingDoor(haveSpawn, stored, EventWaitExpired(st));
        std::string const detail = step.boss + " entry=" + std::to_string(step.entry) +
                                   " spawn=" + std::to_string(step.doorSpawnId) +
                                   " stored_state=" + std::to_string(stored);
        switch (decision)
        {
            case DungeonLeadKernel::MissingDoorStep::Satisfied:
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': gone, saved open - moving on",
                         bot->GetName(), step.step, step.boss);
                DungeonLead::RecordEvent(botAI, "door_open", detail + " reason=saved_open_despawned");
                DungeonLead::AdvanceStep(st, /*confirmed*/ true);
                break;
            case DungeonLeadKernel::MissingDoorStep::Wait:
                if (firstLook)
                {
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': no door here, waiting for it",
                             bot->GetName(), step.step, step.boss);
                    DungeonLead::RecordEvent(botAI, "door_not_found", detail);
                }
                break;
            case DungeonLeadKernel::MissingDoorStep::Fail:
                DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Navigation,
                                           DungeonFailureReason::ObjectiveTimeout, "door_not_found");
                break;
        }
        return true;
    }
    DungeonInteractionController::StartForDoor(botAI, st, door, "route");
    return true;
}

// Time a use/talk step has waited for its event - counted only while the route walk runs here
// (Travelling), so the fights an event brings don't use it up. True once EventWaitSeconds is spent.
bool DungeonLeadNextAction::EventWaitExpired(DungeonLeadState& st)
{
    uint32 const now = getMSTime();
    if (st.eventWaitLastTs)
    {
        uint32 const delta = getMSTimeDiff(st.eventWaitLastTs, now);
        // consecutive walk ticks (a talk step asks every 5 s); a longer gap was a fight or a recovery
        if (delta < DungeonLeadKernel::kEventWaitGapMs)
            st.eventWaitMs += delta;
    }
    st.eventWaitLastTs = now;
    return st.eventWaitMs >= sDungeonLeadConfig.dungeonLeadEventWaitSeconds * IN_MILLISECONDS;
}

namespace
{
    // The minimum real postcondition for a shipped "use" objective, verified against the world
    // DB/scripts (gameobject_template, event_scripts, instance scripts) - not guessed from the
    // route's note text. Issuing the cast/Use is no proof it worked; some use rows open/despawn a
    // DIFFERENT game object than the one used (the real "door" the mechanic exists for) - watch
    // that one, reusing the door controller's own GO_STATE_READY check
    // (DungeonInteractionController.cpp) rather than a second implementation of it. An entry with
    // no verified contract here confirms on dispatch.
    bool UseEffectConfirmed(Player* bot, uint32 entry, GameObject* usedObject)
    {
        switch (entry)
        {
            case 16398:  // Deadmines "Defias Cannon" -> blows GO_IRON_CLAD_DOOR (16397).
                         // instance_deadmines.cpp confirms the door despawns once set
                         // GO_STATE_ACTIVE, but only verified that check on map/GO (re)load, not
                         // the live moment the cannon fires - requiring the door to still be
                         // resolvable with a changed state is the safe reading: a momentarily
                         // unresolved door is "not confirmed yet" (keeps waiting), not an
                         // automatic success. The timed script sequence can take a few seconds,
                         // not instant.
            {
                GameObject* door = bot->FindNearestGameObject(16397, kDoorSightRange);
                return door && door->GetGoState() != GO_STATE_READY;
            }
            case 141070:  // ZF "Troll Cage" is itself a Door-type object (gameobject_template
                          // type=0 DOOR, not Goober/Chest) - confirm its own state. Unlike the
                          // Cannon case above, there is no DB evidence this one despawns when
                          // opened - a momentarily unresolved object is "not confirmed yet"
                          // (keeps waiting, same as the door controller's own targetFound
                          // semantics), not an automatic success.
                return usedObject && usedObject->GetGoState() != GO_STATE_READY;
            default:
                return true;
        }
    }

    // UseEffectConfirmed has a world check for this entry (not the dispatch floor) - the
    // only way to see a player use the object themselves.
    bool UseEffectObservable(uint32 entry)
    {
        return entry == 16398 || entry == 141070;
    }

    // Whether the player holds the channel that a ritual object asks of its users.
    bool ChannelsRitual(Player* user, GameObject* go)
    {
        Spell* const spell = user->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        uint32 const anim = go->GetGOInfo()->summoningRitual.animSpell;
        return spell && spell->GetSpellInfo()->Id == (anim ? anim : go->GetSpellId());
    }

    // Whether a use step's effect has happened. A row whose note says `confirm=state` (the
    // Nexus containment spheres) is confirmed only by the object it used having left its spawn
    // state; any other row by the entry's own check above.
    bool UseStepConfirmed(Player* bot, DungeonRouteStep const& step, GameObject* usedObject)
    {
        if (DungeonLeadKernel::UseConfirmsByState(step.note))
            return DungeonLeadKernel::UseStateConfirmed(usedObject != nullptr,
                                                        usedObject && usedObject->GetGoState() == GO_STATE_READY);
        return UseEffectConfirmed(bot, step.entry, usedObject);
    }

    // Same idea for "talk" objectives. Shadowfang Keep's two faction-exclusive prisoners both
    // unlock a door (a DIFFERENT object than the NPC); Zul'Farrak's Sergeant Bly turns hostile on
    // his own (no cross-object needed). Weegli Blastfuse's gossip starts a multi-step scripted
    // escort/cast sequence (zulfarrak.cpp) with no single DB/script-observable flag short of
    // waiting out the whole event - confirming activation is enough there, so it falls through
    // to the dispatch-confirms floor.
    bool TalkEffectConfirmed(Player* bot, uint32 entry, Creature* npc)
    {
        switch (entry)
        {
            case 3849:  // SFK "Deathstalker Adamant" (Horde)
            case 3850:  // SFK "Sorcerer Ashcrombe" (Alliance) - both unlock GO_COURTYARD_DOOR
                        // (18895, shadowfang_keep.h) - confirm the door itself; a momentarily
                        // unresolved door is "not confirmed yet", not an automatic success (same
                        // reasoning as the Cannon case above)
            {
                GameObject* door = bot->FindNearestGameObject(18895, kDoorSightRange);
                return door && door->GetGoState() != GO_STATE_READY;
            }
            case 7604:  // ZF "Sergeant Bly" - selecting his only gossip option
                        // ("That's it! ... settled on the battlefield!") turns him hostile to
                        // start the fight (zulfarrak.cpp) - confirm that flip directly. No live Bly any
                // more is the event done too: the fight is not walked (the route step is idle in
                // combat), so the flip is seldom seen and the crew, Bly included, may be dead by the
                // time the step runs again.
                return !npc || npc->IsHostileTo(bot);
            default:
                return true;
        }
    }

    // Whether TalkEffectConfirmed knows what the step's effect is for this entry: only then does an
    // NPC's death say nothing about it (the default confirms on dispatch, which is no evidence).
    bool TalkEffectVerified(uint32 entry)
    {
        return entry == 3849 || entry == 3850 || entry == 7604;
    }

    // A creature entry's faction against the leader - for an NPC that is not in the world (the
    // party killed it and its body is gone), where there is no creature to ask.
    bool TalkEntryHostileToUs(Player* bot, uint32 entry)
    {
        CreatureTemplate const* info = sObjectMgr->GetCreatureTemplate(entry);
        FactionTemplateEntry const* faction = info ? sFactionTemplateStore.LookupEntry(info->faction) : nullptr;
        return faction && WorldObject::GetFactionReactionTo(faction, bot) <= REP_HOSTILE;
    }

    // Where the party's kills of the step's NPC count as this step's NPC (its spawn spot).
    constexpr float kTalkKilledRadius = 30.0f;

    // The talk step's effect as the route data states it: every door row of the route that lists
    // the NPC as its opener (DungeonLeadKernel::DoorOpenedBy) is open in the world - its object in
    // the map's spawn store (any distance, as far as its grid is loaded) is not in GO_STATE_READY,
    // or the instance saved the spawn open (a door that despawns once opened). False without such a
    // door row, with a closed door and with a door that cannot be seen: the step then waits, bounded.
    bool RouteOpenerEffectDone(Player* bot, DungeonRoute const& route, uint32 npcEntry)
    {
        bool anyDoor = false;
        Map* map = bot->GetMap();
        InstanceScript* instance = bot->GetInstanceScript();
        for (DungeonRouteStep const& door : route.steps)
        {
            if (!door.IsDoorObject() || !door.doorSpawnId || !DungeonLeadKernel::DoorOpenedBy(door.note, npcEntry))
                continue;
            anyDoor = true;
            bool open = false;
            auto const spawns = map->GetGameObjectBySpawnIdStore().equal_range(door.doorSpawnId);
            for (auto it = spawns.first; it != spawns.second; ++it)
                open = open || it->second->GetGoState() != GO_STATE_READY;
            if (!open && spawns.first == spawns.second && instance)
                open = DungeonLeadKernel::DecideMissingDoor(true, instance->GetStoredGameObjectState(door.doorSpawnId),
                                                            false) == DungeonLeadKernel::MissingDoorStep::Satisfied;
            if (!open)
                return false;
        }
        return anyDoor;
    }
}

// "use" step: the leader goes to the object; if its lock takes a key, a party member holding it
// uses it (that's who could, in the client); otherwise the leader. Done once used.
bool DungeonLeadNextAction::WalkUseStep(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step)
{
    float const dist = bot->GetExactDist(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ());
    GameObject* go = nullptr;
    if (dist < kDoorSightRange)
        if (GameObject* found = bot->FindNearestGameObject(step.entry, kDoorSightRange))
            if (found->GetExactDist(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ()) < 10.0f)
                go = found;

    // The action was already issued for this step - don't re-resolve a key/user or
    // re-cast/re-Use every tick (that would be spam, not a retry); just ask the world whether the
    // real effect has happened yet, re-resolving targets fresh since a despawned object is part of
    // what some of these confirmations actually watch for.
    // An altar out of sight (a fight led the leader away) is judged by its channel as well: broken off, the leader walks back.
    GameObjectTemplate const* const used = st.interactionIssued ? sObjectMgr->GetGameObjectTemplate(step.entry) : nullptr;
    if (used && used->type == GAMEOBJECT_TYPE_SUMMONING_RITUAL)
    {
        uint32 const now = getMSTime();
        bool const channeling = go && ChannelsRitual(bot, go);
        if (channeling)
        {
            st.ritualSeenTs = now;
            st.ritualGoneTs = 0;
        }
        else if (!st.ritualGoneTs)
            st.ritualGoneTs = std::max<uint32>(now, 1);
        uint32 const held = st.ritualSeenTs ? getMSTimeDiff(st.useAttemptTs, st.ritualSeenTs) : 0;
        DungeonLeadKernel::RitualUseFacts f;
        f.channeling = channeling;
        f.started = st.ritualSeenTs != 0;
        f.fightSince = bot->IsInCombat() || (st.fightStartTs && int32(st.fightStartTs - st.useAttemptTs) >= 0);
        f.sinceUseMs = getMSTimeDiff(st.useAttemptTs, now);
        f.heldMs = held;
        f.goneMs = st.ritualGoneTs ? getMSTimeDiff(st.useAttemptTs, st.ritualGoneTs) : 0;
        f.attempts = st.useAttempts;
        switch (DungeonLeadKernel::DecideRitualUse(f))
        {
            case DungeonLeadKernel::RitualUse::Hold:
                break;
            case DungeonLeadKernel::RitualUse::Done:
                // No checkpoint: what the altar woke sleeps again after a wipe, so the party comes back
                // to the altar. The next step that is really done sets the checkpoint.
                DungeonLead::AdvanceStep(st, /*confirmed*/ false);
                break;
            case DungeonLeadKernel::RitualUse::Retry:
                DungeonLead::RecordEvent(botAI, "use_broken_off", step.boss + " held_ms=" + std::to_string(held) +
                                                                      " attempt=" + std::to_string(st.useAttempts));
                st.interactionIssued = false;
                // a walk back to the altar is judged on its own
                st.bestDist = 0.f;
                st.stuckTs = 0;
                st.stuckAttempts = 0;
                break;
            case DungeonLeadKernel::RitualUse::Fail:
                st.interactionIssued = false;
                DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                           DungeonFailureReason::ObjectiveTimeout, "use_ritual_broken_off");
                break;
        }
        return true;
    }
    if (st.interactionIssued)
    {
        if (UseStepConfirmed(bot, step, go))
        {
            st.interactionIssued = false;
            DungeonLead::AdvanceStep(st, /*confirmed*/ true);
            return true;
        }
        if (EventWaitExpired(st))
        {
            st.interactionIssued = false;
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                       DungeonFailureReason::ObjectiveTimeout, "use_effect_not_confirmed");
        }
        return true;
    }

    if (!go && dist > INTERACTION_DISTANCE)
        return MoveRouteTo(st, dest, step);
    if (!go)
    {
        DungeonLead::RecordEvent(botAI, "use_failed", step.boss + " not found");
        DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                   DungeonFailureReason::ObjectiveTimeout, "use_target_missing");
        return true;
    }

    // a key the lock needs, and who in the party has it; or a lock that opens by hand, which the
    // client opens by casting the matching "Opening" spell (a chest: that is what loots it)
    Player* user = bot;
    uint32 keyItem = 0;
    uint32 openSpell = 0;
    if (LockEntry const* lock = sLockStore.LookupEntry(go->GetGOInfo()->GetLockId()))
        for (uint8 i = 0; i < MAX_LOCK_CASE; ++i)
        {
            if (lock->Type[i] == LOCK_KEY_ITEM && lock->Index[i] && !keyItem)
                keyItem = lock->Index[i];
            else if (lock->Type[i] == LOCK_KEY_SKILL && lock->Skill[i] == 0 && !openSpell)
                openSpell = lock->Index[i] == LOCKTYPE_OPEN         ? 3365u   // Opening
                            : lock->Index[i] == LOCKTYPE_QUICK_OPEN ? 6247u   // Opening (quick)
                            : lock->Index[i] == LOCKTYPE_OPEN_KNEELING ? 6478u  // Opening (kneeling)
                                                                    : 0u;
        }
    if (keyItem)
    {
        // The key is used by a bot that has it; a key only a player holds is asked for and
        // the world watched for the player using it - the module never casts, uses or loots
        // through a player's character.
        user = nullptr;
        std::vector<Player*> players;
        std::vector<DungeonLeadKernel::KeyCandidate> candidates;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* m = ref->GetSource())
                {
                    DungeonLeadKernel::KeyCandidate c;
                    c.hasKey = m->HasItemCount(keyItem, 1);
                    c.alive = m->IsAlive();
                    c.sameMap = m->GetMap() == bot->GetMap();
                    c.botActor = DungeonLead::IsBotActor(m);
                    players.push_back(m);
                    candidates.push_back(c);
                }
        int index = -1;
        DungeonLeadKernel::KeyUse const keyUse = DungeonLeadKernel::ChooseKeyUser(candidates, index);
        if (keyUse == DungeonLeadKernel::KeyUse::BotUses)
            user = players[index];
        else if (keyUse == DungeonLeadKernel::KeyUse::PlayerMustUse)
        {
            if (UseEffectObservable(step.entry) && UseEffectConfirmed(bot, step.entry, go))
            {
                DungeonLead::RecordEvent(botAI, "use", step.boss + " entry=" + std::to_string(step.entry) +
                                                       " by=player key=" + std::to_string(keyItem));
                DungeonLead::AdvanceStep(st, /*confirmed*/ true);
                return true;
            }
            if (!st.interactionAskedPlayer)
            {
                st.interactionAskedPlayer = true;
                DungeonLead::RecordEvent(botAI, "use_needs_player",
                                         step.boss + " key=" + std::to_string(keyItem) +
                                             " observable=" + (UseEffectObservable(step.entry) ? "1" : "0"));
                botAI->TellMasterNoFacing("Dungeon lead: " + step.boss + " needs a key only a player has - " +
                                          "please use it");
            }
            if (EventWaitExpired(st))
                DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                           DungeonFailureReason::PlayerMissing, "use_needs_player");
            return true;
        }
        if (!user)
        {
            if (EventWaitExpired(st))
            {
                DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                           DungeonFailureReason::ObjectiveTimeout, "use_no_key");
                return true;
            }
            // Nobody has it: a corpse nearby that holds it (Zul'Farrak: the Executioner's Key) is
            // looted by the leader, as a player would - the bots' own looting may never pick it up.
            for (ObjectGuid const& guid : AI_VALUE(GuidVector, "nearest corpses"))
            {
                Creature* corpse = botAI->GetCreature(guid);
                if (!corpse || corpse->IsAlive())
                    continue;
                auto const it = std::find_if(corpse->loot.items.begin(), corpse->loot.items.end(),
                                             [&](LootItem const& li) { return li.itemid == keyItem && !li.is_looted; });
                if (it == corpse->loot.items.end())
                    continue;
                if (bot->GetDistance(corpse) > INTERACTION_DISTANCE)
                    return MoveRouteTo(st, WorldPosition(corpse), step);
                WorldPacket open(CMSG_LOOT, 8);
                open << corpse->GetGUID();
                bot->GetSession()->HandleLootOpcode(open);
                WorldPacket take(CMSG_AUTOSTORE_LOOT_ITEM, 1);
                take << uint8(it - corpse->loot.items.begin());
                bot->GetSession()->HandleAutostoreLootItemOpcode(take);
                WorldPacket release(CMSG_LOOT_RELEASE, 8);
                release << corpse->GetGUID();
                bot->GetSession()->HandleLootReleaseOpcode(release);
                DungeonLead::RecordEvent(botAI, "key_looted",
                                         std::to_string(keyItem) + " from=" + corpse->GetName() +
                                             " have=" + std::to_string(bot->HasItemCount(keyItem, 1)));
                return true;  // next tick: the key holder (if it worked) uses the object
            }
            if (!st.arrivedTold)
            {
                st.arrivedTold = true;
                DungeonLead::RecordEvent(botAI, "use_waiting", step.boss + " key=" + std::to_string(keyItem));
                botAI->TellMasterNoFacing("Dungeon lead: " + step.boss + " needs a key nobody here has - waiting");
            }
            return true;
        }
    }

    // A key whose item has its own spell (Deadmines: the gunpowder loads and fires the cannon) is
    // used by casting that spell on the object; anything else is a plain use.
    // Next to it, not into it (e.g. a cage it is to open). The key, if it had to be looted, is in
    // hand by now.
    // A chest is opened from where the world lets a player loot it - the object's own interaction
    // distance (a box around its model), which the distance above can miss by a yard or two.
    bool const chest = go->GetGoType() == GAMEOBJECT_TYPE_CHEST;
    bool const ritual = go->GetGoType() == GAMEOBJECT_TYPE_SUMMONING_RITUAL;
    // A retry is made from right at the chest.
    if (bot->GetDistance(go) > INTERACTION_DISTANCE - 1.0f ||
        (chest && user == bot &&
         DungeonLeadKernel::ChestApproachNeeded(go->IsWithinDistInMap(bot), st.useAttempts, bot->GetExactDist(go))))
        return MoveRouteTo(st, WorldPosition(go), step);
    if (!DungeonLead::MidJump(st, bot, getMSTime()))
        bot->StopMoving();
    // A `confirm=state` step: an object that is out of its spawn state already (used by a player, or
    // saved so and loaded again, which leaves it not selectable) is done; one that is not selectable
    // yet ignores a use without a word (a containment sphere before its boss is dead), so the step
    // waits for it, bounded by the event wait.
    switch (DungeonLeadKernel::DecideUseGate(DungeonLeadKernel::UseConfirmsByState(step.note),
                                             !go->HasGameObjectFlag(GO_FLAG_NOT_SELECTABLE),
                                             DungeonLeadKernel::UseStateConfirmed(true, go->GetGoState() == GO_STATE_READY)))
    {
        case DungeonLeadKernel::UseGate::AlreadyDone:
            DungeonLead::RecordEvent(botAI, "use", step.boss + " entry=" + std::to_string(step.entry) + " already done");
            DungeonLead::AdvanceStep(st, /*confirmed*/ true);
            return true;
        case DungeonLeadKernel::UseGate::WaitSelectable:
            if (!st.arrivedTold)
            {
                st.arrivedTold = true;
                DungeonLead::RecordEvent(botAI, "use_waiting", step.boss + " not selectable yet");
            }
            if (EventWaitExpired(st))
                DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                           DungeonFailureReason::ObjectiveTimeout, "use_not_selectable");
            return true;
        case DungeonLeadKernel::UseGate::Use:
            break;
    }
    // A second attempt comes after a real pause, not in the same breath as the first.
    if ((chest || ritual) && st.useAttempts && GetMSTimeDiffToNow(st.useAttemptTs) < DungeonLeadKernel::kChestRetryDelayMs)
        return true;

    SpellInfo const* keySpell = nullptr;
    if (keyItem)
        if (ItemTemplate const* proto = sObjectMgr->GetItemTemplate(keyItem))
            if (proto->Spells[0].SpellId > 0)
                keySpell = sSpellMgr->GetSpellInfo(proto->Spells[0].SpellId);
    SpellInfo const* opening = !keySpell && openSpell ? sSpellMgr->GetSpellInfo(openSpell) : nullptr;
    if (keySpell)
    {
        SpellCastTargets targets;
        targets.SetGOTarget(go);
        user->CastSpell(targets, keySpell, nullptr, TRIGGERED_FULL_MASK, user->GetItemByEntry(keyItem));
    }
    else if (opening)
    {
        SpellCastTargets targets;
        targets.SetGOTarget(go);
        user->CastSpell(targets, opening, nullptr, TRIGGERED_FULL_MASK);
    }
    else
        go->Use(user);

    // A chest: take what is in it, the way a client does (autostore each slot, release).
    int lootSlots = -1;  // -1: nothing was looted (not a chest, or no loot window opened)
    if (go->GetGoType() == GAMEOBJECT_TYPE_CHEST && user->GetLootGUID() == go->GetGUID())
    {
        lootSlots = int(go->loot.items.size());
        for (uint8 slot = 0; slot < go->loot.items.size(); ++slot)
        {
            WorldPacket take(CMSG_AUTOSTORE_LOOT_ITEM, 1);
            take << slot;
            user->GetSession()->HandleAutostoreLootItemOpcode(take);
        }
        WorldPacket release(CMSG_LOOT_RELEASE, 8);
        release << go->GetGUID();
        user->GetSession()->HandleLootReleaseOpcode(release);
    }
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} used {} (entry {}) via {}{}", bot->GetName(), go->GetName(),
             step.entry, user->GetName(), keySpell ? " (key spell)" : opening ? " (opening)" : "");
    ++st.useAttempts;
    st.useAttemptTs = getMSTime();
    std::string chestDetail;
    DungeonLeadKernel::ChestUse chestUse = DungeonLeadKernel::ChestUse::Done;
    if (chest)
    {
        // What the world says about the chest and the party now: whether it was opened, taken or is
        // gone, and whether a member holds something that was in it.
        DungeonLeadKernel::ChestState state = DungeonLeadKernel::ChestState::Unopened;
        if (!go->isSpawned())
            state = DungeonLeadKernel::ChestState::Gone;
        else if (go->getLootState() == GO_JUST_DEACTIVATED)
            state = DungeonLeadKernel::ChestState::Looted;
        else if (go->getLootState() == GO_ACTIVATED)
            state = go->loot.isLooted() ? DungeonLeadKernel::ChestState::Looted : DungeonLeadKernel::ChestState::Opened;
        bool held = false;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref && !held; ref = ref->next())
                if (Player* m = ref->GetSource(); m && m->IsInWorld() && m->GetMap() == bot->GetMap())
                    for (LootItem const& li : go->loot.items)
                        if (m->HasItemCount(li.itemid, 1))
                        {
                            held = true;
                            break;
                        }
        chestUse = DungeonLeadKernel::DecideChestUse(lootSlots >= 0, state, held, st.useAttempts);
        chestDetail = std::string(" loot_slots=") + std::to_string(lootSlots) + " attempt=" +
                      std::to_string(st.useAttempts) + " chest=" + DungeonLeadKernel::ToString(state) +
                      " held=" + std::to_string(held) + " dist_dm=" + std::to_string(int(bot->GetExactDist(go) * 10.0f)) +
                      " in_reach=" + std::to_string(go->IsWithinDistInMap(user)) + " verdict=" +
                      DungeonLeadKernel::ToString(chestUse);
    }
    DungeonLead::RecordEvent(botAI, "use", step.boss + " entry=" + std::to_string(step.entry) + " by=" + user->GetName() +
                                           (keyItem ? " key=" + std::to_string(keyItem) : "") +
                                           (opening ? " opening=" + std::to_string(openSpell) : "") + chestDetail);

    if (chest)
    {
        // The loot window either opened this same tick or it didn't (lootSlots stays -1): a
        // refusal is a failed attempt, not an effect still in progress. Before it is one for the
        // objective policy the chest and the party are looked at (DecideChestUse): a member may
        // hold the item already, and a chest not yet opened is tried again after a pause, from
        // closer (the approach above), a few times.
        switch (chestUse)
        {
            case DungeonLeadKernel::ChestUse::Done:
                DungeonLead::AdvanceStep(st, /*confirmed*/ true);
                break;
            case DungeonLeadKernel::ChestUse::Retry:
                // The next pass comes after kChestRetryDelayMs. The short walk up to the chest is
                // judged on its own, not against the progress of the first approach.
                st.bestDist = 0.f;
                st.stuckTs = 0;
                st.stuckAttempts = 0;
                break;
            case DungeonLeadKernel::ChestUse::Fail:
                DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                           DungeonFailureReason::ObjectiveTimeout, "use_not_looted");
                break;
        }
        return true;
    }

    // The channel is judged from the next look on (above).
    if (ritual)
    {
        st.ritualSeenTs = ChannelsRitual(user, go) ? st.useAttemptTs : 0;
        st.ritualGoneTs = 0;
        st.interactionIssued = true;
        return true;
    }

    // Everything else's real effect may take a moment (the Cannon's timed
    // script sequence is not instant) - confirm now if already observable (UseEffectConfirmed),
    // otherwise wait across ticks (st.interactionIssued, rechecked by the early branch above) up
    // to the existing active-time budget before giving up through the same bounded policy.
    if (UseStepConfirmed(bot, step, go))
        DungeonLead::AdvanceStep(st, /*confirmed*/ true);
    else
    {
        st.interactionIssued = true;
        EventWaitExpired(st);
    }
    return true;
}

// A hostile fighting `npc` or a non-hostile NPC within 30 yd of it (its crew), nearest first.
Unit* DungeonLeadNextAction::EventAttacker(Creature* npc)
{
    return DungeonLead::FindEventAttacker(botAI, npc);
}

Unit* DungeonLead::FindEventAttacker(PlayerbotAI* botAI, Creature* npc)
{
    Player* bot = botAI->GetBot();
    Unit* best = nullptr;
    for (ObjectGuid const& guid : botAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets")->Get())
    {
        Unit* a = botAI->GetUnit(guid);
        if (!a || !a->IsAlive() || !a->IsInCombat() || !bot->IsValidAttackTarget(a))
            continue;
        Unit* victim = a->GetVictim();
        Creature* defender = victim ? victim->ToCreature() : nullptr;
        if (!defender || defender->IsHostileTo(bot) || bot->IsValidAttackTarget(defender) ||
            defender->GetDistance(npc) > 30.0f)
            continue;
        if (!best || bot->GetDistance(a) < bot->GetDistance(best))
            best = a;
    }
    return best;
}

DungeonLeadKernel::EventHold DungeonLead::TickEventHold(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRoute const& route,
                                                        DungeonRouteStep const& step, Creature* npc)
{
    Player* bot = botAI->GetBot();
    uint32 const clock = getMSTime();
    uint32 const now = clock ? clock : 1;
    DungeonLeadKernel::EventHoldFacts facts;
    facts.npcAlive = npc && npc->IsAlive();
    Player* const master = botAI->GetMaster();
    facts.eligible = npc && DungeonLeadKernel::EventHoldEligible(
                                DungeonLeadKernel::SessionRequestedByPlayer(true, st.origin == DungeonLeadSessionOrigin::AutoCanary) &&
                                    master && master != bot && !DungeonLead::IsBotActor(master),
                                st.testMode, !st.campaignId.empty(), step.hasStand, npc->IsHostileTo(bot),
                                bot->IsValidAttackTarget(npc));
    if (facts.npcAlive && facts.eligible)
    {
        facts.moving = npc->isMoving();
        MovementGeneratorType const motion = npc->GetMotionMaster()->GetCurrentMovementGeneratorType();
        facts.scripted = motion == WAYPOINT_MOTION_TYPE || motion == ESCORT_MOTION_TYPE;
        facts.npcInCombat = npc->IsInCombat();
        facts.addsNear = FindEventAttacker(botAI, npc) != nullptr;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref && !facts.partyFightsNear; ref = ref->next())
            {
                Player* member = ref->GetSource();
                if (member && member->IsAlive() && member->GetMap() == npc->GetMap() &&
                    member->GetExactDist(npc) <= DungeonLeadKernel::kEventNearYd &&
                    DungeonPartyState::MemberFightsEnemy(bot, member))
                    facts.partyFightsNear = true;
            }
    }
    // The event's boss is the script-spawned row that follows the NPC's (no position of its own): once it was seen
    // alive, its death ends the event.
    for (size_t i = st.stepIndex + 1; i < route.steps.size() && i <= size_t(st.stepIndex) + 2; ++i)
    {
        DungeonRouteStep const& next = route.steps[i];
        if ((next.kind == DungeonRouteKind::Event || next.kind == DungeonRouteKind::Boss) && next.entry && !next.HasPosition())
        {
            facts.bossKnown = true;
            facts.bossAlive = bot->FindNearestCreature(next.entry, 250.0f, /*alive*/ true) != nullptr;
            break;
        }
    }
    bool const wasStarted = st.eventHold.stepSet && st.eventHold.step == st.stepIndex && st.eventHold.started;
    DungeonLeadKernel::EventHold const hold = DungeonLeadKernel::StepEventHold(st.eventHold, uint32_t(st.stepIndex), facts, now);
    auto const record = [&](char const* what)
    {
        DungeonLead::RecordEventV2(botAI, "event_hold",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("what", what)
                                       .Str("name", step.boss)
                                       .Num("step", uint32_t(st.stepIndex))
                                       .Num("entry", uint32_t(step.entry))
                                       .Bool("moving", facts.moving)
                                       .Bool("scripted", facts.scripted)
                                       .Bool("npc_in_combat", facts.npcInCombat)
                                       .Bool("adds", facts.addsNear)
                                       .Bool("party_fights", facts.partyFightsNear)
                                       .Bool("boss_known", facts.bossKnown)
                                       .Bool("boss_alive", facts.bossAlive)
                                       .Bool("npc_alive", facts.npcAlive)
                                       .Num("held_ms", st.eventHold.started ? getMSTimeDiff(st.eventHold.startTs, now) : 0u)
                                       .Done());
    };
    if (hold == DungeonLeadKernel::EventHold::Hold)
    {
        if (!wasStarted)
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': the event is under way, holding near it",
                     bot->GetName(), step.step, step.boss);
            record("start");
            botAI->TellMasterNoFacing("Dungeon lead: " + step.boss + " is in its event - we hold here and defend it");
        }
        // the hold is its own bound: the stall watch leaves it alone, and the step's walk and stuck clocks start over
        st.eventHoldEndTold = false;
        st.eventWaitLastTs = now;
        st.bestDist = 0.f;
        st.stuckTs = 0;
        st.stuckAttempts = 0;
        st.arrivedTs = now;
    }
    else if (wasStarted)
    {
        // a pass that ended it (or let the step's own bounds decide): said once
        if (!st.eventHoldEndTold)
        {
            st.eventHoldEndTold = true;
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': the event is over for the walk ({})",
                     bot->GetName(), step.step, step.boss, DungeonLeadKernel::ToString(hold));
            record(DungeonLeadKernel::ToString(hold));
        }
    }
    return hold;
}

// A talk step whose NPC is not alive (DungeonLeadKernel::DecideTalkTargetGone): a corpse there, or
// a kill the party remembers, settles the step at once - skipped when the talk was never the
// party's, done when its effect is in the world, failed when it cannot happen any more - and only
// an NPC that is merely not there (or due to respawn within the wait left) is waited for, bounded
// by the event wait, with an event when the wait starts.
bool DungeonLeadNextAction::WalkTalkTargetGone(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step)
{
    bool const expired = EventWaitExpired(st);
    Creature* corpse = bot->FindNearestCreature(step.entry, 250.0f, /*alive*/ false);
    DungeonLeadKernel::TalkTargetFacts facts;
    facts.knownDead = corpse || sDungeonRouteMgr.KilledNear(st.instanceId, step.entry, step.x, step.y, step.z, kTalkKilledRadius);
    // What the talk is for, as the route data states it (the door it opens): done also for an NPC
    // that walked off or despawned with its event, not only for a dead one.
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    facts.effectDone = route && RouteOpenerEffectDone(bot, *route, step.entry);
    // The time the leader has stood at the NPC's spot without finding it - the wait for an NPC that
    // is not there is counted from there, not from the walk to it.
    {
        uint32 const now = getMSTime();
        // an NPC that was seen and is not there any more is looked for where it stood: the step's spot
        // can be a staircase and a hundred yards from it
        bool const looking = DungeonLeadKernel::TalkLooksHere(
            bot->GetExactDist(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ()), st.talkSeen,
            st.talkSeen ? bot->GetExactDist(st.talkSeenX, st.talkSeenY, st.talkSeenZ) : 0.0f);
        if (looking)
        {
            uint32 const delta = st.talkGoneLastTs ? getMSTimeDiff(st.talkGoneLastTs, now) : 0;
            if (delta < DungeonLeadKernel::kEventWaitGapMs)
                st.talkGoneAtSpotMs += delta;
            st.talkGoneLastTs = now;
        }
        else
            st.talkGoneLastTs = 0;
        facts.msMissingAtSpot = st.talkGoneAtSpotMs;
    }
    if (facts.knownDead)
    {
        facts.effectDone = facts.effectDone || (TalkEffectVerified(step.entry) && TalkEffectConfirmed(bot, step.entry, nullptr));
        facts.hostileToUs = corpse ? corpse->IsHostileTo(bot) : TalkEntryHostileToUs(bot, step.entry);
        if (corpse && corpse->GetRespawnTime() > GameTime::GetGameTime().count())
            facts.respawnInMs = int64_t(corpse->GetRespawnTime() - GameTime::GetGameTime().count()) * 1000;
        uint32 const waitMs = sDungeonLeadConfig.dungeonLeadEventWaitSeconds * IN_MILLISECONDS;
        facts.waitLeftMs = st.eventWaitMs < waitMs ? waitMs - st.eventWaitMs : 0;
    }
    DungeonLeadKernel::TalkTargetGone const gone = DungeonLeadKernel::DecideTalkTargetGone(facts);
    auto const report = [&](char const* event, char const* outcome)
    {
        DungeonLead::RecordEvent(botAI, event, step.boss,
                                 DungeonLeadKernel::JsonLine()
                                     .Str("name", step.boss)
                                     .Num("step", uint32_t(st.stepIndex))
                                     .Num("entry", uint32_t(step.entry))
                                     .Str("why", DungeonLeadKernel::ToString(gone))
                                     .Str("outcome", outcome)
                                     .Bool("corpse", corpse != nullptr)
                                     .Bool("hostile", facts.hostileToUs)
                                     .Num("respawn_in_s", facts.respawnInMs < 0 ? int64_t(-1) : facts.respawnInMs / 1000)
                                     .Num("wait_left_s", uint32_t(facts.waitLeftMs / IN_MILLISECONDS))
                                     .Num("at_spot_s", uint32_t(facts.msMissingAtSpot / IN_MILLISECONDS))
                                     .Done());
    };

    switch (gone)
    {
        case DungeonLeadKernel::TalkTargetGone::NotOurs:
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': dead and hostile to us, not ours to talk to",
                     bot->GetName(), step.step, step.boss);
            report("talk_not_ours", "skipped");
            DungeonLead::AdvanceStep(st, /*confirmed*/ false);
            return true;
        case DungeonLeadKernel::TalkTargetGone::EffectDone:
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': {}, and what the talk is for is done",
                     bot->GetName(), step.step, step.boss, facts.knownDead ? "dead" : "gone");
            report(facts.knownDead ? "talk_target_dead" : "talk_target_missing", "done");
            DungeonLead::AdvanceStep(st, /*confirmed*/ true);
            return true;
        case DungeonLeadKernel::TalkTargetGone::Dead:
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': dead and not coming back",
                     bot->GetName(), step.step, step.boss);
            report("talk_target_dead", "failed");
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                       DungeonFailureReason::ObjectiveTimeout, "talk_target_dead");
            return true;
        case DungeonLeadKernel::TalkTargetGone::Lost:
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': not there for {} ms at its spot",
                     bot->GetName(), step.step, step.boss, facts.msMissingAtSpot);
            report("talk_target_missing", "failed");
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                       DungeonFailureReason::ObjectiveTimeout, "talk_target_missing");
            return true;
        case DungeonLeadKernel::TalkTargetGone::WaitRespawn:
        case DungeonLeadKernel::TalkTargetGone::Missing:
            break;
    }

    // Waiting: for a respawn that is due, or for an NPC that is not known dead (an event may still
    // bring it). Said once when the wait starts.
    if (!st.talkGoneTold)
    {
        st.talkGoneTold = true;
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': not here, waiting for it ({})", bot->GetName(),
                 step.step, step.boss, DungeonLeadKernel::ToString(gone));
        report(gone == DungeonLeadKernel::TalkTargetGone::WaitRespawn ? "talk_target_dead" : "talk_target_missing",
               "waiting");
    }
    if (expired)
        DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                   DungeonFailureReason::ObjectiveTimeout, "talk_target_missing");
    else if (st.talkSeen)
    {
        WorldPosition const where(bot->GetMapId(), st.talkSeenX, st.talkSeenY, st.talkSeenZ, 0.f);
        if (bot->GetExactDist(st.talkSeenX, st.talkSeenY, st.talkSeenZ) > INTERACTION_DISTANCE)
            return MoveRouteTo(st, where, step);
    }
    else if (bot->GetExactDist(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ()) > INTERACTION_DISTANCE)
        return MoveRouteTo(st, dest, step);
    return true;
}

// "talk" step: the leader goes to the NPC (wherever it walked to) and talks to it the way a client
// does (gossip hello, then the first option). An NPC whose event isn't ready offers no option yet:
// keep asking until it does - fights in between are the event running - bounded by
// EventWaitSeconds.
bool DungeonLeadNextAction::WalkTalkStep(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step)
{
    Creature* npc = bot->FindNearestCreature(step.entry, 250.0f, /*alive*/ true);

    // The gossip option was already selected for this step - don't re-resolve the wait/
    // stillness/retry cycle or re-select it every tick; ask the world whether the real effect has
    // happened yet. Checked before the !npc/IsHostileTo branches below: a confirmation target may
    // legitimately not need npc at all (the SFK door cases), and Bly's own confirmation is him
    // BECOMING hostile, which the existing IsHostileTo branch further down would otherwise read
    // as "not ours to talk to" and misclassify as skipped.
    if (st.interactionIssued)
    {
        if (TalkEffectConfirmed(bot, step.entry, npc))
        {
            st.interactionIssued = false;
            DungeonLead::AdvanceStep(st, /*confirmed*/ true);
            return true;
        }
        if (EventWaitExpired(st))
        {
            st.interactionIssued = false;
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                       DungeonFailureReason::ObjectiveTimeout, "talk_effect_not_confirmed");
        }
        return true;
    }

    if (!npc)
        return WalkTalkTargetGone(st, dest, step);
    st.talkSeen = true;
    st.talkSeenX = npc->GetPositionX();
    st.talkSeenY = npc->GetPositionY();
    st.talkSeenZ = npc->GetPositionZ();
    // Faction-specific NPCs (SFK's prisoners: Adamant for the Horde, Ashcrombe for the Alliance) -
    // the route lists both; the one hostile to the leader isn't ours to talk to.
    if (npc->IsHostileTo(bot))
    {
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} step {} '{}': hostile to us, not ours to talk to",
                 bot->GetName(), step.step, step.boss);
        DungeonLead::RecordEvent(botAI, "talk_not_ours", step.boss);
        DungeonLead::AdvanceStep(st, /*confirmed*/ false);
        return true;
    }
    // The event may already be running and the NPC (or its crew) fighting it - e.g. waves coming
    // at the crew the moment a cage opens. A player helps; a bot party waiting to talk would watch.
    // Attack whatever is fighting the NPC or a friendly NPC near it.
    if (Unit* attacker = EventAttacker(npc))
    {
        if (Group* group = bot->GetGroup())
            group->SetTargetIcon(RtiTargetValue::skullIndex, bot->GetGUID(), attacker->GetGUID());
        botAI->DoSpecificAction("attack rti target", Event(), /*silent*/ true);
        DungeonLead::RecordEvent(botAI, "event_assist", step.boss + " attacker=" + attacker->GetName());
        return true;
    }
    if (bot->GetDistance(npc) > INTERACTION_DISTANCE)
        return MoveRouteTo(st, WorldPosition(npc), step);

    // Never talk to an NPC on the move: gossip pauses it for Creature.MovingStopTimeForPlayer
    // (3 min), so asking it every few seconds on its way can stop an escort from ever arriving.
    // Only once it has stood still for a while.
    uint32 const nowMs = getMSTime();
    if (!st.talkNpcStillSince || std::hypot(npc->GetPositionX() - st.talkNpcX, npc->GetPositionY() - st.talkNpcY) > 1.0f ||
        npc->isMoving())
    {
        st.talkNpcX = npc->GetPositionX();
        st.talkNpcY = npc->GetPositionY();
        st.talkNpcStillSince = nowMs;
        // A moving/restarting NPC resets the stillness grace, but must not reset - or
        // silently ignore - the interaction's own active-time budget. A legitimately moving event
        // is honored up to that budget, then fails like any other stuck talk objective.
        if (EventWaitExpired(st))
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                       DungeonFailureReason::ObjectiveTimeout, "talk_target_moving");
        return true;
    }
    if (getMSTimeDiff(st.talkNpcStillSince, nowMs) < kTalkStillMs)
    {
        if (EventWaitExpired(st))
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                       DungeonFailureReason::ObjectiveTimeout, "talk_target_moving");
        return true;
    }

    if (st.talkTriedTs && GetMSTimeDiffToNow(st.talkTriedTs) < 5000)
        return true;
    st.talkTriedTs = getMSTime();

    if (!DungeonLead::MidJump(st, bot, getMSTime()))
        bot->StopMoving();
    bot->SetFacingToObject(npc);
    WorldPacket hello(CMSG_GOSSIP_HELLO);
    hello << npc->GetGUID();
    bot->GetSession()->HandleGossipHelloOpcode(hello);

    GossipMenu& menu = bot->PlayerTalkClass->GetGossipMenu();
    if (menu.Empty() || menu.GetSenderGUID() != npc->GetGUID())
    {
        // what the NPC is doing while we wait - an event that never offers the option has to be
        // traceable (where it stands, whether it offers gossip at all)
        if (!st.arrivedTold || GetMSTimeDiffToNow(st.arrivedTs) >= 30000)
        {
            st.arrivedTold = true;
            st.arrivedTs = getMSTime();
            DungeonLead::RecordEvent(botAI, "talk_waiting",
                                     step.boss + " npc=(" + std::to_string(int(npc->GetPositionX())) + "," +
                                         std::to_string(int(npc->GetPositionY())) + "," +
                                         std::to_string(int(npc->GetPositionZ())) + ") dist=" +
                                         std::to_string(int(bot->GetDistance(npc))) + " gossip_flag=" +
                                         std::to_string(npc->HasNpcFlag(UNIT_NPC_FLAG_GOSSIP)) + " faction=" +
                                         std::to_string(npc->GetFaction()) + " moving=" +
                                         std::to_string(npc->isMoving()) + " waited_ms=" +
                                         std::to_string(st.eventWaitMs));
        }
        bot->PlayerTalkClass->SendCloseGossip();
        // the event this NPC waits on may have a creature standing idle (ChooseEventCreature)
        if (DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr)
        {
            std::vector<Creature*> found;
            std::vector<DungeonLeadKernel::EventCreatureCandidate> candidates;
            for (DungeonRouteStep const& r : route->steps)
            {
                if (r.kind != DungeonRouteKind::Event || !r.entry)
                    continue;
                Creature* c = bot->FindNearestCreature(r.entry, 150.0f, /*alive*/ true);
                if (!c)
                    continue;
                DungeonLeadKernel::EventCreatureCandidate e;
                e.routeEventEntry = true;
                e.alive = c->IsAlive();
                e.attackable = bot->IsValidAttackTarget(c);
                e.distToNpc = c->GetDistance(npc);
                e.distToLeader = bot->GetDistance(c);
                found.push_back(c);
                candidates.push_back(e);
            }
            int const pick = DungeonLeadKernel::ChooseEventCreature(candidates);
            if (pick >= 0)
            {
                Creature* target = found[size_t(pick)];
                if (Group* group = bot->GetGroup())
                    group->SetTargetIcon(RtiTargetValue::skullIndex, bot->GetGUID(), target->GetGUID());
                botAI->DoSpecificAction("attack rti target", Event(), /*silent*/ true);
                DungeonLead::RecordEvent(botAI, "event_assist",
                                         step.boss + " idle_event_creature=" + target->GetName() + " dist_npc=" +
                                             std::to_string(int(candidates[size_t(pick)].distToNpc)));
                return true;
            }
        }
        if (EventWaitExpired(st))
            DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Encounter,
                                       DungeonFailureReason::ObjectiveTimeout, "talk_not_available");
        return true;
    }

    WorldPacket select(CMSG_GOSSIP_SELECT_OPTION);
    select << npc->GetGUID() << uint32(menu.GetMenuId()) << uint32(0);
    bot->GetSession()->HandleGossipSelectOptionOpcode(select);
    bot->PlayerTalkClass->SendCloseGossip();
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} talked to {} (menu {})", bot->GetName(), npc->GetName(),
             menu.GetMenuId());
    DungeonLead::RecordEvent(botAI, "talk", step.boss + " menu=" + std::to_string(menu.GetMenuId()));

    // Confirm now if the effect is already observable, otherwise wait across ticks
    // (st.interactionIssued, rechecked by the early branch above) up to the existing active-time
    // budget. An entry with no verified contract (TalkEffectConfirmed's default) confirms right
    // here on dispatch.
    if (TalkEffectConfirmed(bot, step.entry, npc))
        DungeonLead::AdvanceStep(st, /*confirmed*/ true);
    else
    {
        st.interactionIssued = true;
        EventWaitExpired(st);
    }
    return true;
}

// Same approach as NewRpgBaseAction::MoveFarTo (mmap route to the true destination, walk to the
// furthest reachable waypoint, cone-sample when blocked) — but a bot that makes no progress skips
// the stop instead of teleporting to it: teleporting the tank away from its group is worse than
// missing an optional boss.
// MovementAction::MoveTo(..., exact_waypoint) hands only the end point to MovePoint, which paths
// again on its own and falls back to a straight two-point spline when that fails - the path
// checked here would not be the path walked. The accepted points are sent as they are instead;
// recovery's walk-back moves the same way.
bool DungeonLeadNextAction::MoveAlongPath(Movement::PointsArray points, float pathLength)
{
    if (points.size() < 2)
        return false;
    G3D::Vector3 const whole = points.back();
    if (!IsMovingAllowed() || IsDuplicateMove(whole.x, whole.y, whole.z) ||
        IsWaitingForLastMove(MovementPriority::MOVEMENT_NORMAL))
        return false;
    if (DungeonPullController::WayStopHolds(botAI, points, pathLength))
        return true;
    if (points.size() < 2)
        return false;
    G3D::Vector3 const end = points.back();
    if (bot->IsSitState())
        bot->SetStandState(UNIT_STAND_STATE_STAND);
    bot->GetMotionMaster()->MoveSplinePath(&points);
    float delay = IN_MILLISECONDS * MoveDelay(pathLength);
    delay = std::min(std::max(0.0f, delay), float(sPlayerbotAIConfig.MaxWaitForMove));
    AI_VALUE(LastMovement&, "last movement")
        .Set(bot->GetMapId(), end.x, end.y, end.z, bot->GetOrientation(), delay, MovementPriority::MOVEMENT_NORMAL);
    return true;
}

namespace
{
    // A landing below a ledge seen from a unit on it: out at head height to the point above the
    // landing, then straight down. One ray from the head to a landing far below cuts through the
    // ledge the unit stands on. Static M2 doodads of the map (roots, vines, trees, loose rocks)
    // do not count - a falling body goes past them, as units walking off such ledges do; the
    // map's buildings and rock (WMO models and terrain) do, and so does every game object
    // (gates and portcullises are M2 game objects and are not in the navmesh). Used for the
    // leader's landing and for a member following it.
    // Which ray is blocked, for the refusal's telemetry: "" (none), "out" or "down".
    char const* DropSightBlocked(Unit* unit, float toX, float toY, float toZ)
    {
        Map* const map = unit->GetMap();
        float const headZ = unit->GetPositionZ() + 1.5f;
        // the ignore flag applies to the static map models; with GOBJECT_M2 in the checks the
        // game objects are checked with nothing ignored
        auto const checks = LineOfSightChecks(LINEOFSIGHT_CHECK_VMAP | LINEOFSIGHT_CHECK_GOBJECT_ALL);
        if (!map->isInLineOfSight(unit->GetPositionX(), unit->GetPositionY(), headZ, toX, toY, headZ,
                                  unit->GetPhaseMask(), checks, VMAP::ModelIgnoreFlags::M2))
            return "out";
        if (!map->isInLineOfSight(toX, toY, headZ, toX, toY, toZ + 1.5f, unit->GetPhaseMask(), checks,
                                  VMAP::ModelIgnoreFlags::M2))
            return "down";
        return "";
    }

    bool DropLandingInSight(Unit* unit, float toX, float toY, float toZ)
    {
        return !*DropSightBlocked(unit, toX, toY, toZ);
    }

    // Lowest health of the living party members, in percent (100 without a group).
    uint8 PartyMinHealthPct(Player* bot)
    {
        uint8 lowest = uint8(bot->GetHealthPct());
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* m = ref->GetSource(); m && m->IsAlive() && m->IsInMap(bot))
                    lowest = std::min<uint8>(lowest, uint8(m->GetHealthPct()));
        return lowest;
    }

    // Whether anyone in the party takes fall damage: a real player, also one whose character a
    // bot AI plays (its client still reports the fall).
    bool PartyHasFallDamage(Player* bot)
    {
        if (!DungeonLead::IsBotActor(bot))
            return true;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* m = ref->GetSource(); m && !DungeonLead::IsBotActor(m))
                    return true;
        return false;
    }

    constexpr float kDropJumpSpeedXY = 8.0f;
    constexpr float kDropJumpSpeedZ = 4.0f;

    bool AirPath(Unit const* unit, PathGenerator const& path, float tx, float ty, float tz)
    {
        return DungeonLead::PathHangsInAir(unit, path.GetPathType(), path.GetPath().size(), path.GetActualEndPosition(),
                                           tx, ty, tz);
    }
}

bool DungeonLead::MapHasJumpRoute(Unit const* unit)
{
    Map const* map = unit ? unit->GetMap() : nullptr;
    if (!map || !map->IsDungeon())
        return false;
    for (DungeonRoute const* route : sDungeonRouteMgr.GetByMap(map->GetId(), uint32(map->GetDifficulty())))
        if (route && route->JumpStep())
            return true;
    return false;
}

bool DungeonLead::PathHangsInAir(Unit const* walker, uint32 pathType, size_t pointCount, G3D::Vector3 const& end,
                                 float tx, float ty, float tz)
{
    using namespace DungeonLeadKernel;
    float const sx = walker->GetPositionX(), sy = walker->GetPositionY(), sz = walker->GetPositionZ();
    float const endToDest = std::sqrt((end.x - tx) * (end.x - tx) + (end.y - ty) * (end.y - ty) +
                                      (end.z - tz) * (end.z - tz));
    float const len = std::sqrt((tx - sx) * (tx - sx) + (ty - sy) * (ty - sy) + (tz - sz) * (tz - sz));
    if (!PathIsStraightToDest(pathType & PATHFIND_INCOMPLETE, pointCount, endToDest, len))
        return false;
    // only a dungeon whose route has an authored jump is judged: every other one walks its lines as before
    if (!AirRuleApplies(MapHasJumpRoute(walker)))
        return false;
    int run = 0, longest = 0;
    for (float d = kAirProbeStepYd; d <= std::min(len, kAirProbeLenYd); d += kAirProbeStepYd)
    {
        float const t = d / len;
        float const px = sx + (tx - sx) * t, py = sy + (ty - sy) * t, pz = sz + (tz - sz) * t;
        // the floor at or below the point: none at all is rock, which a line may run through
        float const floorZ = walker->GetMapHeight(px, py, pz, true, kAirSearchYd);
        bool const air = AirSample(floorZ > INVALID_HEIGHT + 1.0f, pz - floorZ);
        run = air ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    return LineHangsInAir(longest);
}

bool DungeonLeadNextAction::TryStartDrop(DungeonLeadState& st, WorldPosition const& dest)
{
    using namespace DungeonLeadKernel;
    // A leader on its way is left alone unless the walk keeps making no progress.
    uint32 const msWithoutProgress = st.stuckTs ? GetMSTimeDiffToNow(st.stuckTs) : 0;
    if (st.dropJumping || (bot->isMoving() && msWithoutProgress < kDropNoProgressMs))
        return false;
    float const dx = dest.GetPositionX(), dy = dest.GetPositionY(), dz = dest.GetPositionZ();
    float const ex = bot->GetPositionX(), ey = bot->GetPositionY(), ez = bot->GetPositionZ();
    DropFacts f;
    f.endGap = dest.GetExactDist(ex, ey, ez);
    f.edgeAboveObjective = ez - dz;
    if (f.endGap < kDropMinEndGap || f.edgeAboveObjective < kDropMinHeight)
        return false;  // cheap checks first: no path search for an objective that is not below
    uint32 const now = getMSTime();
    if (st.dropProbeTs && getMSTimeDiff(st.dropProbeTs, now) < kDropProbeEveryMs)
        return false;
    st.dropProbeTs = now;

    PathGenerator path(bot);
    path.CalculatePath(dx, dy, dz);
    PathType const pathType = path.GetPathType();
    G3D::Vector3 const end = path.GetActualEndPosition();
    f.pathEndsShort = DropPathEndsShort(pathType & PATHFIND_NOPATH, pathType & PATHFIND_INCOMPLETE,
                                        bot->GetExactDist2d(end.x, end.y), msWithoutProgress) ||
                      AirPath(bot, path, dx, dy, dz);  // the mesh ends here, whatever the path's end says
    if (!f.pathEndsShort)
        return false;
    f.attemptsOnStep = st.dropAttempts;
    f.partyMinHealthPct = PartyMinHealthPct(bot);
    f.fallDamageInParty = PartyHasFallDamage(bot);

    // Ledge probe: on 12 bearings, the objective's first and then outwards to behind the leader,
    // the first point within kDropMaxHorizontal where the floor (or deep water) lies a drop below.
    // A candidate is judged on the cheap facts first; path searches only for one that passes them,
    // for at most kDropMaxPathProbes per probe; when they run out, the next probe starts further
    // round, so steps nearby cannot hide a ledge behind them. The first candidate that may drop
    // wins; otherwise the refusal that got furthest is reported.
    DropFacts chosen = f;
    char const* chosenBlocked = "unchecked";
    DropVerdict v = DecideDrop(f);  // out of attempts / party hurt need no landing
    float lx = 0.f, ly = 0.f, lz = 0.f;
    if (v != DropVerdict::OutOfAttempts && v != DropVerdict::PartyHurt)
    {
        float const base = std::atan2(dy - ey, dx - ex);
        int pathProbes = 0;
        bool found = false;
        bool outOfProbes = false;
        int bearingOutOfProbes = 0;
        for (int i = 0; i < 12 && !found; ++i)
        {
            int const k = (i + st.dropProbeOffset) % 12;
            float const angle = base + ((k % 2) ? 1.f : -1.f) * float((k + 1) / 2) * float(M_PI) / 6.f;
            float const hx = std::cos(angle), hy = std::sin(angle);
            for (float s : {1.5f, 3.0f, 4.5f, 6.0f})
            {
                float const px = ex + hx * s, py = ey + hy * s;
                float const floorZ = bot->GetMapHeight(px, py, ez + 1.0f);
                if (floorZ <= INVALID_HEIGHT || ez - floorZ < kDropMinHeight)
                    continue;  // no floor, or still the ledge itself
                DropFacts c = f;
                char const* blocked = "unchecked";  // sight is checked only when the cheap facts allow a drop
                c.landingFound = true;
                c.horizontal = s;
                float landZ = floorZ;
                float const waterZ = bot->GetMapWaterOrGroundLevel(px, py, floorZ + 1.0f);
                c.landingInWater = waterZ > floorZ + 0.5f && DropWaterIsDeep(waterZ - floorZ, f.fallDamageInParty);
                if (c.landingInWater)
                    landZ = waterZ;  // jump onto the surface; the paths start there too
                c.fallHeight = ez - floorZ;  // shallow water does not soften the fall
                if (c.landingInWater)
                    c.fallHeight = ez - waterZ;
                // the cheap facts, with the path facts assumed fine
                DropFacts cheap = c;
                cheap.landingInSight = cheap.landingOnMesh = cheap.belowComplete = true;
                cheap.connectedBack = false;
                cheap.gain = kDropMinGain;
                DropVerdict cv = DecideDrop(cheap);
                if (cv == DropVerdict::Drop)
                {
                    blocked = DropSightBlocked(bot, px, py, landZ);
                    c.landingInSight = !*blocked;
                    if (c.landingInSight && pathProbes < kDropMaxPathProbes)
                    {
                        ++pathProbes;
                        PathGenerator below(bot);
                        below.CalculatePath(px, py, landZ, dx, dy, dz, false);
                        PathType const bt = below.GetPathType();
                        c.landingOnMesh = !(bt & (PATHFIND_FARFROMPOLY_START | PATHFIND_NOPATH));
                        G3D::Vector3 const be = below.GetActualEndPosition();
                        float const belowGap = dest.GetExactDist(be.x, be.y, be.z);
                        c.belowComplete = !(bt & PATHFIND_INCOMPLETE) || belowGap <= kDropBelowArrive;
                        c.gain = f.endGap - belowGap;
                        PathGenerator back(bot);
                        back.CalculatePath(px, py, landZ, ex, ey, ez, false);
                        PathType const kt = back.GetPathType();
                        G3D::Vector3 const ke = back.GetActualEndPosition();
                        float const kx = ke.x - ex, ky = ke.y - ey;
                        c.connectedBack = !DropFloorsSeparate(kt & PATHFIND_NOPATH, kt & PATHFIND_INCOMPLETE,
                                                              std::sqrt(kx * kx + ky * ky), ez - ke.z);
                        cv = DecideDrop(c);
                    }
                    else if (!c.landingInSight)
                        cv = DropVerdict::NotInSight;
                    else
                    {
                        outOfProbes = true;
                        bearingOutOfProbes = k;
                        break;  // out of path searches for this probe: the bearing is not judged
                    }
                }
                if (PreferDropCandidate(v, cv))
                {
                    v = cv;
                    chosen = c;
                    chosenBlocked = blocked;
                    lx = px;
                    ly = py;
                    lz = landZ;
                }
                found = cv == DropVerdict::Drop;
                if (cv == DropVerdict::Connected)
                    continue;  // a step down the leader can walk: a deeper floor may lie further out
                break;  // the nearest floor below the edge on this bearing
            }
        }
        st.dropProbeOffset = NextDropProbeOffset(found, outOfProbes, bearingOutOfProbes);
    }
    f = chosen;

    if (v == DropVerdict::NotNeeded)
        return false;
    auto facts = [&](JsonLine j) {
        return j.Str("verdict", ToString(v))
            .Num("fall", f.fallHeight)
            .Bool("water", f.landingInWater)
            .Bool("fall_damage", f.fallDamageInParty)
            .Num("horizontal", f.horizontal)
            .Num("gain", f.gain)
            .Num("end_gap", f.endGap)
            .Bool("in_sight", f.landingInSight)
            .Str("sight_blocked", chosenBlocked)
            .Bool("on_mesh", f.landingOnMesh)
            .Bool("below_complete", f.belowComplete)
            .Bool("connected", f.connectedBack)
            .Num("party_min_health", uint32_t(f.partyMinHealthPct))
            .Num("attempt", uint32_t(f.attemptsOnStep))
            .Num("to_x", lx)
            .Num("to_y", ly)
            .Num("to_z", lz)
            .Done();
    };
    if (v != DropVerdict::Drop)
    {
        if (st.dropLastRefused != uint8(v))
        {
            st.dropLastRefused = uint8(v);
            DungeonLead::RecordEventV2(botAI, "drop", facts(JsonLine().Str("phase", "refused")));
        }
        return false;
    }

    ++st.dropAttempts;
    st.dropJumping = true;
    st.dropJumpTs = getMSTime();
    st.dropFromX = ex;
    st.dropFromY = ey;
    st.dropFromZ = ez;
    st.dropToX = lx;
    st.dropToY = ly;
    st.dropToZ = lz;
    st.stuckTs = getMSTime();
    st.stuckAttempts = 0;
    DungeonLead::RecordEventV2(botAI, "drop", facts(JsonLine().Str("phase", "jump").Str("who", "leader")));
    bot->GetMotionMaster()->MoveJump(lx, ly, lz, kDropJumpSpeedXY, kDropJumpSpeedZ);
    return true;
}

namespace
{
    // The leader's jump is over: landed (the members may follow, the walk measures progress afresh
    // and the landing becomes the last good spot - never the ledge it left) or given up.
    void EndDrop(PlayerbotAI* botAI, DungeonLeadState& st, bool landed)
    {
        Player* bot = botAI->GetBot();
        uint32 const ms = GetMSTimeDiffToNow(st.dropJumpTs);
        st.dropJumping = false;
        st.meshEndTs = 0;
        if (landed)
        {
            st.dropDoneTs = getMSTime();
            st.dropMembersSent.clear();
            st.bestDist = 0.f;
            st.lastGoodSet = true;
            st.lastGoodX = bot->GetPositionX();
            st.lastGoodY = bot->GetPositionY();
            st.lastGoodZ = bot->GetPositionZ();
        }
        DungeonLead::RecordEventV2(botAI, "drop",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("phase", landed ? "landed" : "gave_up")
                                       .Str("who", "leader")
                                       .Num("ms", ms)
                                       .Num("z", bot->GetPositionZ())
                                       .Num("to_z", st.dropToZ)
                                       .Done());
    }

    bool DropLanded(Player* bot, DungeonLeadState const& st)
    {
        return !bot->isMoving() && std::fabs(bot->GetPositionZ() - st.dropToZ) <= DungeonLeadKernel::kDropLandedZ;
    }
}

bool DungeonLeadNextAction::AdvanceDrop(DungeonLeadState& st)
{
    if (!st.dropJumping)
        return false;
    st.stuckTs = getMSTime();  // a drop in flight is not being stuck
    st.stuckAttempts = 0;
    bool const landed = DropLanded(bot, st);
    if (!landed && GetMSTimeDiffToNow(st.dropJumpTs) < DungeonLeadKernel::kDropJumpMaxMs)
        return true;
    EndDrop(botAI, st, landed);
    return false;
}

bool DungeonLead::PlayerHoldNow(DungeonLeadState const& st, DungeonPartySnapshot const& party)
{
    bool const requestedByPlayer =
        DungeonLeadKernel::SessionRequestedByPlayer(true, st.origin == DungeonLeadSessionOrigin::AutoCanary);
    uint32 const now = getMSTime();
    return DungeonLeadKernel::HoldForDeadPlayer(requestedByPlayer, party.facts, DungeonPartyState::Policy(),
                                                DungeonLeadKernel::PlayerAbsentMs(st.recovery, now), st.playerHold);
}

void DungeonLead::HoldForPlayer(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party)
{
    Player* bot = botAI->GetBot();
    uint32 const now = getMSTime();
    bool const hold = DungeonLead::PlayerHoldNow(st, party);
    std::string who;
    for (size_t i = 0; i < party.facts.members.size(); ++i)
        if (party.facts.members[i].isMaster)
            if (Player* m = party.Member(int(i)))
                who = m->GetName();

    if (hold && !st.playerHold)
    {
        st.playerHold = true;
        st.playerHoldSince = now ? now : 1;
        st.playerHoldTold = false;
        RecordEventV2(botAI, "player_hold",
                      DungeonLeadKernel::JsonLine()
                          .Str("detail", "the player is dead within the leash - holding")
                          .Str("phase", "start")
                          .Str("who", who)
                          .Num("distance", party.facts.master.distance)
                          .Num("absent_ms", DungeonLeadKernel::PlayerAbsentMs(st.recovery, now))
                          .Str("state", DungeonLeadKernel::ToString(st.state))
                          .Bool("in_combat", bot->IsInCombat())
                          .Done());
    }
    else if (!hold && st.playerHold)
    {
        RecordEventV2(botAI, "player_hold",
                      DungeonLeadKernel::JsonLine()
                          .Str("detail", "the hold ended")
                          .Str("phase", "end")
                          .Str("who", who)
                          .Num("ms", getMSTimeDiff(st.playerHoldSince, now))
                          .Bool("player_alive", party.facts.master.alive)
                          .Str("state", DungeonLeadKernel::ToString(st.state))
                          .Done());
        st.playerHold = false;
        st.playerHoldSince = 0;
        st.playerHoldTold = false;
    }
    if (!st.playerHold)
        return;

    // Standing where it is: a walk that follow started towards the corpse is stopped (a fight that
    // is running, and a jump in the air, are left alone).
    if (DungeonLeadKernel::HoldStopsLeader(true, bot->IsInCombat(), bot->isMoving(), DungeonLead::MidJump(st, bot, getMSTime())))
        bot->StopMoving();

    // Said in party chat, to the real players of the group only (SayToParty reaches no one else): once
    // per hold, and not again within a minute of the last time.
    if (DungeonLeadKernel::TellPlayerHold(st.playerHoldTold, st.playerHoldTellTs ? getMSTimeDiff(st.playerHoldTellTs, now) : 0,
                                          st.playerHoldTellTs != 0) &&
        !botAI->GetRealPlayersInGroup().empty())
    {
        st.playerHoldTold = true;
        st.playerHoldTellTs = now ? now : 1;
        botAI->SayToParty("Dungeon lead: waiting for " + (who.empty() ? std::string("you") : who) +
                          " to get back up - holding here");
    }
}

void DungeonLead::FollowDrop(PlayerbotAI* botAI, DungeonLeadState& st)
{
    using DungeonLeadKernel::JsonLine;
    Player* bot = botAI->GetBot();
    // The landing is also seen from here: the walk may not run right after it (a fight, a step
    // the leader reached in the air).
    if (st.dropJumping && (DropLanded(bot, st) || GetMSTimeDiffToNow(st.dropJumpTs) >= DungeonLeadKernel::kDropJumpMaxMs))
        EndDrop(botAI, st, DropLanded(bot, st));
    if (!st.dropDoneTs)
        return;
    Group* group = bot->GetGroup();
    if (!group)
        return;
    // A member's jump that has not brought it down in time (its own movement can cut a long jump
    // short, and a bot has no gravity to finish it) ends with the member put on the landing.
    for (auto& [guid, jumpTs] : st.dropMembersSent)
    {
        if (!jumpTs || GetMSTimeDiffToNow(jumpTs) < DungeonLeadKernel::kDropJumpMaxMs)
            continue;
        jumpTs = 0;
        Player* m = ObjectAccessor::FindPlayer(guid);
        if (!m || !m->IsAlive() || !m->IsInMap(bot) || m->isMoving())
            continue;
        float const ground = m->GetMapHeight(m->GetPositionX(), m->GetPositionY(), m->GetPositionZ());
        bool const inAir = ground <= INVALID_HEIGHT || m->GetPositionZ() - ground > DungeonLeadKernel::kDropLandedZ;
        if (!inAir || std::fabs(m->GetPositionZ() - st.dropToZ) <= DungeonLeadKernel::kDropLandedZ)
            continue;
        RecordEventV2(botAI, "drop",
                      JsonLine()
                          .Str("phase", "placed")
                          .Str("who", m->GetName())
                          .Num("z", m->GetPositionZ())
                          .Num("to_z", st.dropToZ)
                          .Done());
        m->NearTeleportTo(st.dropToX, st.dropToY, st.dropToZ, m->GetOrientation());
    }
    uint32 const since = GetMSTimeDiffToNow(st.dropDoneTs);
    if (since > DungeonLeadKernel::kDropMemberWindowMs + DungeonLeadKernel::kDropJumpMaxMs)
    {
        st.dropDoneTs = 0;
        return;
    }
    if (since > DungeonLeadKernel::kDropMemberWindowMs)
        return;  // no new jumps; the last ones may still need placing
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || m == bot || !m->IsAlive() || !m->IsInMap(bot) || !DungeonLead::IsBotActor(m))
            continue;
        if (std::any_of(st.dropMembersSent.begin(), st.dropMembersSent.end(),
                        [&](auto const& sent) { return sent.first == m->GetGUID(); }))
            continue;
        float const above = m->GetPositionZ() - st.dropToZ;
        float const toEdge = m->GetExactDist2d(st.dropFromX, st.dropFromY);
        float const level = m->GetPositionZ() - st.dropFromZ;
        if (!DungeonLeadKernel::MemberFollowsDrop(since, above, toEdge, level))
            continue;
        if (!DropLandingInSight(m, st.dropToX, st.dropToY, st.dropToZ))
            continue;
        st.dropMembersSent.emplace_back(m->GetGUID(), getMSTime());
        RecordEventV2(botAI, "drop",
                      JsonLine()
                          .Str("phase", "jump")
                          .Str("who", m->GetName())
                          .Num("fall", above)
                          .Num("to_edge", toEdge)
                          .Done());
        m->GetMotionMaster()->MoveJump(st.dropToX, st.dropToY, st.dropToZ, kDropJumpSpeedXY, kDropJumpSpeedZ);
    }
}

namespace
{
    // The route's authored jump when the session stands on it: the step the walk is on, with its landing.
    DungeonRouteStep const* CurrentJumpStep(DungeonLeadState const& st)
    {
        DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        if (!route || st.stepIndex >= route->steps.size() || !route->steps[st.stepIndex].hasDrop)
            return nullptr;
        return &route->steps[st.stepIndex];
    }

    bool JumpSentIn(DungeonLeadState const& st, ObjectGuid guid)
    {
        return std::any_of(st.jumpSent.begin(), st.jumpSent.end(), [&](auto const& e) { return e.first == guid; });
    }

    // What the jump events share: the step, where the member is, and what it is about to do.
    DungeonLeadKernel::JsonLine JumpLine(DungeonLeadState const& st, DungeonRouteStep const& step, char const* phase)
    {
        return DungeonLeadKernel::JsonLine()
            .Str("phase", phase)
            .Str("name", step.boss)
            .Num("step", uint32_t(st.stepIndex))
            .Num("to_x", step.dropX)
            .Num("to_y", step.dropY)
            .Num("to_z", step.dropZ);
    }

    void SendDown(PlayerbotAI* leaderAI, DungeonLeadState& st, DungeonRouteStep const& step, Player* m, uint32 now)
    {
        st.jumpSent.emplace_back(m->GetGUID(), now ? now : 1);
        DungeonLead::PublishJumpFlight(m, now ? now : 1, step.dropZ);  // the bot's multipliers allow nothing in the air
        st.jumpLastTs = now ? now : 1;
        st.jumpLastGuid = m->GetGUID();
        st.jumpTurnTs = 0;
        DungeonLead::RecordEventV2(leaderAI, "jump",
                                   JumpLine(st, step, "jump")
                                       .Str("who", m->GetName())
                                       .Bool("leader", m == leaderAI->GetBot())
                                       .Num("z", m->GetPositionZ())
                                       .Num("fall", m->GetPositionZ() - step.dropZ)
                                       .Done());
        m->StopMoving();
        m->GetMotionMaster()->Clear();  // no follow is left underneath the jump
        m->GetMotionMaster()->MoveJump(step.dropX, step.dropY, step.dropZ, DungeonLeadKernel::kJumpSpeedXY,
                                       DungeonLeadKernel::kJumpSpeedZ);
    }
}

bool DungeonLead::JumpInFlight(DungeonLeadState const& st, Player const* m, uint32 now)
{
    for (auto const& sent : st.jumpSent)
        if (sent.first == m->GetGUID() && sent.second &&
            getMSTimeDiff(sent.second, now) < DungeonLeadKernel::kJumpFlightMaxMs + DungeonLeadKernel::kJumpFlightMarginMs)
            return true;
    return false;
}

bool DungeonLead::MidJump(DungeonLeadState const& st, Player const* m, uint32 now)
{
    return st.dropJumping || JumpAirborne(st, m, now);
}

bool DungeonLead::JumpAirborne(DungeonLeadState const& st, Player const* m, uint32 now)
{
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    DungeonRouteStep const* jump = route ? route->JumpStep() : nullptr;
    if (!jump || !m)
        return false;
    for (auto const& sent : st.jumpSent)  // every entry, as JumpInFlight: a member can be sent again after a wipe
        if (sent.first == m->GetGUID() && sent.second &&
            DungeonLeadKernel::JumpAirborne(true, getMSTimeDiff(sent.second, now), m->GetPositionZ(), jump->dropZ))
            return true;
    return false;
}

bool DungeonLead::HandleJumpStep(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRouteStep const& step, bool arrived)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    uint32 const now = getMSTime();
    bool const leaderBelow = BelowDrop(bot->GetPositionZ(), step.dropZ);
    if (JumpStepFinished(st.jumpPhase, leaderBelow))
    {
        // down: the step is done (also for a leader that was revived or brought below, with no jump of its own)
        RecordEventV2(botAI, "jump", JumpLine(st, step, "finished").Str("how", ToString(st.jumpPhase)).Num("z", bot->GetPositionZ()).Done());
        RecordEvent(botAI, "travel_reached", step.boss);
        // the landing is the last good spot, never the ledge the leader left (as after a staged drop)
        st.lastGoodSet = true;
        st.lastGoodX = bot->GetPositionX();
        st.lastGoodY = bot->GetPositionY();
        st.lastGoodZ = bot->GetPositionZ();
        AdvanceStep(st, /*confirmed*/ true);
        return true;
    }
    if (st.jumpPhase == JumpPhase::Done && !leaderBelow)
    {
        // the order ran its course and the leader is still up (it was not at the edge in its turn): a few more
        // tries, then the objective policy - never an endless loop at the edge
        RecordEventV2(botAI, "jump", JumpLine(st, step, "not_down").Num("attempt", uint32_t(st.dropAttempts)).Done());
        ++st.dropAttempts;
        st.ResetJump();
        if (st.dropAttempts >= kDropMaxAttemptsPerStep)
        {
            FailObjective(botAI, st, step, DungeonFailureDomain::Navigation, DungeonFailureReason::ObjectiveTimeout,
                          "jump_not_down");
            return true;
        }
    }
    if (!leaderBelow && (st.jumpPhase == JumpPhase::Gather || st.jumpPhase == JumpPhase::Jumping) && !bot->IsInCombat() &&
        !DungeonLead::JumpInFlight(st, bot, now) &&
        !AtJumpEdge(bot->GetExactDist2d(step.x, step.y), bot->GetPositionZ() - step.z))
    {
        // pulled away from the edge by a fight (or put off it): out of combat, the leader walks back to the edge -
        // the walk arrives closer than ArriveDistance, which is the edge's own radius. The step's walk limit
        // (StepWalkLimitSeconds) runs while it walks: it is the bound of a leader that keeps being pulled away.
        return false;
    }
    if (leaderBelow || st.jumpPhase != JumpPhase::None)
    {
        // the order runs (TickJumpStep): no walk, and no clock of the walk runs out meanwhile
        st.walkStepMs = 0;
        st.stuckTs = now;
        st.stuckAttempts = 0;
        st.meshEndTs = 0;
        return true;
    }
    if (!arrived)
        return false;
    st.jumpPhase = JumpPhase::Gather;
    st.jumpPhaseTs = now ? now : 1;
    st.jumpTold = false;
    st.jumpPlayerFirst = false;
    st.jumpSent.clear();
    st.walkStepMs = 0;
    RecordEventV2(botAI, "jump",
                  JumpLine(st, step, "gather")
                      .Num("x", bot->GetPositionX())
                      .Num("y", bot->GetPositionY())
                      .Num("z", bot->GetPositionZ())
                      .Done());
    return true;
}

void DungeonLead::TickJumpStep(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    DungeonRouteStep const* jump = CurrentJumpStep(st);
    if (!jump && st.jumpPhase != JumpPhase::None)
        st.ResetJump();
    if (!jump || !group)
        return;
    uint32 const now = getMSTime();
    // Nothing new starts while the session is paused, held for its player, or its player is gone (dead, offline, left
    // the party): jumps in the air go on, and the gather's clock stands still
    bool const masterGone = MasterUnavailable(party.facts);
    bool startHeld = JumpStartHeld(st.paused, st.playerHold, masterGone);
    // A real player who has gone down before the party gathered starts the jump: the leader and the bots go
    // to the edge and follow him (the player's absence is not a wait for him here)
    if (!startHeld && st.jumpPhase == JumpPhase::None && !BelowDrop(bot->GetPositionZ(), jump->dropZ))
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* m = ref->GetSource(); m && m->IsInWorld() && m->IsInMap(bot) && !DungeonLead::IsBotActor(m) &&
                                              m->IsAlive() && BelowDrop(m->GetPositionZ(), jump->dropZ))
            {
                st.jumpPhase = JumpPhase::Gather;
                st.jumpPhaseTs = now ? now : 1;
                st.jumpSent.clear();
                RecordEventV2(botAI, "jump", JumpLine(st, *jump, "gather").Str("why", "player_first").Done());
                break;
            }
    // The leader has landed: the landing is the last good spot from now on, not the ledge it left (at the surface the
    // leader counts as off the ground, the bed being 12 yards below, and the recovery's put-back would take it up
    // there). Before the step is finished - nothing between the landing and then can use the old spot.
    if ((st.jumpPhase == JumpPhase::Jumping || st.jumpPhase == JumpPhase::Done) && bot->IsAlive() &&
        JumpLanded(bot->GetPositionZ(), jump->dropZ))
    {
        st.lastGoodSet = true;
        st.lastGoodX = jump->dropX;
        st.lastGoodY = jump->dropY;
        st.lastGoodZ = jump->dropZ;
    }
    if (st.jumpPhase == JumpPhase::None || st.jumpPhase == JumpPhase::Done)
        return;
    float const tx = jump->x, ty = jump->y, tz = jump->z, lz = jump->dropZ;

    // who is in the party, as the gather and the order see them
    struct Seen
    {
        Player* p;
        bool bot;
        float flat;
        float above;  // over the take-off
        bool below;
    };
    std::vector<Seen> seen;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !m->IsInMap(bot))
            continue;
        seen.push_back({m, DungeonLead::IsBotActor(m), m->GetExactDist2d(tx, ty), m->GetPositionZ() - tz,
                        BelowDrop(m->GetPositionZ(), lz)});
    }

    // a master who lies dead below the drop is not waited for: the way to him is the jump
    bool masterDeadBelow = false;
    for (Seen const& s : seen)
        if (!s.bot && st.masterGuid && s.p->GetGUID() == st.masterGuid && !s.p->IsAlive() && s.below)
            masterDeadBelow = true;
    startHeld = JumpStartHeld(st.paused, st.playerHold, masterGone, masterDeadBelow);

    if (st.jumpPhase == JumpPhase::Gather)
    {
        JumpGatherFacts f;
        bool player = false;
        for (Seen const& s : seen)
        {
            if (!s.bot)
            {
                player = true;
                if (s.p->IsAlive() && (s.below || PlayerHasJumped(s.p->GetPositionZ(), s.flat, tz)))
                    f.playerJumped = true;
            }
            if (s.below)
                continue;  // already down: not waited for
            if (!s.p->IsAlive())
            {
                ++f.deadAbove;
                continue;
            }
            if (s.p->IsInCombat())
                f.anyInCombat = true;
            if (DungeonPartyState::IsEatingOrDrinking(s.p))
                f.anyEating = true;
            f.minHealthPct = std::min<uint8_t>(f.minHealthPct, uint8_t(s.p->GetHealthPct()));
            if (s.bot && !AtJumpEdge(s.flat, s.above))
                ++f.botsNotAtEdge;
            if (!s.bot && s.flat > kJumpPlayerNearYd)
                ++f.playersAway;
        }
        f.leaderAtEdge = AtJumpEdge(bot->GetExactDist2d(tx, ty), bot->GetPositionZ() - tz);
        // the wait counts from the leader's return to the edge (after a long fight it would end at once), and not
        // while the session is paused, held for its player, or its player is gone. No bound of its own besides: the
        // walk back to the edge has the step's walk limit, the wait at the edge kJumpGatherMaxMs, and the wait for a
        // player the normal 15-minute rule
        if (!JumpGatherClockRuns(f.leaderAtEdge, startHeld))
            st.jumpPhaseTs = now ? now : 1;
        f.msGathering = getMSTimeDiff(st.jumpPhaseTs, now);
        // a real player who is the party's only healer has gone down ahead: said once per run
        if (f.playerJumped && !st.jumpHealerTold)
        {
            bool botHealer = false;
            Player* playerHealer = nullptr;
            for (Seen const& s : seen)
            {
                if (!s.p->IsAlive() || !PlayerbotAI::IsHeal(s.p))
                    continue;
                if (s.bot)
                    botHealer = true;
                else if (s.below)
                    playerHealer = s.p;
            }
            if (playerHealer && !botHealer)
            {
                st.jumpHealerTold = true;
                botAI->SayToParty("Dungeon lead: you are our only healer and went down alone - my bots come down after "
                                  "you now");
            }
        }
        // a real player is told where the way goes, once: the module never moves him
        if (player && !st.jumpTold && !botAI->GetRealPlayersInGroup().empty())
        {
            st.jumpTold = true;
            botAI->SayToParty("Dungeon lead: the way on goes down by a jump into the lake far below, through a hole in "
                              "the web about 5 by 7 yards, right beside me toward the lake. Jump exactly there - the "
                              "water under it is deep (no fall damage), but webs and ledges around the hole are deadly "
                              "and missing it kills. I stay here until you have jumped and do not move you: if you go "
                              "first my bots follow, if they go first they wait down there for you");
        }
        if (startHeld)
            return;  // nothing starts: the party stays gathered
        JumpGather const verdict = DecideJumpGather(f);
        if (verdict == JumpGather::Wait)
            return;
        st.jumpPlayerFirst = verdict == JumpGather::GoPlayerJumped;
        st.jumpPhase = JumpPhase::Jumping;
        st.jumpPhaseTs = now ? now : 1;
        st.jumpLastTs = 0;
        st.jumpTurnTs = 0;
        st.jumpSent.clear();
        RecordEventV2(botAI, "jump",
                      JumpLine(st, *jump, "go")
                          .Str("why", ToString(verdict))
                          .Num("gather_ms", f.msGathering)
                          .Num("min_health", uint32_t(f.minHealthPct))
                          .Num("bots_not_at_edge", uint32_t(f.botsNotAtEdge))
                          .Num("dead_above", uint32_t(f.deadAbove))
                          .Num("players_away", uint32_t(f.playersAway))
                          .Done());
        return;
    }

    // Jumping: the bots go down one after another
    // a jumper that is not down in time is put on the landing (a bot only: a real player is never moved)
    bool lastLanded = !st.jumpLastTs;
    for (auto& [guid, ts] : st.jumpSent)
    {
        Player* m = ObjectAccessor::FindPlayer(guid);
        bool const landed = !m || !m->IsAlive() || JumpLanded(m->GetPositionZ(), lz);
        if (guid == st.jumpLastGuid)
            lastLanded = landed;
        if (!ts || landed || getMSTimeDiff(ts, now) < kJumpFlightMaxMs)
            continue;
        ts = 0;
        if (guid == st.jumpLastGuid)
            lastLanded = true;
        if (!m || !DungeonLead::IsBotActor(m))
            continue;
        RecordEventV2(botAI, "jump",
                      JumpLine(st, *jump, "placed").Str("who", m->GetName()).Num("z", m->GetPositionZ()).Done());
        m->NearTeleportTo(jump->dropX, jump->dropY, jump->dropZ, m->GetOrientation());
    }
    std::vector<JumpMember> order;
    std::vector<Player*> orderPlayers;
    for (Seen const& s : seen)
    {
        if (!s.bot)
            continue;
        JumpMember jm;
        jm.tank = PlayerbotAI::IsTank(s.p);
        jm.leader = s.p == bot;
        jm.alive = s.p->IsAlive();
        jm.below = s.below;
        jm.atEdge = AtJumpEdge(s.flat, s.above);
        jm.sent = JumpSentIn(st, s.p->GetGUID());
        order.push_back(jm);
        orderPlayers.push_back(s.p);
    }
    int waiting = -1;
    bool playerAbove = false;
    bool playerInGroup = false;
    bool belowInCombat = false;  // a bot that has gone down is fighting: the leader goes to it at once
    for (Seen const& s : seen)
    {
        if (!s.bot)
        {
            playerInGroup = true;
            playerAbove = playerAbove || (s.p->IsAlive() && !s.below);
        }
        else if (s.below && s.p->IsAlive() && s.p->IsInCombat())
            belowInCombat = true;
    }
    // with a real player in the party the leader goes last, and stays at the hole until he has jumped
    int const next = NextJumper(order, waiting, playerInGroup);
    // the leader's turn while a bot that is down fights: it goes though the player is gone (not while paused)
    bool const leaderDown = BelowDrop(bot->GetPositionZ(), lz) || DungeonLead::JumpAirborne(st, bot, now);
    bool const orderHeld = JumpStartHeld(st.paused, st.playerHold, masterGone, masterDeadBelow,
                                         belowInCombat && next >= 0 && orderPlayers[next] == bot, leaderDown);
    if (orderHeld && (next >= 0 || waiting >= 0))
    {
        // no bot is sent while held, and no clock of the order runs; the ones in the air are watched above
        st.jumpPhaseTs = now ? now : 1;
        if (st.jumpTurnTs)
            st.jumpTurnTs = now ? now : 1;
        return;
    }
    if (next >= 0)
    {
        if (!JumpTurnReady(st.jumpLastTs ? getMSTimeDiff(st.jumpLastTs, now) : kJumpSpacingMs, lastLanded))
            return;
        if (orderPlayers[next] == bot && playerInGroup &&
            !LeaderMayJump(playerAbove && !belowInCombat, getMSTimeDiff(std::max(st.jumpLastTs, st.jumpPhaseTs), now)))
        {
            if (!st.jumpMarkerTold)
            {
                st.jumpMarkerTold = true;
                RecordEventV2(botAI, "jump", JumpLine(st, *jump, "marker").Done());
            }
            return;
        }
        SendDown(botAI, st, *jump, orderPlayers[next], now);
        return;
    }
    if (waiting >= 0)
    {
        // whose turn it is is not at the edge: its turn is waited for, for a while
        if (!st.jumpTurnTs)
            st.jumpTurnTs = now ? now : 1;
        else if (getMSTimeDiff(st.jumpTurnTs, now) >= kJumpTurnMaxMs)
        {
            RecordEventV2(botAI, "jump",
                          JumpLine(st, *jump, "passed").Str("who", orderPlayers[waiting]->GetName()).Done());
            st.jumpSent.emplace_back(orderPlayers[waiting]->GetGUID(), 0u);
            st.jumpTurnTs = 0;
        }
        return;
    }
    // every bot that could go has gone: done once the last one is down (or its flight's bound is over)
    if (st.jumpLastTs && !JumpTurnReady(getMSTimeDiff(st.jumpLastTs, now), lastLanded))
        return;
    uint32 const goneMs = getMSTimeDiff(st.jumpPhaseTs, now);
    st.jumpPhase = JumpPhase::Done;
    st.jumpPhaseTs = now ? now : 1;
    RecordEventV2(botAI, "jump",
                  JumpLine(st, *jump, "done")
                      .Num("sent", uint32_t(std::count_if(st.jumpSent.begin(), st.jumpSent.end(), [](auto const& e) { return e.second != 0; })))
                      .Bool("player_first", st.jumpPlayerFirst)
                      .Num("ms", goneMs)
                      .Done());
}

// The follow hold of the party's bots (RunBackGate::jumpHold), every pass, in a dungeon whose route has the
// authored jump: a bot's own follow walks a straight line to its target, and across the drop that line is air.
// The leader holds on the jump step from the gather on, and while it and a living real player (the master it
// follows) are on different sides of the drop; the others while the order runs and while they and the leader are on
// different sides (a bot below while the leader walks in from above stays where it is).
void DungeonLead::UpdateJumpHolds(PlayerbotAI* botAI, DungeonLeadState& st)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    DungeonRouteStep const* jump = route ? route->JumpStep() : nullptr;
    if (!jump || !group)
        return;
    uint32 const now = getMSTime();
    bool const onStep = CurrentJumpStep(st) != nullptr;
    JumpPhase const phase = onStep ? st.jumpPhase : JumpPhase::None;
    bool const leaderBelow = BelowDrop(bot->GetPositionZ(), jump->dropZ);
    bool playerOtherSide = false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        if (Player* m = ref->GetSource(); m && m->IsInWorld() && m->IsInMap(bot) && !DungeonLead::IsBotActor(m) &&
                                          m->IsAlive() && BelowDrop(m->GetPositionZ(), jump->dropZ) != leaderBelow)
            playerOtherSide = true;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !m->IsInMap(bot) || !DungeonLead::IsBotActor(m))
            continue;
        bool hold = false;
        if (m->IsAlive())  // a dead bot is released by its own AI (or the run back), not held
        {
            if (m == bot)
                hold = phase != JumpPhase::None || playerOtherSide;
            else
                hold = MemberHeldByJump(phase == JumpPhase::Jumping,
                                        AtJumpEdge(m->GetExactDist2d(jump->x, jump->y), m->GetPositionZ() - jump->z),
                                        leaderBelow, BelowDrop(m->GetPositionZ(), jump->dropZ), JumpInFlight(st, bot, now));
        }
        PublishJumpHold(m, hold);
        // The follow action is only one way a bot follows: the core's own follow movement goes on without it, and
        // that is the straight line down. A held bot that is not in flight loses it and stops.
        if (ClearsFollowGenerator(hold, JumpAirborne(st, m, now),
                                  m->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE))
        {
            m->GetMotionMaster()->Clear();
            m->StopMoving();
        }
    }
}

bool DungeonLeadNextAction::MoveRouteTo(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step)
{
    if (AdvanceDrop(st))
        return true;  // a drop from a ledge is in flight
    if (DungeonLead::JumpAirborne(st, bot, getMSTime()))
        return true;  // in the air on the authored jump: no walk order, no stuck rule, no put-back under it
    DungeonPullController::WalkInBearForm(botAI, st);
    if (IsWaitingForLastMove(MovementPriority::MOVEMENT_NORMAL))
        return false;

    {
        LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");
        if (bot->isMoving() && lastMove.lastMoveToMapId == bot->GetMapId())
        {
            float remaining = bot->GetExactDist(lastMove.lastMoveToX, lastMove.lastMoveToY, lastMove.lastMoveToZ);
            if (remaining > 10.0f)
                return true;
        }
    }

    float disToDest = bot->GetDistance(dest);
    uint32 now = getMSTime();

    // Sunk under the floor (the leader ends a few yards below the walkway it walked on, off the
    // mesh, with no path anywhere): put it back on the floor right above it.
    if (!bot->isMoving())
    {
        float const floorZ = bot->GetMapHeight(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() + 8.0f);
        bool offMesh = false;
        if (floorZ > INVALID_HEIGHT + 1.0f && floorZ - bot->GetPositionZ() > 2.5f && floorZ - bot->GetPositionZ() < 8.0f)
        {
            // only when it really is off the mesh - in a tunnel under a bridge the surface above is
            // not where it belongs
            PathGenerator probe(bot);
            probe.CalculatePath(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ());
            // FARFROMPOLY_START = the start is off the mesh. NOPATH alone only says the destination
            // can't be reached from here - lifting then could put the leader on a ledge above, off
            // the mesh, stuck.
            offMesh = probe.GetPathType() & PATHFIND_FARFROMPOLY_START;
        }
        if (offMesh)
        {
            DungeonLead::RecordEvent(botAI, "leader_to_floor",
                                     step.boss + " z=" + std::to_string(int(bot->GetPositionZ())) + " floor=" +
                                         std::to_string(int(floorZ)));
            bot->NearTeleportTo(bot->GetPositionX(), bot->GetPositionY(), floorZ + 0.5f, bot->GetOrientation());
            return true;
        }
    }

    // Walking telemetry - not just milestone events (reached/stuck/mark). Throttled to ~1 line per
    // 3s per bot (this function can otherwise be reached many times a second while a move is in
    // flight); sent to both LOG_INFO and RecordEvent so the walking trace is visible in both.
    if (!st.lastPathLogTs || now - st.lastPathLogTs > 3000)
    {
        st.lastPathLogTs = now;
        LOG_INFO("playerbots.dungeonlead",
                 "[DungeonLead] {} pathing step {} '{}' pos=({:.1f},{:.1f},{:.1f}) target=({:.1f},{:.1f},{:.1f}) "
                 "dist={:.1f} bestDist={:.1f} moving={} stuckAttempts={}",
                 bot->GetName(), step.step, step.boss, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(),
                 dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ(), disToDest, st.bestDist,
                 bot->isMoving(), st.stuckAttempts);
        std::ostringstream pd;
        pd << step.boss << " pos=(" << bot->GetPositionX() << "," << bot->GetPositionY() << "," << bot->GetPositionZ()
           << ") target=(" << dest.GetPositionX() << "," << dest.GetPositionY() << "," << dest.GetPositionZ() << ")"
           << " dist=" << disToDest << " bestDist=" << st.bestDist << " moving=" << bot->isMoving()
           << " stuckAttempts=" << st.stuckAttempts;
        DungeonLead::RecordEvent(botAI, "pathing", pd.str());
    }

    if (st.bestDist == 0.f || disToDest + 5.0f < st.bestDist)
    {
        if (st.bestDist != 0.f)
        {
            // real progress: this is a spot the walk can path from
            st.lastGoodSet = true;
            st.lastGoodX = bot->GetPositionX();
            st.lastGoodY = bot->GetPositionY();
            st.lastGoodZ = bot->GetPositionZ();
        }
        st.bestDist = disToDest;
        st.stuckTs = now;
        st.stuckAttempts = 0;
        st.walkKillSeen = false;
    }
    else if (++st.stuckAttempts, DungeonLeadKernel::WalkStuckExpired(
                                     st.stuckAttempts, st.stuckTs != 0, st.stuckTs ? GetMSTimeDiffToNow(st.stuckTs) : 0,
                                     sDungeonLeadConfig.dungeonLeadStuckSeconds * IN_MILLISECONDS))
    {
        // A closed door in the way is something to wait for, not a reason to give up on the step.
        if (DungeonInteractionController::StartIfBlockedByDoor(botAI, st, dest.GetPositionX(), dest.GetPositionY(),
                                                               dest.GetPositionZ()))
            return true;
        float const ground = bot->GetMapHeight(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() + 30.f);
        // A leader left somewhere it can't path from at all (e.g. under the floor after a fight):
        // once per step, go back to the last spot the walk made progress from, then let the walk
        // try again. If it is stuck from there too, the step fails.
        float const backDist = bot->GetExactDist(st.lastGoodX, st.lastGoodY, st.lastGoodZ);
        // no ground at all under it (INVALID_HEIGHT): it is inside the rock, any good spot is better
        bool const noGround = ground <= INVALID_HEIGHT + 1.0f;
        bool const mayGoBack = !st.unstuckUsed && st.lastGoodSet && backDist > 5.0f && (backDist < 80.0f || noGround);
        bool startOffMesh = false;
        if (mayGoBack && !noGround)
        {
            // FARFROMPOLY_START: a polygon near the leader, but too far. No polygon at all gives a
            // bare NOPATH, which an objective off the mesh gives too: a one-yard probe tells them apart.
            PathGenerator probe(bot);
            probe.CalculatePath(dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ());
            PathType const pt = probe.GetPathType();
            bool selfProbeFails = false;
            if ((pt & PATHFIND_NOPATH) && !(pt & PATHFIND_FARFROMPOLY_START))
            {
                PathGenerator self(bot);
                self.CalculatePath(bot->GetPositionX() + 1.0f, bot->GetPositionY(), bot->GetPositionZ());
                selfProbeFails = self.GetPathType() & (PATHFIND_FARFROMPOLY_START | PATHFIND_NOPATH);
            }
            startOffMesh = DungeonLeadKernel::LeaderOffMesh(pt & PATHFIND_FARFROMPOLY_START, pt & PATHFIND_NOPATH,
                                                            selfProbeFails);
        }
        if (mayGoBack && DungeonLeadKernel::LeaderUnstuckHelps(startOffMesh, noGround))
        {
            st.unstuckUsed = true;
            std::string const detail =
                step.boss + " from=(" + std::to_string(int(bot->GetPositionX())) + "," +
                std::to_string(int(bot->GetPositionY())) + "," + std::to_string(int(bot->GetPositionZ())) +
                ") ground=" + std::to_string(int(ground)) + " to=(" + std::to_string(int(st.lastGoodX)) + "," +
                std::to_string(int(st.lastGoodY)) + "," + std::to_string(int(st.lastGoodZ)) + ")";
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} no path from here - back to the last good spot: {}",
                     bot->GetName(), detail);
            DungeonLead::RecordEvent(botAI, "leader_unstuck", detail);
            bot->GetMotionMaster()->Clear();
            bot->NearTeleportTo(st.lastGoodX, st.lastGoodY, st.lastGoodZ, bot->GetOrientation());
            st.bestDist = 0.f;
            st.stuckTs = 0;
            st.stuckAttempts = 0;
            return true;
        }
        // Both positions on purpose: `dest` alone (the target's own coordinates) can't tell where
        // the bot actually ended up stuck versus where it was trying to go - `bot->GetPosition*()`
        // is the bot's own real position at the moment it gave up.
        LOG_INFO("playerbots.dungeonlead",
                 "[DungeonLead] {} stuck {}s at dist {:.1f} to step {} '{}', target=({:.1f},{:.1f},{:.1f}) "
                 "actual=({:.1f},{:.1f},{:.1f}) -> skip",
                 bot->GetName(), GetMSTimeDiffToNow(st.stuckTs) / 1000, disToDest, step.step, step.boss,
                 dest.GetPositionX(), dest.GetPositionY(), dest.GetPositionZ(),
                 bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        DungeonLead::RecordEvent(botAI, "skip_stuck",
            step.boss + " dist=" + std::to_string(disToDest) +
            " target=(" + std::to_string(dest.GetPositionX()) + "," + std::to_string(dest.GetPositionY()) + "," +
            std::to_string(dest.GetPositionZ()) + ")" +
            " actual=(" + std::to_string(bot->GetPositionX()) + "," + std::to_string(bot->GetPositionY()) + "," +
            std::to_string(bot->GetPositionZ()) + ")" +
            // the floor under the bot: tells "stuck on terrain" from "fell under the map"
            " ground=" + std::to_string(ground) + " path: " + DungeonLead::DiagnosePath(bot, dest.GetPositionX(),
                                                                                      dest.GetPositionY(),
                                                                                      dest.GetPositionZ()));
        DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Navigation, DungeonFailureReason::PathFailed,
                                   "path");
        return true;
    }

    float const dx = dest.GetPositionX(), dy = dest.GetPositionY(), dz = dest.GetPositionZ();
    // Don't walk through a closed door (it would skip the event that opens it).
    if (GameObject* door = ClosedDoorOnPath(botAI, bot, dx, dy, dz))
    {
        DungeonInteractionController::StartForDoor(botAI, st, door, "on_path");
        return true;
    }
    // At the end of a path that stops above the objective: jump down instead of searching on.
    if (TryStartDrop(st, dest))
    {
        st.wayRefValid = false;  // what it leaves above is behind it for good
        return true;
    }
    // schema v2 path_decision: which way the walk chose and the path behind it (points thinned to
    // at most 16), at most every 3 s or when the choice changes - the replay map draws it.
    auto recordPath = [&](char const* kind, PathGenerator const* path, float tx, float ty, float tz)
    {
        if (st.lastPathDecisionTs && GetMSTimeDiffToNow(st.lastPathDecisionTs) < 3000 && st.lastPathDecisionKind == kind)
            return;
        st.lastPathDecisionTs = getMSTime();
        st.lastPathDecisionKind = kind;
        // "probe" passes no path: compute it here for the record only
        std::unique_ptr<PathGenerator> own;
        if (!path)
        {
            own = std::make_unique<PathGenerator>(bot);
            own->CalculatePath(tx, ty, tz);
            path = own.get();
        }
        DungeonLeadKernel::JsonLine j;
        j.Str("kind", kind)
            .Str("objective", step.boss)
            .Num("dest_x", dx).Num("dest_y", dy).Num("dest_z", dz)
            .Num("dest_dist", disToDest)
            .Num("move_x", tx).Num("move_y", ty).Num("move_z", tz);
        if (path)
        {
            Movement::PointsArray const& pts = path->GetPath();
            std::string arr;
            size_t const stride = pts.size() > 16 ? (pts.size() + 15) / 16 : 1;
            for (size_t i = 0; i < pts.size(); i += stride)
                arr += (arr.empty() ? "[" : ",") + std::string("[") + std::to_string(int(pts[i].x)) + "," +
                       std::to_string(int(pts[i].y)) + "," + std::to_string(int(pts[i].z)) + "]";
            if (!pts.empty() && (pts.size() - 1) % stride)
                arr += ",[" + std::to_string(int(pts.back().x)) + "," + std::to_string(int(pts.back().y)) + "," +
                       std::to_string(int(pts.back().z)) + "]";
            j.Num("path_type", uint32_t(path->GetPathType()))
                .Num("path_points", uint32_t(pts.size()))
                .Num("path_length", path->getPathLength())
                .Raw("path", arr.empty() ? "[]" : arr + "]");
        }
        DungeonLead::RecordEventV2(botAI, "path_decision", j.Done());
    };

    // SHORT = a path cut at the point limit (a long way): as usable as a whole one, or every
    // destination more than ~300 yd of path away would be "unreachable". NOPATH, SHORTCUT (through
    // geometry) and NOT_USING_PATH (no mmaps) are never walked.
    uint32 const typeOk = PATHFIND_NORMAL | PATHFIND_INCOMPLETE | PATHFIND_FARFROMPOLY | PATHFIND_SHORT;

    // The mesh ends where the leader stands: a partial path that is only a straight line to the
    // destination is never walked (AirPath) - it would send the party through the air.
    bool meshEnd = false;

    // True when the leader stood in a closed pocket of the mesh and was put back (PocketRescueDue).
    auto leftPocket = [&](PathGenerator const& path) -> bool
    {
        uint32 const type = path.GetPathType();
        Movement::PointsArray const& pts = path.GetPath();
        if (pts.size() < 2 || (type & ~typeOk))
            return false;
        if (!(type & (PATHFIND_INCOMPLETE | PATHFIND_FARFROMPOLY)))
        {
            st.wayRefValid = true;
            st.wayRefX = bot->GetPositionX();
            st.wayRefY = bot->GetPositionY();
            st.wayRefZ = bot->GetPositionZ();
            return false;
        }
        G3D::Vector3 const& a = pts[pts.size() - 2];
        G3D::Vector3 const& b = pts.back();
        DungeonLeadKernel::PocketFacts f;
        f.endsThroughRock = DungeonLeadKernel::PathEndsThroughRock(type & PATHFIND_INCOMPLETE, pts.size(),
                                                                   std::hypot(b.x - a.x, b.y - a.y), b.z - a.z);
        f.refValid = st.wayRefValid;
        f.rescues = st.pocketRescues;
        if (!f.endsThroughRock || !f.refValid || bot->IsInCombat())
            return false;
        f.jumpRoute = DungeonLead::MapHasJumpRoute(bot);
        f.refDist = bot->GetExactDist(st.wayRefX, st.wayRefY, st.wayRefZ);
        PathGenerator back(bot);
        back.CalculatePath(st.wayRefX, st.wayRefY, st.wayRefZ);
        f.wayBack = !(back.GetPathType() & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_INCOMPLETE));
        if (!DungeonLeadKernel::PocketRescueDue(f))
            return false;
        recordPath("pocket", &path, dx, dy, dz);
        ++st.pocketRescues;
        st.wayRefValid = false;
        DungeonLead::RecordEvent(botAI, "leader_unstuck",
                                 "pocket z=" + std::to_string(int(bot->GetPositionZ())) + " back to (" +
                                     std::to_string(int(st.wayRefX)) + "," + std::to_string(int(st.wayRefY)) + "," +
                                     std::to_string(int(st.wayRefZ)) + ")");
        return DungeonLead::TeleportMember(botAI, bot, bot->GetMapId(), st.wayRefX, st.wayRefY, st.wayRefZ + 0.5f,
                                           bot->GetOrientation(), "pocket", "recovery");
    };

    if (disToDest < kPathFinderDis)
    {
        // A short hop follows an accepted path too, never MovePoint's straight-line fallback.
        // Without one it goes on to the same fallbacks as a long way (the route's earlier stops,
        // short probes) - e.g. a target one floor up with NOPATH from here.
        PathGenerator path(bot);
        path.CalculatePath(dx, dy, dz);
        if (leftPocket(path))
            return true;
        bool const air = AirPath(bot, path, dx, dy, dz);
        meshEnd = air;
        if (!(path.GetPathType() & ~typeOk) && path.GetPath().size() > 1 && !air)
        {
            recordPath("direct", &path, dx, dy, dz);
            return MoveAlongPath(path.GetPath(), path.getPathLength());
        }
        recordPath("direct_rejected", &path, dx, dy, dz);
    }

    {
        PathGenerator path(bot);
        path.CalculatePath(dx, dy, dz);
        if (leftPocket(path))
            return true;
        PathType type = path.GetPathType();
        bool canReach = !(type & (~typeOk));
        if (canReach && AirPath(bot, path, dx, dy, dz))
        {
            meshEnd = true;
            canReach = false;
        }
        if (canReach)
        {
            G3D::Vector3 const& endPos = path.GetActualEndPosition();
            float endDistToDest = dest.GetExactDist(endPos.x, endPos.y, endPos.z);
            if (endDistToDest + 5.0f < disToDest)
            {
                recordPath("path_end", &path, endPos.x, endPos.y, endPos.z);
                return MoveAlongPath(path.GetPath(), path.getPathLength());
            }
            // A full path cut at the point limit (SHORT, not INCOMPLETE) is a real way there even when
            // its first stretch leads away - a detour (e.g. from an upper level down to a lower one
            // the way first goes back). Rejecting it would leave the leader with "no path".
            if ((type & PATHFIND_SHORT) && !(type & PATHFIND_INCOMPLETE) &&
                bot->GetExactDist(endPos.x, endPos.y, endPos.z) > 5.0f)
            {
                recordPath("short_detour", &path, endPos.x, endPos.y, endPos.z);
                return MoveAlongPath(path.GetPath(), path.getPathLength());
            }
        }
    }

    if (meshEnd)
    {
        // Standing at the last valid point (the staged drop has been given its tries above). The
        // earlier stops of the route are no way on from here and a probe would only walk the party
        // back and forth, so: hold a bounded time, then end the objective.
        uint32 const nowMs = getMSTime();
        if (!st.meshEndTs)
        {
            st.meshEndTs = nowMs ? nowMs : 1;
            DungeonLead::RecordEventV2(botAI, "mesh_end",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("phase", "start")
                                           .Str("objective", step.boss)
                                           .Num("x", bot->GetPositionX())
                                           .Num("y", bot->GetPositionY())
                                           .Num("z", bot->GetPositionZ())
                                           .Num("dest_x", dx)
                                           .Num("dest_y", dy)
                                           .Num("dest_z", dz)
                                           .Num("hold_ms", DungeonLeadKernel::kMeshEndHoldMs)
                                           .Done());
        }
        uint32 const heldMs = getMSTimeDiff(st.meshEndTs, nowMs);
        if (DungeonLeadKernel::DecideMeshEnd(heldMs) == DungeonLeadKernel::MeshEndVerdict::Hold)
        {
            if (bot->isMoving() && !DungeonLead::MidJump(st, bot, getMSTime()))
                bot->StopMoving();
            return true;
        }
        st.meshEndTs = 0;
        DungeonLead::RecordEventV2(botAI, "mesh_end",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("phase", "give_up")
                                       .Str("objective", step.boss)
                                       .Num("held_ms", heldMs)
                                       .Num("drop_attempts", uint32_t(st.dropAttempts))
                                       .Done());
        DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::Navigation, DungeonFailureReason::PathFailed,
                                   "path");
        return true;
    }

    // No usable path to the step at all - typically far away, e.g. walking back from the entrance
    // after a wipe. Walk the route's own earlier stops instead: the latest one a path reaches (and
    // that is not near where the leader stands - a stop the walk just came from leads back into the
    // same dead end) brings it closest along the route; from there the next stretch opens up. Not
    // more often than every 3 s.
    if (DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr)
    {
        if (!st.routeWaypointTs || GetMSTimeDiffToNow(st.routeWaypointTs) >= 3000)
        {
            st.routeWaypointTs = getMSTime();
            for (int j = int(std::min<size_t>(st.stepIndex, route->steps.size())) - 1; j >= 0; --j)
            {
                DungeonRouteStep const& w = route->steps[j];
                if (!w.HasPosition() ||
                    !DungeonLeadKernel::RouteWaypointFallbackUsable(bot->GetExactDist(w.x, w.y, w.z)))
                    continue;
                PathGenerator wp(bot);
                wp.CalculatePath(w.x, w.y, w.z);
                if (wp.GetPathType() & ~typeOk)
                    continue;
                G3D::Vector3 const& end = wp.GetActualEndPosition();
                if (bot->GetExactDist(end.x, end.y, end.z) < 5.0f)
                    continue;
                bool const incomplete = (wp.GetPathType() & PATHFIND_INCOMPLETE) != 0;
                bool const walkedOne = st.partialWpSet && st.partialWpStep == st.stepIndex;
                float const toWalked = walkedOne ? std::hypot(std::hypot(end.x - st.partialWpX, end.y - st.partialWpY),
                                                              end.z - st.partialWpZ)
                                                 : 0.0f;
                if (DungeonLeadKernel::PartialWaypointRepeats(incomplete, walkedOne, toWalked))
                    continue;
                if (incomplete)
                {
                    st.partialWpSet = true;
                    st.partialWpStep = st.stepIndex;
                    st.partialWpX = end.x;
                    st.partialWpY = end.y;
                    st.partialWpZ = end.z;
                }
                recordPath("route_waypoint", &wp, end.x, end.y, end.z);
                return MoveAlongPath(wp.GetPath(), wp.getPathLength());
            }
        }
    }

    // blocked: sample a wide-ish forward cone for a reachable stepping stone. More attempts than a
    // plain forward-only search (so a column/wall corner right on the line to dest doesn't box the
    // bot in), but still biased forward and close-range rather than a full 360 degree search -
    // a find far off to the side/behind tends to lead away from the corridor a player would
    // walk. This fallback is a stopgap for point-to-point mmap pathing.
    float minDelta = static_cast<float>(M_PI);
    float const x = bot->GetPositionX(), y = bot->GetPositionY(), z = bot->GetPositionZ();
    float const baseAngle = bot->GetAngle(&dest);
    float rx = 0.f, ry = 0.f, rz = 0.f;
    bool found = false;
    Movement::PointsArray probePoints;
    float probeLength = 0.f;
    for (int attempt = 0; attempt < 5; ++attempt)
    {
        float delta = (rand_norm() - 0.5f) * static_cast<float>(M_PI);  // +-90 deg, forward-biased
        float sampleDis = (0.2f + rand_norm() * 0.3f) * kPathFinderDis;  // short, cautious probes
        float angle = baseAngle + delta;
        PathGenerator path(bot);
        path.CalculatePath(x + cos(angle) * sampleDis, y + sin(angle) * sampleDis, z + 0.5f);
        PathType type = path.GetPathType();
        bool canReach = !(type & (~typeOk));
        if (canReach && fabs(delta) <= minDelta)
        {
            found = true;
            G3D::Vector3 const& endPos = path.GetActualEndPosition();
            rx = endPos.x;
            ry = endPos.y;
            rz = endPos.z;
            minDelta = fabs(delta);
            probePoints = path.GetPath();
            probeLength = path.getPathLength();
        }
    }
    if (found && probePoints.size() > 1)
    {
        recordPath("probe", nullptr, rx, ry, rz);
        return MoveAlongPath(probePoints, probeLength);
    }

    recordPath("no_path", nullptr, dx, dy, dz);
    return false;
}

// ---------------------------------------------------------------------------------------------
// dungeon lead cc watch: release a stale CC mark - must run regardless of combat state
// ---------------------------------------------------------------------------------------------
bool DungeonLeadCcWatchAction::isUseful()
{
    if (!bot || !botAI || !DungeonLead::InFiveMan(bot) || !DungeonLead::HasSession(botAI))
        return false;
    return !sDungeonRouteMgr.State(bot->GetGUID()).ccGuid.IsEmpty();
}

bool DungeonLeadCcWatchAction::Execute(Event /*event*/)
{
    DungeonLead::CheckCcMark(botAI);
    return true;
}

// ---------------------------------------------------------------------------------------------
// dungeon lead cut walk: the leader's walk from before the fight
// ---------------------------------------------------------------------------------------------
namespace
{
    struct StaleWalkLook
    {
        DungeonLeadKernel::StaleWalkFacts facts;
        DungeonLeadKernel::StaleWalk verdict = DungeonLeadKernel::StaleWalk::Keep;
        G3D::Vector3 dest;
        uint32 motion = 0;
    };

    // One unit the walk may be going to: how far it is from the leader and from the walk's end, and whether the leash
    // lets the leader go to it (as DungeonLeadMultiplier judges a reach action).
    DungeonLeadKernel::WalkTarget WalkTargetOf(Player* bot, DungeonLeadState const& st, Unit* unit, G3D::Vector3 const& dest)
    {
        DungeonLeadKernel::WalkTarget t;
        if (!unit || !unit->IsInWorld() || !unit->IsAlive() || !unit->IsInMap(bot))
            return t;
        t.known = true;
        t.leaderYd = bot->GetExactDist(unit);
        t.destYd = unit->GetExactDist(dest.x, dest.y, dest.z);
        Unit* victim = unit->GetVictim();
        Player* victimPlayer = victim ? victim->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
        bool const onParty = victimPlayer && (victimPlayer == bot || bot->IsInSameGroupWith(victimPlayer));
        bool const onLeader = victimPlayer == bot;
        float const radius = st.anchorRadius > 0.f ? st.anchorRadius : sDungeonLeadConfig.dungeonLeadCombatLeashRadius;
        t.chaseAllowed = DungeonLeadKernel::ChaseAllowed(
            DungeonLeadKernel::MakeLeashFacts(st.anchorSet, bot->IsInCombat(), true, unit->GetExactDist(st.anchorX, st.anchorY, st.anchorZ),
                                              onParty, onLeader, onParty && !onLeader ? bot->GetExactDist(victimPlayer) : 0.0f),
            radius, sDungeonLeadConfig.dungeonLeadPickupRadius);
        return t;
    }

    StaleWalkLook LookAtWalk(PlayerbotAI* botAI)
    {
        StaleWalkLook look;
        Player* bot = botAI->GetBot();
        if (bot->movespline->Finalized())
            return look;
        DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
        DungeonLeadKernel::StaleWalkFacts& f = look.facts;
        look.dest = bot->movespline->FinalDestination();
        MovementGeneratorType const motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
        look.motion = uint32(motion);
        f.fights = DungeonPartyState::LeaderFightsEnemy(bot);
        // idle: the order's generator is gone and its walk still runs; a chase, a follow, fear and a knockback are no order
        f.walking = motion == IDLE_MOTION_TYPE || motion == POINT_MOTION_TYPE || motion == ESCORT_MOTION_TYPE;
        if (!f.fights || !f.walking)
            return look;
        auto const endsAt = [&look](float x, float y, float z)
        { return (look.dest - G3D::Vector3(x, y, z)).length() <= DungeonLeadKernel::kStaleWalkCloserYd; };
        PositionMap& posMap = botAI->GetAiObjectContext()->GetValue<PositionMap&>("position")->Get();
        auto const pullSpot = posMap.find("pull");
        f.deliberate = bot->HasUnitState(UNIT_STATE_LOST_CONTROL) || bot->IsInWater() || bot->IsFalling() ||
                       DungeonLead::MidJump(st, bot, getMSTime()) || DungeonLead::InJumpFlight(bot) ||
                       DungeonLead::AvoidingArea(bot) || DungeonLead::CcOpen::HasOrder(bot) ||
                       (st.standCurrent && endsAt(st.standX, st.standY, st.standZ)) ||
                       (pullSpot != posMap.end() && pullSpot->second.isSet() && pullSpot->second.mapId == bot->GetMapId() &&
                        endsAt(pullSpot->second.x, pullSpot->second.y, pullSpot->second.z));
        f.bossFight = !st.fightBosses.empty();
        f.restYd = bot->GetExactDist(look.dest.x, look.dest.y, look.dest.z);
        if (st.anchorSet)
            f.destAnchorYd = (look.dest - G3D::Vector3(st.anchorX, st.anchorY, st.anchorZ)).length();
        f.victim = WalkTargetOf(bot, st, bot->GetVictim(), look.dest);
        f.chosen = WalkTargetOf(bot, st, botAI->GetAiObjectContext()->GetValue<Unit*>("current target")->Get(), look.dest);
        look.verdict = DungeonLeadKernel::DecideStaleWalk(f);
        return look;
    }
}

bool DungeonLeadCutWalkAction::isUseful()
{
    return bot && botAI && bot->IsAlive() && DungeonLead::InFiveMan(bot) && DungeonLead::HasSession(botAI) &&
           LookAtWalk(botAI).verdict != DungeonLeadKernel::StaleWalk::Keep;
}

bool DungeonLeadCutWalkAction::Execute(Event /*event*/)
{
    StaleWalkLook const look = LookAtWalk(botAI);
    if (look.verdict == DungeonLeadKernel::StaleWalk::Keep)
        return false;
    LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");
    uint32 const now = getMSTime();
    uint32 const orderMs = lastMove.msTime ? getMSTimeDiff(lastMove.msTime, now) : 0;
    uint32 const orderPriority = uint32(lastMove.priority);
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    // the order's wait ends with it: the next move of the fight is made at once
    lastMove.Set(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), bot->GetOrientation(), 0.0f);

    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    ++st.walkCuts;
    if (!st.lastWalkCutTs || getMSTimeDiff(st.lastWalkCutTs, now) > 2000)
    {
        st.lastWalkCutTs = now ? now : 1;
        Unit* unit = bot->GetVictim();
        DungeonLead::RecordEventV2(botAI, "walk_cut",
                                   DungeonLeadKernel::JsonLine()
                                       .Num("fight_id", uint32_t(st.fightUnits.empty() ? st.fightId + 1 : st.fightId))
                                       .Str("why", DungeonLeadKernel::ToString(look.verdict))
                                       .Str("target", unit ? unit->GetName() : std::string())
                                       .Num("target_dist", look.facts.victim.known ? look.facts.victim.leaderYd : -1.0f)
                                       .Num("dest_target_dist", look.facts.victim.known ? look.facts.victim.destYd : -1.0f)
                                       .Num("rest_yd", look.facts.restYd)
                                       .Num("dest_x", look.dest.x)
                                       .Num("dest_y", look.dest.y)
                                       .Num("dest_z", look.dest.z)
                                       .Num("motion", uint32_t(look.motion))
                                       .Num("order_ms", uint32_t(orderMs))
                                       .Num("order_priority", uint32_t(orderPriority))
                                       .Num("cuts", uint32_t(st.walkCuts))
                                       .Done());
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// dungeon lead mark: skull on the boss, moon on a CC candidate
// ---------------------------------------------------------------------------------------------
bool DungeonLeadMarkAction::isUseful()
{
    return bot && bot->GetGroup() && DungeonLead::InFiveMan(bot) && DungeonLead::HasSession(botAI);
}

// The target plan (primary/secondary/CC) and its marks are owned by DungeonTargetManager, which
// also runs every GuardActiveSessions() tick; a boss coming into range just refreshes it now.
bool DungeonLeadMarkAction::Execute(Event /*event*/)
{
    return DungeonTargetManager::Update(botAI);
}

// ---------------------------------------------------------------------------------------------
// dungeon lead stop (automatic, e.g. after leaving the instance)
// ---------------------------------------------------------------------------------------------
bool DungeonLeadStopAction::Execute(Event /*event*/)
{
    Player* bot = botAI->GetBot();
    // The strategy without a session (it came back from a logout): nothing to stop. Taking the
    // strategies off writes the bot store, which is not done in an AI tick: SweepOrphanStrategies()
    // does it within seconds.
    if (!DungeonLead::HasSession(botAI))
        return false;
    // Taken out by the instance reset (or a teleport that kept coming): that is the run's reason, not
    // "left instance".
    if (DungeonLead::EndForcedExit(botAI))
        return true;
    // log BEFORE Stop() - it erases the route/session state RecordEvent reads (lfg_id, dungeon
    // name, ...). Also LOG_INFO (not just RecordEvent), so a "left instance" stop is visible to
    // anyone reading the log live.
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} STOP - auto (left instance), now map={} instance={} pos=({:.1f},{:.1f},{:.1f})",
             bot->GetName(), bot->GetMapId(), bot->GetInstanceId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    DungeonLead::RecordEvent(botAI, "stop", "auto (left instance)");
    // The most common exit path in practice: write its DungeonLeadRuns.csv row like every other
    // terminal reason.
    DungeonLead::RecordRunSummary(botAI, "left_instance");
    DungeonLead::Stop(botAI, true);
    botAI->TellMasterNoFacing("Dungeon lead: OFF (not in a 5-man dungeon anymore)");
    return true;
}

// ---------------------------------------------------------------------------------------------
// chat shortcuts: startdungeon / stopdungeon
// ---------------------------------------------------------------------------------------------
namespace
{
    std::string TrimLower(std::string s)
    {
        size_t a = s.find_first_not_of(" \t");
        size_t b = s.find_last_not_of(" \t");
        s = (a == std::string::npos) ? std::string() : s.substr(a, b - a + 1);
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
        return s;
    }
}

bool StartDungChatShortcutAction::Execute(Event event)
{
    Player* master = GetMaster();
    if (!master)
        return false;

    std::string const sub = TrimLower(event.getParam());
    if (sub == "pause" || sub == "continue" || sub == "reset" || sub == "debug" || sub == "status")
    {
        if (!DungeonLead::IsOn(botAI) || !DungeonLead::HasSession(botAI))
        {
            botAI->TellMaster("startdungeon: not currently leading a dungeon - use plain 'startdungeon' first");
            return false;
        }
        DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
        if (sub != "debug" && sub != "status" && st.testMode)
            ++st.manualInterventions;  // pause/continue/reset mid-test: not a clean, hands-off smoke run
        if (sub == "status")
        {
            // Read-only, no state change: current route/step/outcome on demand (objective, party
            // readiness and run status without needing a UI).
            DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
            std::string stepName = "?";
            if (route && st.stepIndex < route->steps.size())
                stepName = route->steps[st.stepIndex].boss;
            else if (route)
                stepName = "(route complete)";
            std::ostringstream out;
            out << "Dungeon lead status: run #" << st.runId << " " << (route ? route->name : "no route")
                << (route ? std::string(" (route scope ") + ToString(route->Scope()) + ")" : std::string())
                << " | step " << stepName << " | objective " << DungeonLeadBrain::CurrentObjective(st).Describe()
                << " | pack " << (st.packId ? "#" + std::to_string(st.packId) + " " + DungeonLeadKernel::ToString(st.packState)
                                          : std::string("none"))
                << " | pull " << DungeonLeadKernel::ToString(st.pullState)
                << (DungeonLeadKernel::InteractionActive(st.interactionState)
                        ? std::string(" | waiting at ") + DungeonLeadKernel::ToString(st.interactionType)
                        : std::string())
                << " | outcome " << ToString(st.outcome);
            if (st.outcome == DungeonRunOutcome::Partial)
                out << " (" << ToString(st.failureDomain) << "/" << ToString(st.failureReason) << ")";
            out << " | " << (st.paused ? "PAUSED" : DungeonLeadKernel::ToString(st.state))
                << (st.debugMode ? " | debug ON" : "") << (st.testMode ? " | TEST MODE" : "");
            botAI->TellMaster(out);
            return true;
        }
        if (sub == "pause")
        {
            // Stop the route walk where it is - a point move already under way would keep going
            // to its end. Not in combat: the fight's own movement (chase, positioning) is upstream's.
            st.paused = true;
            if (!bot->IsInCombat() && bot->isMoving() && !DungeonLead::MidJump(st, bot, getMSTime()))  // not in a jump
                bot->StopMoving();
            DungeonLead::RecordEvent(botAI, "pause", DungeonLeadKernel::ToString(st.state));
            botAI->TellMaster("Dungeon lead: PAUSED - staying put until 'startdungeon continue'");
        }
        else if (sub == "continue")
        {
            st.paused = false;
            DungeonLead::RecordEvent(botAI, "continue", DungeonLeadKernel::ToString(st.state));
            botAI->TellMaster("Dungeon lead: resuming");
        }
        else if (sub == "reset")
        {
            // A finished run (its terminal summary written - a manual run held after the
            // route ended) is not reopened: route work after it would run under a run id whose
            // result is final, and its second summary would be suppressed. A new run is stop + start.
            if (st.runSummaryRecorded)
            {
                DungeonLead::RecordEvent(botAI, "reset_rejected", "run finished outcome=" + std::string(ToString(st.outcome)));
                botAI->TellMaster("Dungeon lead: run #" + std::to_string(st.runId) +
                                  " is finished - 'stopdungeon' then 'startdungeon' for a new run");
                return true;
            }
            // route progress only - debug mode, pause state and any owned mark survive this,
            // matching the README's "without redoing leadership/formations"
            DungeonLead::RecordEvent(botAI, "reset", "step=" + std::to_string(st.stepIndex));
            sDungeonRouteMgr.ResetRouteProgress(bot->GetGUID());
            botAI->TellMaster("Dungeon lead: route progress reset, picking the route back up from the start");
        }
        else  // debug
        {
            st.debugMode = !st.debugMode;
            botAI->TellMaster(st.debugMode
                ? "Dungeon lead debug activated, file is being saved to DungeonLeadDebug.log (same folder as Playerbots.log)"
                : "Dungeon lead debug stopped, file is saved to DungeonLeadDebug.log (same folder as Playerbots.log)");
        }
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} {}", bot->GetName(), sub);
        return true;
    }

    // The same checks run again in the world thread, where the session is started (RequestStart):
    // here they only answer a request that cannot succeed at once.
    DungeonLeadKernel::DeferredStart const verdict =
        DungeonLeadKernel::DecideDeferredStart(StartFacts(bot, botAI, master));
    if (char const* const refusal = verdict == DungeonLeadKernel::DeferredStart::NoGroup ||
                                            verdict == DungeonLeadKernel::DeferredStart::NotInDungeon
                                        ? StartRefusal(verdict)
                                        : nullptr)
    {
        botAI->TellMaster(refusal);
        return false;
    }
    if (verdict == DungeonLeadKernel::DeferredStart::BotGone || verdict == DungeonLeadKernel::DeferredStart::MasterGone)
        return false;  // nobody left to answer
    if (!PlayerbotAI::IsTank(bot))
        botAI->TellMaster("startdungeon: I'm not a tank, but fine - leading anyway");

    // only take leadership away from whoever currently holds it if the person asking IS that
    // leader (or the bot already is) - otherwise any member could hand themselves control of the
    // group's leadership through their own bot without the actual leader's say-so
    if (verdict == DungeonLeadKernel::DeferredStart::NotLeader)
    {
        botAI->TellMaster(StartRefusal(verdict));
        return false;
    }

    // "startdungeon test": same start as plain "startdungeon", just report a structured result
    // once the run reaches a terminal outcome (see the "route complete"/"route PARTIAL" block
    // below) instead of only the normal chat lines.
    DungeonLead::RequestStart(botAI, master, /*testMode*/ sub == "test");
    return true;
}

bool StopDungChatShortcutAction::Execute(Event /*event*/)
{
    Player* master = GetMaster();
    if (!master)
        return false;

    // The stop itself (strategies, marks, the leader handback) is the world thread's: see
    // RunDeferredRequests().
    DungeonLead::RequestStop(botAI, master);
    return true;
}

bool CanaryTestChatShortcutAction::Execute(Event event)
{
    Player* master = GetMaster();
    if (!master)
        return false;

    // Manipulates other bots server-wide, not just this whisper's own party - unlike every other
    // command in this file, gated behind GM level rather than open to anyone (see docs/testing.md).
    if (!master->GetSession() || master->GetSession()->GetSecurity() < SEC_GAMEMASTER)
    {
        botAI->TellMaster("canarytest: GM level required (this queues OTHER bots server-wide, not just yours)");
        return false;
    }

    std::string const param = TrimLower(event.getParam());
    uint32 lfgId = 0, groups = 1;
    try
    {
        std::istringstream iss(param);
        std::string lfgTok, groupsTok;
        iss >> lfgTok;
        lfgId = static_cast<uint32>(std::stoul(lfgTok));
        if (iss >> groupsTok)
            groups = std::max(1u, static_cast<uint32>(std::stoul(groupsTok)));
    }
    catch (std::exception const&)
    {
        botAI->TellMaster("canarytest: usage \"canarytest <lfgId> [groups]\" - e.g. \"canarytest 1 10\" for "
                           "10 parallel Ragefire Chasm runs");
        return false;
    }

    std::string const result = DungeonLead::TriggerTargetedTest(master, lfgId, groups);
    botAI->TellMaster("canarytest: " + result);
    return true;
}
