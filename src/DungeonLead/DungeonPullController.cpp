/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPullController.h"

#include "CellImpl.h"
#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadBrain.h"
#include "DungeonLeadConfig.h"
#include "DungeonPack.h"
#include "DungeonPartyState.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "Event.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "MotionMaster.h"
#include "Player.h"
#include "Playerbots.h"
#include "PullStrategy.h"
#include "RtiTargetValue.h"
#include "Timer.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>

using DungeonLeadKernel::PullState;

namespace
{
    // Fights in which the pack itself engaged and still survived (evade/reset) before it is
    // skipped - bounds a boss that keeps resetting. Fights with its trash don't count: they are
    // progress, however many there are.
    constexpr uint8 kMaxPackResets = 3;

    // A patrol this close to the pull target joins the pull - let it walk past first.
    constexpr float kPatrolHoldRadius = 15.0f;

    void SetPullState(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, PullState next,
                      std::string const& detail = "")
    {
        if (st.pullState == next)
            return;
        std::string line = "#" + std::to_string(pack.id) + " " + pack.name + " " +
                           DungeonLeadKernel::ToString(st.pullState) + "->" + DungeonLeadKernel::ToString(next) +
                           " attempt=" + std::to_string(st.pullAttempts);
        if (!detail.empty())
            line += " " + detail;
        st.pullState = next;
        st.pullStateTs = getMSTime();
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} pull {}", botAI->GetBot()->GetName(), line);
        DungeonLead::RecordEvent(botAI, "pull_state", line);
    }

    bool IsPackMember(DungeonPack const& pack, Unit const* u)
    {
        Creature const* c = u ? u->ToCreature() : nullptr;
        return c && c->IsAlive() &&
               std::find(pack.expectedEntries.begin(), pack.expectedEntries.end(), c->GetEntry()) !=
                   pack.expectedEntries.end() &&
               c->GetExactDist(pack.x, pack.y, pack.z) <= pack.probeRadius;
    }

    // In evade mode now (and beating nobody of the party): no pull target.
    bool Evading(Player* bot, DungeonLeadState const& st, Unit const* unit)
    {
        return DungeonLead::EvadeVerdictFor(bot, st, unit) == DungeonLeadKernel::EvadeVerdict::Evading;
    }

    // The hold of a boss row's party: published by the controller's pass (world thread) per member,
    // read by the member's own AI (map thread) in DungeonPullController::BossOpenHolds - a copy under
    // a lock, never the leader's session state. An entry not refreshed for kHoldStaleMs is no hold:
    // a session that stops, or a controller that stops passing, releases the party by itself.
    constexpr uint32 kBossHoldStaleMs = DungeonLeadKernel::kHoldStaleMs;
    std::mutex g_bossHoldMtx;
    std::unordered_map<uint64, std::pair<std::vector<uint64>, uint32>> g_bossHolds;

    // Hold the party's members (not the leader) from attacking `units`; empty = release them.
    // `holdMs` shortens the time the hold lasts if it is not refreshed (at most kHoldStaleMs): an entry's
    // time is set back by the difference.
    void PublishBossHold(Player* leader, Group* group, std::vector<uint64> const& units,
                         uint32 holdMs = DungeonLeadKernel::kHoldStaleMs)
    {
        uint32 const now = getMSTime();
        uint32 const stamp = now - (DungeonLeadKernel::kHoldStaleMs - std::min(holdMs, DungeonLeadKernel::kHoldStaleMs));
        std::lock_guard<std::mutex> lock(g_bossHoldMtx);
        if (group)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->GetSource();
                if (!member || member == leader)
                    continue;
                if (units.empty())
                    g_bossHolds.erase(member->GetGUID().GetRawValue());
                else
                    g_bossHolds[member->GetGUID().GetRawValue()] = {units, stamp};
            }
        static uint32 lastPrune = 0;
        if (!lastPrune || getMSTimeDiff(lastPrune, now) > 60000)
        {
            lastPrune = now;
            for (auto it = g_bossHolds.begin(); it != g_bossHolds.end();)
                if (getMSTimeDiff(it->second.second, now) > kBossHoldStaleMs)
                    it = g_bossHolds.erase(it);
                else
                    ++it;
        }
    }

    // The row's live units: the pull target and the pack itself.
    std::vector<Creature*> RowUnits(PlayerbotAI* botAI, Creature* target, DungeonPackSighting const& sighting)
    {
        std::vector<Creature*> units;
        auto const add = [&units](Creature* c)
        {
            if (c && c->IsAlive() && std::find(units.begin(), units.end(), c) == units.end())
                units.push_back(c);
        };
        add(target);
        add(sighting.firstAlive);
        for (ObjectGuid const& guid : sighting.members)
            add(botAI->GetCreature(guid));
        return units;
    }

    // The leader waits for the controller's pull: published by the controller's pass (world thread) per
    // leader, read by the leader's own AI (map thread) in DungeonPullController::LeaderHolds. As for the
    // party's hold, an entry not refreshed for kHoldStaleMs is no hold.
    struct LeaderHoldEntry
    {
        std::vector<uint64> units;
        uint32 ts = 0;
        uint32 blocked = 0;  // attacks of the leader's own that were set aside
        bool stand = false;  // the hold is of a row with a stand spot
    };
    std::mutex g_leaderHoldMtx;
    std::unordered_map<uint64, LeaderHoldEntry> g_leaderHolds;

    void PublishLeaderHold(Player* leader, std::vector<Creature*> const& units, bool stand)
    {
        std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
        LeaderHoldEntry& e = g_leaderHolds[leader->GetGUID().GetRawValue()];
        e.stand = stand;
        e.units.clear();
        for (Creature* c : units)
            e.units.push_back(c->GetGUID().GetRawValue());
        e.ts = getMSTime();
    }

    // Takes the hold away; returns how many attacks of the leader's own it set aside.
    uint32 ReleaseLeaderHold(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
        auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
        if (it == g_leaderHolds.end())
            return 0;
        uint32 const blocked = it->second.blocked;
        g_leaderHolds.erase(it);
        return blocked;
    }

    // The record of a hold at its end.
    void WriteLeaderHold(PlayerbotAI* botAI, DungeonLeadState& st, char const* why, PullState pull, uint32 readyMs,
                         uint32 blocked, uint32 units)
    {
        DungeonLead::RecordEventV2(botAI, "leader_hold",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", st.leaderHoldName)
                                       .Str("row", st.leaderHoldBoss ? "boss" : "pack")
                                       .Bool("stand", st.leaderHoldStand)
                                       .Str("why", why)
                                       .Str("pull_state", DungeonLeadKernel::ToString(pull))
                                       .Num("held_ms", getMSTimeDiff(st.leaderHoldSince, getMSTime()))
                                       .Num("ready_ms", readyMs)
                                       .Num("blocked", blocked)
                                       .Num("units", units)
                                       .Str("how", st.openerTs ? st.openerHow.c_str() : "none")
                                       .Done());
    }

    // The leader waits for the controller's pull (DungeonLeadKernel::DecideLeaderHold): once per pass for the
    // current pull, the verdict, the published hold, and the record of a hold at its end. `pull` is the state
    // this pass settled on, after the order of an Initiating pass was given.
    void UpdateLeaderHold(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, PullState pull,
                          Creature* target, DungeonPackSighting const& sighting, DungeonLeadKernel::PullFacts const& f,
                          DungeonLeadKernel::PullPolicy const& policy)
    {
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        std::vector<Creature*> const units = RowUnits(botAI, target, sighting);

        // A hold of another row (the step changed since) ends with that row, under its own name, before
        // this row's is looked at: its time, its count of set-aside attacks and its record are not this one's.
        if (st.leaderHoldSince && st.leaderHoldPackId != pack.id)
        {
            uint32 const blocked = ReleaseLeaderHold(bot);
            WriteLeaderHold(botAI, st, "step_changed", pull, 0, blocked, 0);
            st.leaderHoldSince = 0;
            st.leaderHoldReadySince = 0;
        }

        DungeonLeadKernel::LeaderHoldFacts h;
        h.enabled = DungeonLeadKernel::LeaderHoldCovers(sDungeonLeadConfig.dungeonLeadTankWaitsForPull, pack.hasStand,
                                                        pack.bossPack, sDungeonLeadConfig.dungeonLeadRangedPull,
                                                        bot->GetMap() && bot->GetMap()->IsHeroic());
        h.row = !units.empty();
        h.leaderAlive = bot->IsAlive();
        h.pull = pull;
        h.standRow = pack.hasStand;
        h.released = st.leaderHoldReleased;
        h.orderRefused = st.pullOrderRefused;
        h.leaderInCombat = f.leaderInCombat;
        h.packEngaged = f.packEngaged;
        h.memberFights = f.memberFights;
        h.msWaitingParty = pull == PullState::WaitingParty && st.pullStateTs ? getMSTimeDiff(st.pullStateTs, now) : 0;
        bool const waiting = pull == PullState::Approaching || pull == PullState::WaitingParty ||
                             pull == PullState::WaitingPatrol || pull == PullState::Marking;
        bool const ready = waiting && DungeonLeadKernel::LeaderHoldReadyInRange(
                                          f.partyReady, f.inPullRange, f.packAlive, f.resting, f.targetHeld,
                                          f.patrolNear && f.msPatrolHeld < policy.patrolHoldMaxMs, f.leaderInCombat);
        if (!ready)
            st.leaderHoldReadySince = 0;
        else if (!st.leaderHoldReadySince)
            st.leaderHoldReadySince = now;
        h.msReadyInRange = st.leaderHoldReadySince ? getMSTimeDiff(st.leaderHoldReadySince, now) : 0;

        DungeonLeadKernel::LeaderHold const verdict = DungeonLeadKernel::DecideLeaderHold(h);
        if (verdict == DungeonLeadKernel::LeaderHold::Hold)
        {
            if (!st.leaderHoldSince)
            {
                ReleaseLeaderHold(bot);  // a count of set-aside attacks of an earlier hold is not this one's
                st.leaderHoldPackId = pack.id;
                st.leaderHoldSince = now;
                st.leaderHoldName = pack.name;
                st.leaderHoldStand = pack.hasStand;
                st.leaderHoldBoss = pack.bossPack;
            }
            PublishLeaderHold(bot, units, pack.hasStand);
            return;
        }
        uint32 const blocked = ReleaseLeaderHold(bot);
        // (only for the row the step is on: a pass that follows a step change belongs to the old row)
        bool const final = DungeonLeadKernel::LeaderHoldFinal(verdict, pack.hasStand) && pack.id == st.stepIndex + 1;
        if (!st.leaderHoldSince)
        {
            if (final)
                st.leaderHoldReleased = true;
            return;
        }
        WriteLeaderHold(botAI, st,
                        verdict == DungeonLeadKernel::LeaderHold::Off ? "pull_ended" : DungeonLeadKernel::ToString(verdict),
                        pull, h.msReadyInRange, blocked, uint32_t(units.size()));
        st.leaderHoldSince = 0;
        if (final)
            st.leaderHoldReleased = true;
    }

    // After the controller's pull order: does the leader stand at the pull position kPullStayLookMs later?
    // The pass runs every ~2 s, so the look is the first pass at or after that time (or the pull ending
    // before it); `left` is whether any pass in between saw the leader beyond kPullStayYd from the spot.
    void LookAtPullStay(PlayerbotAI* botAI, DungeonLeadState& st, bool pullOver, Unit const* target)
    {
        if (!st.openerTs)
            return;
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        uint32 const ms = getMSTimeDiff(st.openerTs, now);
        float const dist = bot->GetExactDist(st.openerX, st.openerY, st.openerZ);
        st.openerMaxDist = std::max(st.openerMaxDist, dist);
        if (ms < DungeonLeadKernel::kPullStayLookMs && !pullOver)
            return;
        DungeonLead::RecordEventV2(botAI, "pull_stay",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", st.openerName)
                                       .Str("how", st.openerHow)
                                       .Bool("accepted", st.openerAccepted)
                                       .Num("ms", ms)
                                       .Bool("left_spot", DungeonLeadKernel::LeaderLeftPullSpot(st.openerMaxDist))
                                       .Num("max_dist", st.openerMaxDist)
                                       .Num("dist", dist)
                                       .Bool("in_combat", bot->IsInCombat())
                                       .Num("target_dist", target ? bot->GetExactDist(target) : -1.0f)
                                       .Done());
        st.openerTs = 0;
    }

    // The pull is over (no row is worked any more): the hold and the look end with it.
    void ClearLeaderHold(PlayerbotAI* botAI, DungeonLeadState& st)
    {
        Player* bot = botAI->GetBot();
        if (st.leaderHoldSince)
        {
            uint32 const blocked = ReleaseLeaderHold(bot);
            WriteLeaderHold(botAI, st, "pull_ended", PullState::None, 0, blocked, 0);
            st.leaderHoldSince = 0;
        }
        st.leaderHoldReadySince = 0;
        st.leaderHoldReleased = false;
        LookAtPullStay(botAI, st, /*pullOver*/ true, nullptr);
    }

    // Whether a living member of the party is fighting something right now: in combat with a victim or an
    // attacker (a combat flag nothing keeps up is stale and counts for nothing). Read from the leader's own
    // AI (map thread), as are the members.
    bool AnyMemberFightsLive(Player* leader)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (member && member != leader && member->IsAlive() && member->IsInWorld() &&
                member->GetMap() == leader->GetMap() &&
                DungeonLeadKernel::MemberFightsLive(member->IsInCombat(),
                                                    member->GetVictim() || !member->getAttackers().empty()))
                return true;
        }
        return false;
    }

    // The leader's own pull (the grind strategy's "attack anything") of trash that no row names: the record
    // of the pull in progress, which the 2 s pass writes once the look is taken (own_pull), and the memory of
    // the last ranged pull, which keeps the same unit from being pulled that way twice within a minute. One
    // entry per leader, written by the leader's AI (map thread) and the pass (world thread) under a lock.
    struct OwnPullEntry
    {
        uint64 target = 0;
        uint32 ts = 0;          // when the record began (0 = none yet)
        bool open = false;      // the record is not written yet
        std::string name, how, why;
        uint32 entry = 0;
        uint32 held = 0;        // units of the pack the party was held from
        bool accepted = false;
        float x = 0.f, y = 0.f, z = 0.f, maxDist = 0.f;
        uint32 failedTs = 0;    // the last ranged pull of this leader that led to no fight (0 = none)
        uint32 orderTs = 0;     // the last ranged order, while it is not yet judged (0 = judged)
    };
    std::mutex g_ownPullMtx;
    std::unordered_map<uint64, OwnPullEntry> g_ownPulls;

    uint32 OwnPullFailedMs(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        auto const it = g_ownPulls.find(leader->GetGUID().GetRawValue());
        if (it == g_ownPulls.end() || !it->second.failedTs)
            return UINT32_MAX;
        return getMSTimeDiff(it->second.failedTs, getMSTime());
    }

    // A ranged order of the leader's own: judged on the passes that follow (JudgeOwnPull); `ordered` false
    // is a refused order - a failed pull at once.
    void NoteOwnPullOrder(Player* leader, bool ordered)
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        OwnPullEntry& e = g_ownPulls[leader->GetGUID().GetRawValue()];
        if (ordered)
            e.orderTs = getMSTime();
        else
            e.failedTs = getMSTime();
    }

    // Whether the strategy of mod-playerbots has a pull pending or under way.
    bool PullStrategyBusy(PlayerbotAI* botAI)
    {
        PullStrategy const* strategy = PullStrategy::Get(botAI);
        return strategy && (strategy->IsPullPendingToStart() || strategy->HasPullStarted() || strategy->HasTarget());
    }

    // The outcome of the leader's ranged order: a fight (the leader is in combat), or none once the pull is over.
    // A pull that led to no fight keeps the leader from pulling at range for kOwnPullFailedMs.
    void JudgeOwnPull(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        uint32 orderTs;
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it == g_ownPulls.end() || !it->second.orderTs)
                return;
            orderTs = it->second.orderTs;
        }
        uint32 const ms = getMSTimeDiff(orderTs, getMSTime());
        DungeonLeadKernel::OwnPullOutcome const outcome =
            DungeonLeadKernel::JudgeOwnPull(DungeonPartyState::LeaderFightsEnemy(bot), !PullStrategyBusy(botAI), ms);
        if (outcome == DungeonLeadKernel::OwnPullOutcome::Waiting)
            return;
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
        if (it == g_ownPulls.end() || it->second.orderTs != orderTs)
            return;
        it->second.orderTs = 0;
        if (outcome == DungeonLeadKernel::OwnPullOutcome::NoFight)
            it->second.failedTs = getMSTime();
    }

    // The module ends a ranged pull of mod-playerbots early (DungeonLeadKernel::DecidePullEnd): armed with
    // the order, watched by the 2 s pass. One entry per leader.
    struct PullEndEntry
    {
        uint32 armedTs = 0;
        uint32 combatSince = 0;
        bool own = false;
    };
    std::mutex g_pullEndMtx;
    std::unordered_map<uint64, PullEndEntry> g_pullEnds;

    void ArmPullEnd(Player* leader, bool own)
    {
        std::lock_guard<std::mutex> lock(g_pullEndMtx);
        PullEndEntry& e = g_pullEnds[leader->GetGUID().GetRawValue()];
        e.armedTs = getMSTime();
        e.combatSince = 0;
        e.own = own;
    }

    // A creature attacks a member of the party other than the leader.
    bool AnyMemberAttacked(Player* leader)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (member && member != leader && member->IsAlive() && member->IsInWorld() &&
                member->GetMap() == leader->GetMap() && !member->getAttackers().empty())
                return true;
        }
        return false;
    }

    // Once per pass: ends the pull of an armed order when DecidePullEnd says so ("pull end" of mod-playerbots:
    // the strategy forgets its target and the pull's lock on the tank's other actions is gone), and
    // records why. An order whose pull is over by itself is let go.
    void WatchPullEnd(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        PullEndEntry e;
        {
            std::lock_guard<std::mutex> lock(g_pullEndMtx);
            auto const it = g_pullEnds.find(bot->GetGUID().GetRawValue());
            if (it == g_pullEnds.end())
                return;
            e = it->second;
        }
        uint32 const now = getMSTime();
        uint32 const age = getMSTimeDiff(e.armedTs, now);
        auto const disarm = [bot]()
        {
            std::lock_guard<std::mutex> lock(g_pullEndMtx);
            g_pullEnds.erase(bot->GetGUID().GetRawValue());
        };
        if (!PullStrategyBusy(botAI) || age >= DungeonLeadKernel::kPullEndWatchMaxMs)
        {
            disarm();
            return;
        }
        bool const inCombat = DungeonPartyState::LeaderFightsEnemy(bot);
        uint32 combatSince = e.combatSince;
        if (!inCombat)
            combatSince = 0;
        else if (!combatSince)
            combatSince = now;
        PullStrategy const* strategy = PullStrategy::Get(botAI);
        Unit* target = strategy ? strategy->GetTarget() : nullptr;
        DungeonLeadKernel::PullEndFacts f;
        f.armed = true;
        f.memberAttacked = AnyMemberAttacked(bot);
        f.msLeaderCombat = combatSince ? getMSTimeDiff(combatSince, now) : 0;
        f.targetInMelee = target && bot->GetDistance(target) <= ATTACK_DISTANCE;
        DungeonLeadKernel::PullEnd const verdict = DungeonLeadKernel::DecidePullEnd(f);
        if (verdict == DungeonLeadKernel::PullEnd::None)
        {
            std::lock_guard<std::mutex> lock(g_pullEndMtx);
            auto const it = g_pullEnds.find(bot->GetGUID().GetRawValue());
            if (it != g_pullEnds.end())
                it->second.combatSince = combatSince;
            return;
        }
        bool const ended = botAI->DoSpecificAction("pull end", Event(), /*silent*/ true);
        DungeonLead::RecordEventV2(botAI, "pull_end_early",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("reason", DungeonLeadKernel::ToString(verdict))
                                       .Bool("own", e.own)
                                       .Bool("ended", ended)
                                       .Num("ms", age)
                                       .Num("combat_ms", f.msLeaderCombat)
                                       .Str("target", target ? target->GetName() : "")
                                       .Num("target_dist", target ? bot->GetExactDist(target) : -1.0f)
                                       .Done());
        disarm();
    }

    void BeginOwnPullRecord(Player* leader, Unit* target, char const* how, char const* why, bool accepted, uint32 held)
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        OwnPullEntry& e = g_ownPulls[leader->GetGUID().GetRawValue()];
        uint32 const now = getMSTime();
        if (!DungeonLeadKernel::OwnPullIsNewRecord(e.ts && e.target == target->GetGUID().GetRawValue(),
                                                   e.ts ? getMSTimeDiff(e.ts, now) : UINT32_MAX))
            return;
        e.target = target->GetGUID().GetRawValue();
        e.ts = now;
        e.open = true;
        e.name = target->GetName();
        e.entry = target->GetEntry();
        e.how = how;
        e.why = why;
        e.accepted = accepted;
        e.held = held;
        e.x = leader->GetPositionX();
        e.y = leader->GetPositionY();
        e.z = leader->GetPositionZ();
        e.maxDist = 0.f;
    }

    // The look at where the leader stands kPullStayLookMs after its own pull, or sooner when the unit is
    // gone: one own_pull record per pull. `left_spot` is a sample of the passes, as for pull_stay.
    void LookAtOwnPull(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        OwnPullEntry e;
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it == g_ownPulls.end() || !it->second.open)
                return;
            e = it->second;
        }
        Unit* target = botAI->GetUnit(ObjectGuid(e.target));
        uint32 const ms = getMSTimeDiff(e.ts, getMSTime());
        float const dist = bot->GetExactDist(e.x, e.y, e.z);
        e.maxDist = std::max(e.maxDist, dist);
        bool const over = !target || !target->IsAlive();
        if (ms < DungeonLeadKernel::kPullStayLookMs && !over)
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it != g_ownPulls.end())
                it->second.maxDist = e.maxDist;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it != g_ownPulls.end())
                it->second.open = false;
        }
        DungeonLead::RecordEventV2(botAI, "own_pull",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", e.name)
                                       .Num("entry", e.entry)
                                       .Str("how", e.how)
                                       .Str("why", e.why)
                                       .Bool("accepted", e.accepted)
                                       .Num("held_units", e.held)
                                       .Num("ms", ms)
                                       .Bool("left_spot", DungeonLeadKernel::LeaderLeftPullSpot(e.maxDist))
                                       .Num("max_dist", e.maxDist)
                                       .Num("dist", dist)
                                       .Bool("in_combat", bot->IsInCombat())
                                       .Num("target_dist", target ? bot->GetExactDist(target) : -1.0f)
                                       .Done());
    }

    // Whether the unit belongs to the row the step is on: its entry is the row's and it spawned within the
    // distance a row's creatures spawn from its position (DungeonPacks::kMemberRadius). Such a unit is the
    // pull controller's.
    bool InCurrentRow(DungeonRoute const& route, DungeonLeadState const& st, Creature const* c)
    {
        DungeonPack const p = st.stepIndex < route.steps.size() ? DungeonPacks::ForStep(route, st.stepIndex, st.spotIndex)
                                                               : DungeonPack();
        return p.Exists() &&
               std::find(p.expectedEntries.begin(), p.expectedEntries.end(), c->GetEntry()) != p.expectedEntries.end() &&
               c->GetHomePosition().GetExactDist(p.x, p.y, p.z) <= DungeonPacks::kMemberRadius;
    }

    // The creatures the pack of an own pull is made of: the target and the unengaged hostile creatures
    // around it (the radius a pack's members are taken to stand in).
    std::vector<uint64> OwnPullPack(Player* bot, Unit* target)
    {
        std::vector<uint64> guids{target->GetGUID().GetRawValue()};
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(target, bot, DungeonPacks::kMemberRadius);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(target, units, check);
        Cell::VisitObjects(target, searcher, DungeonPacks::kMemberRadius);
        for (Unit* u : units)
        {
            Creature* c = u->ToCreature();
            if (c && c != target && c->IsAlive() && !c->IsInCombat() && !c->IsPet() && !c->IsTotem() && !c->IsTrigger() &&
                guids.size() < 16)
                guids.push_back(c->GetGUID().GetRawValue());
        }
        return guids;
    }

    // The tank opens a boss fight (DungeonLeadKernel::DecideBossOpen): once per pass for the current
    // pull, the verdict, the published hold and the record of a hold at its end. `pull` is the state
    // this pass settled on (after the order of an Initiating pass was given and timed).
    void UpdateBossOpen(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, Group* group, PullState pull,
                        Creature* target, DungeonPackSighting const& sighting)
    {
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        if (pull != PullState::Initiating && pull != PullState::Establishing)
            st.bossOpenOrderTs = 0;

        std::vector<Creature*> const units = RowUnits(botAI, target, sighting);

        DungeonLeadKernel::BossOpenFacts f;
        // the followers wait wherever the leader does (TankWaitsForPull) and for the rows TankOpensBoss/Pack name
        f.enabled = DungeonLeadKernel::FollowerHoldCovers(
            pack.bossPack, sDungeonLeadConfig.dungeonLeadTankOpensBoss, sDungeonLeadConfig.dungeonLeadTankOpensPack,
            sDungeonLeadConfig.dungeonLeadTankWaitsForPull, pack.hasStand, sDungeonLeadConfig.dungeonLeadRangedPull,
            bot->GetMap() && bot->GetMap()->IsHeroic());
        f.row = !units.empty();
        f.leaderAlive = bot->IsAlive();
        f.pull = pull;
        f.orderGiven = st.bossOpenOrderTs != 0;
        f.msSinceOrder = st.bossOpenOrderTs ? getMSTimeDiff(st.bossOpenOrderTs, now) : 0;
        bool leaderOn = false;
        for (Creature* c : units)
        {
            if (Unit* victim = c->GetVictim())
            {
                if (victim == bot)
                    f.leaderIsVictim = true;
                else if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
                    f.memberIsVictim = f.memberIsVictim || (victimPlayer != bot && bot->IsInSameGroupWith(victimPlayer));
            }
            leaderOn = leaderOn || bot->IsInCombatWith(c) || bot->GetVictim() == c;
        }
        if (!leaderOn)
            st.bossOpenLeaderSince = 0;
        else if (!st.bossOpenLeaderSince)
            st.bossOpenLeaderSince = now;
        f.msLeaderEngaged = st.bossOpenLeaderSince ? getMSTimeDiff(st.bossOpenLeaderSince, now) : 0;

        DungeonLeadKernel::BossOpen const verdict = DungeonLeadKernel::DecideBossOpen(f);
        if (verdict == DungeonLeadKernel::BossOpen::Hold)
        {
            std::vector<uint64> guids;
            for (Creature* c : units)
                guids.push_back(c->GetGUID().GetRawValue());
            PublishBossHold(bot, group, guids);
            if (!st.bossOpenHeldSince)
                st.bossOpenHeldSince = now;
            return;
        }
        if (!st.bossOpenHeldSince)
            return;
        PublishBossHold(bot, group, {});
        DungeonLead::RecordEventV2(botAI, "boss_open",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", pack.name)
                                       .Str("row", pack.bossPack ? "boss" : "pack")
                                       .Str("why", verdict == DungeonLeadKernel::BossOpen::Off
                                                       ? "pull_ended"
                                                       : DungeonLeadKernel::ToString(verdict))
                                       .Str("pull_state", DungeonLeadKernel::ToString(pull))
                                       .Num("held_ms", getMSTimeDiff(st.bossOpenHeldSince, now))
                                       .Num("since_order_ms", f.orderGiven ? int64_t(f.msSinceOrder) : int64_t(-1))
                                       .Bool("leader_victim", f.leaderIsVictim)
                                       .Bool("member_victim", f.memberIsVictim)
                                       .Done());
        st.bossOpenHeldSince = 0;
    }

    // The nearest unengaged hostile on a waypoint path (a patrol) close to the pull target, not
    // the target itself nor of its pack.
    Creature* PatrolNear(Player* bot, Creature* target, DungeonPack const& pack)
    {
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(target, bot, kPatrolHoldRadius);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(target, units, check);
        Cell::VisitObjects(target, searcher, kPatrolHoldRadius);
        Creature* nearest = nullptr;
        for (Unit* u : units)
        {
            Creature* c = u->ToCreature();
            if (!c || c == target || c->IsInCombat() || IsPackMember(pack, c) ||
                c->GetMotionMaster()->GetCurrentMovementGeneratorType() != WAYPOINT_MOTION_TYPE)
                continue;
            if (!nearest || target->GetExactDist(c) < target->GetExactDist(nearest))
                nearest = c;
        }
        return nearest;
    }
}

bool DungeonPullController::StopForPull(PlayerbotAI* botAI, DungeonLeadState& st)
{
    // the controller's own next pass covers this within kPullStopMaxMs
    constexpr uint32 kPullStopMaxMs = 5000;
    if (st.pullState != PullState::Approaching)
    {
        st.pullStopSince = 0;
        return false;
    }
    if (st.pullStopSince && GetMSTimeDiffToNow(st.pullStopSince) >= kPullStopMaxMs)
        return false;  // not picked up: walk on (stays so until the pull state changes)

    Player* bot = botAI->GetBot();
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    DungeonPack const pack = route ? DungeonPacks::ForStep(*route, st.stepIndex, st.spotIndex) : DungeonPack();
    if (!pack.Pulled())
        return false;
    // a pull from a stand spot is made from the spot: the walk goes on to it, also within the pull range
    if (!DungeonLeadKernel::StandReached(pack.hasStand,
                                         bot->GetExactDist(pack.standX, pack.standY, pack.standZ),
                                         sDungeonLeadConfig.dungeonLeadArriveDistance))
        return false;

    // the same target and range test as Update()
    Creature* target = nullptr;
    if (Unit* primary = st.targetPrimary.IsEmpty() ? nullptr : botAI->GetUnit(st.targetPrimary))
        if (primary->IsAlive() && !Evading(bot, st, primary))
            target = primary->ToCreature();
    if (!target)
        for (uint32 entry : pack.expectedEntries)
        {
            Creature* c = bot->FindNearestCreature(entry, sDungeonLeadConfig.dungeonLeadPullRange, true);
            if (c && IsPackMember(pack, c) && !Evading(bot, st, c))
            {
                target = c;
                break;
            }
        }
    if (!target || bot->GetDistance(target) > sDungeonLeadConfig.dungeonLeadPullRange || !bot->IsWithinLOSInMap(target))
        return false;
    if (!st.pullStopSince)
        st.pullStopSince = getMSTime();
    return true;
}

void DungeonPullController::Update(PlayerbotAI* botAI, DungeonPartySnapshot const& party)
{
    Player* bot = botAI->GetBot();
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    Group* group = bot->GetGroup();
    LookAtOwnPull(botAI);
    JudgeOwnPull(botAI);
    WatchPullEnd(botAI);
    uint32 const stepBefore = st.stepIndex;

    // Only while the session is actively working the route.
    using DungeonLeadKernel::LeadState;
    bool const working = DungeonLeadKernel::IsActive(st.state) && st.state != LeadState::WipeRecovery &&
                         st.state != LeadState::Completing && !st.paused && bot->IsAlive() && group &&
                         DungeonLead::InFiveMan(bot);
    DungeonRoute const* route = working && st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    DungeonPack const pack = route ? DungeonPacks::ForStep(*route, st.stepIndex, st.spotIndex) : DungeonPack();
    bool const pullType = pack.Pulled();
    if (!pullType)
    {
        st.bossPackCurrent = st.bossEngaged = false;
        st.standCurrent = st.standHold = false;
        st.pullMemberFights = false;
        if (st.pullState != PullState::None)
            SetPullState(botAI, st, pack, PullState::None);
        if (st.bossOpenHeldSince)
        {
            // the hold ends with the pull it belonged to
            PublishBossHold(bot, group, {});
            st.bossOpenHeldSince = st.bossOpenOrderTs = st.bossOpenLeaderSince = 0;
        }
        ClearLeaderHold(botAI, st);
        return;
    }

    DungeonPackSighting const sighting = DungeonLead::TrackPack(botAI, st, pack);

    // Pull the target plan's primary (DungeonTargetManager runs first and marks it); fall back to
    // the pack's first live creature when there is no plan.
    // A unit in evade mode is not the pull target: the pack's next one is, and when every one evades
    // there is none and the pull waits for them to come out of it (the step's own limits end a pack
    // that never does).
    std::vector<Creature*> choices;
    if (Unit* primary = st.targetPrimary.IsEmpty() ? nullptr : botAI->GetUnit(st.targetPrimary))
        if (primary->IsAlive() && primary->ToCreature())
            choices.push_back(primary->ToCreature());
    if (sighting.firstAlive)
        choices.push_back(sighting.firstAlive);
    for (ObjectGuid const& guid : sighting.members)
        if (Creature* member = botAI->GetCreature(guid))
            if (member->IsAlive())
                choices.push_back(member);
    std::vector<DungeonLeadKernel::EvadeVerdict> verdicts;
    for (Creature* choice : choices)
        verdicts.push_back(DungeonLead::EvadeVerdictFor(bot, st, choice));
    int const chosen = DungeonLeadKernel::FirstNotEvading(verdicts);
    Creature* target = chosen >= 0 ? choices[size_t(chosen)] : nullptr;
    Unit* skull = botAI->GetUnit(group->GetTargetIcon(RtiTargetValue::skullIndex));

    DungeonLeadKernel::PullFacts f;
    f.current = st.pullState;
    f.msInState = st.pullStateTs ? GetMSTimeDiffToNow(st.pullStateTs) : 0;
    f.pullablePack = st.packState != DungeonLeadKernel::PackState::Cleared &&
                     st.packState != DungeonLeadKernel::PackState::Skipped;
    f.packAlive = sighting.observation.alive > 0;
    f.packEngaged = sighting.observation.engaged > 0;
    f.primaryEngaged = target && target != sighting.firstAlive && target->IsAlive() && target->IsInCombat();
    // In range = close enough AND in sight: a pack one floor down (a ramp below) can be within
    // 30 yd but can't be pulled or planned from here - keep approaching instead of failing the marking.
    f.inPullRange = target && bot->GetDistance(target) <= sDungeonLeadConfig.dungeonLeadPullRange &&
                    bot->IsWithinLOSInMap(target);
    f.inRangeNoSight = target && bot->GetDistance(target) <= sDungeonLeadConfig.dungeonLeadPullRange &&
                       !bot->IsWithinLOSInMap(target);
    // a pull from a stand spot is made from the spot, not from wherever the leader first comes within range
    if (!DungeonLeadKernel::StandReached(pack.hasStand, bot->GetExactDist(pack.standX, pack.standY, pack.standZ),
                                         sDungeonLeadConfig.dungeonLeadArriveDistance))
        f.inPullRange = f.inRangeNoSight = false;
    // Standing still only counts while the brain lets the leader walk: held in PostCombat or a
    // fight next to the target is not "can't get there".
    if (f.inRangeNoSight && !bot->isMoving() && st.state == DungeonLeadKernel::LeadState::Travelling)
    {
        if (!st.pullNoSightSince)
            st.pullNoSightSince = getMSTime();
    }
    else
        st.pullNoSightSince = 0;
    f.msNoSightStill = st.pullNoSightSince ? GetMSTimeDiffToNow(st.pullNoSightSince) : 0;
    DungeonLeadKernel::Readiness const ready = DungeonPartyState::Readiness(party, DungeonLeadKernel::ReadyPurpose::Pull);
    f.partyReady = ready.status == DungeonLeadKernel::ReadyStatus::Ready;
    // the brain's rest after a fight in a heroic dungeon holds the next pull too (never in a normal one)
    f.resting = DungeonLeadKernel::PartyRests(st.state == LeadState::PostCombat,
                                              st.stateSinceTs ? GetMSTimeDiffToNow(st.stateSinceTs) : 0,
                                              sDungeonLeadConfig.dungeonLeadPostCombatMinSeconds * IN_MILLISECONDS,
                                              DungeonLeadBrain::PostCombatPause(bot, st, party));
    f.targetMarked = skull && skull->IsAlive() && (skull->GetGUID() == st.targetPrimary || IsPackMember(pack, skull));
    f.leaderInCombat = DungeonPartyState::LeaderFightsEnemy(bot);
    // Where the leader waits for the pull: a member that fights something (a patrol that beats the healer)
    // is a fight to finish first - no pull order, and the tank is free to engage it (the stale combat flag
    // of DungeonPartyState does not count, a far rejoiner's fight is its own).
    bool const heroicMap = bot->GetMap() && bot->GetMap()->IsHeroic();
    bool const holdCovers = DungeonLeadKernel::LeaderHoldCovers(sDungeonLeadConfig.dungeonLeadTankWaitsForPull, pack.hasStand,
                                                                pack.bossPack, sDungeonLeadConfig.dungeonLeadRangedPull,
                                                                heroicMap);
    if (holdCovers)
        for (DungeonLeadKernel::PartyMemberFacts const& m : party.facts.members)
            if (!m.isSelf && m.alive && m.sameMap && m.inCombat && !m.rejoiningFar)
            {
                f.memberFights = true;
                break;
            }
    // The skull and the cross of ours come off meanwhile (DungeonTargetManager), as on the way to a stand spot:
    // the skull counts as an attacker, so the tank's assist would charge the row.
    st.pullMemberFights = DungeonLeadKernel::MemberFightHoldsMarks(holdCovers, f.memberFights, f.leaderInCombat);
    // the leader's own ranged pull of mod-playerbots is under way: no order of the controller's over it
    f.pullBusy = DungeonLeadKernel::OwnRangedPullCovers(sDungeonLeadConfig.dungeonLeadOwnRangedPull, heroicMap) &&
                 PullStrategyBusy(botAI);
    f.orderRefused = st.pullOrderRefused;
    // Patrols only matter once the pull is about to be made (in range, party ready).
    Creature* patrol = nullptr;
    if (target && f.inPullRange && f.partyReady && !f.resting && !f.leaderInCombat &&
        (st.pullState == PullState::Approaching || st.pullState == PullState::WaitingParty ||
         st.pullState == PullState::WaitingPatrol))
        patrol = PatrolNear(bot, target, pack);
    f.patrolNear = patrol != nullptr;
    f.msPatrolHeld = st.pullPatrolSince ? GetMSTimeDiffToNow(st.pullPatrolSince) : 0;
    f.attempts = st.pullAttempts;

    DungeonLeadKernel::PullPolicy policy;
    policy.initiateTimeoutMs = sDungeonLeadConfig.dungeonLeadPullInitiateTimeoutSeconds * IN_MILLISECONDS;
    policy.establishTimeoutMs = sDungeonLeadConfig.dungeonLeadPullEstablishTimeoutSeconds * IN_MILLISECONDS;
    policy.maxAttempts = uint8(sDungeonLeadConfig.dungeonLeadPullMaxAttempts);

    // (not while the stand row's unit cannot be attacked: the party fights its adds then, and a lull
    // between waves is no reset of the pack - DungeonLeadKernel::PackFightCounts)
    if (st.pullState == PullState::Established && DungeonLeadKernel::PackFightCounts(f.packEngaged, st.standHold))
        st.pullPackFought = true;

    // Boss facts for the brain (BossPrep / BossCombat) and its anchor.
    st.bossPackCurrent = pack.bossPack && f.pullablePack;
    st.bossEngaged = st.bossPackCurrent && f.packEngaged;
    if (st.bossPackCurrent && sighting.firstAlive)
    {
        DungeonBossStrategy const boss =
            DungeonPacks::BossStrategyFor(pack, sighting.firstAlive, sDungeonLeadConfig.dungeonLeadBossLeashRadius);
        st.bossTankX = boss.tankX;
        st.bossTankY = boss.tankY;
        st.bossTankZ = boss.tankZ;
        st.bossLeash = boss.leashRadius;
    }

    // Stand spot facts for the brain (the fight's anchor) and the walk: where the spot is, how far the
    // pack's unit stands from it, and whether the party waits for that unit because nobody can attack
    // it (UNIT_FLAG_NON_ATTACKABLE / UNIT_FLAG_NOT_SELECTABLE / UNIT_FLAG_IMMUNE_TO_PC: what
    // Unit::_IsValidAttackTarget refuses a player or a bot)
    st.standCurrent = pack.hasStand && f.pullablePack;
    st.standHold = false;
    if (st.standCurrent)
    {
        st.standX = pack.standX;
        st.standY = pack.standY;
        st.standZ = pack.standZ;
        Creature const* unit = sighting.firstAlive;
        st.standUnitYd = unit ? unit->GetHomePosition().GetExactDist(pack.standX, pack.standY, pack.standZ) : -1.f;
        st.standHold = unit && DungeonLeadKernel::StandHoldsParty(
                                   true, true,
                                   DungeonLeadKernel::BossAttackable(unit->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE),
                                                                     unit->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE),
                                                                     unit->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC)));
    }
    f.targetHeld = st.standHold;

    PullState const previous = st.pullState;
    PullState const next = DungeonLeadKernel::DecidePull(f, policy);
    bool const changed = next != previous;
    std::string waitReason;
    if (next == PullState::WaitingParty)
    {
        waitReason = std::string("reason=") + DungeonLeadKernel::ToString(ready.status);
        if (Player* who = party.Member(ready.offender))
            waitReason += " (" + who->GetName() + ")";
    }
    else if (next == PullState::WaitingPatrol)
    {
        if (!st.pullPatrolSince)
            st.pullPatrolSince = getMSTime();
        if (patrol)
            waitReason = "patrol=" + patrol->GetName() + " spawn=" + std::to_string(patrol->GetSpawnId()) +
                         " dist=" + std::to_string(int(target->GetExactDist(patrol)));
    }
    SetPullState(botAI, st, pack, next, waitReason);

    switch (next)
    {
        case PullState::Initiating:
            if (changed)
            {
                ++st.pullAttempts;
                st.bossOpenOrderTs = getMSTime();
                // Trash: a ranged pull from here - the tank stays at this spot ("pull back") and the
                // fight comes to it, away from the room's other packs, which a fight inside joins
                // through creature assistance (10 yd, every 3 s). The boss itself is fought at its
                // home, so it is attacked - unless its row names a stand spot to fight it from.
                // (a row with a stand spot is pulled from the spot like trash, boss or not)
                bool const bossTarget = pack.bossPack && !pack.hasStand && target && IsPackMember(pack, target);
                char const* how = "attack";
                bool ordered = false;
                if (sDungeonLeadConfig.dungeonLeadRangedPull && !bossTarget)
                {
                    ordered = botAI->DoSpecificAction("pull rti target", Event(), /*silent*/ true);
                    how = "ranged";
                }
                // A row with a stand spot has no melee fallback: an attack order sends the tank and the
                // melee into the unit the spot keeps the party away from. A refused ranged pull (or
                // RangedPull off) is a failed try - DecidePull goes to Failed and the retry rounds.
                if (!ordered && !pack.hasStand)
                {
                    ordered = botAI->DoSpecificAction("attack rti target", Event(), /*silent*/ true);
                    how = "attack";
                }
                st.pullOrderRefused = !ordered;
                // a ranged order where the leader waits (not at a stand spot) is watched, and ended early when
                // the tank would stand idle or a member is attacked (DungeonLeadKernel::DecidePullEnd)
                if (ordered && !strcmp(how, "ranged") && holdCovers && !pack.hasStand)
                    ArmPullEnd(bot, /*own*/ false);
                // where the leader stands when the pull is ordered, to see whether it stays there (pull_stay)
                st.openerTs = getMSTime();
                st.openerX = bot->GetPositionX();
                st.openerY = bot->GetPositionY();
                st.openerZ = bot->GetPositionZ();
                st.openerMaxDist = 0.f;
                st.openerAccepted = ordered;
                st.openerHow = how;
                st.openerName = pack.name;
                // What the attack order saw - upstream's Attack() refuses silently (line of sight,
                // friendly, dead, ...), so record the facts it checks next to whether it took.
                std::string detail = pack.name + " attempt=" + std::to_string(st.pullAttempts) +
                                     " order=" + (ordered ? "accepted" : "refused") + " how=" + how;
                if (target)
                    detail += " dist=" + std::to_string(int(bot->GetDistance(target))) +
                              " los=" + std::to_string(bot->IsWithinLOSInMap(target)) +
                              " attackable=" + std::to_string(bot->IsValidAttackTarget(target)) +
                              " skull=" + std::to_string(f.targetMarked);
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} pulling #{} {}", bot->GetName(), pack.id, detail);
                DungeonLead::RecordEvent(botAI, "pull_start", detail);
            }
            break;
        case PullState::Established:
            if (changed)
            {
                st.pullAttempts = 0;  // a fight happened - failures are counted per failed try only
                st.pullPatrolSince = 0;
                st.pullPackFought = DungeonLeadKernel::PackFightCounts(f.packEngaged, st.standHold);
                DungeonLead::RecordEvent(botAI, "pull_established",
                                         pack.name + " target=" + (target ? target->GetName() : "?") +
                                             " pack_engaged=" + std::to_string(f.packEngaged));
            }
            break;
        case PullState::Approaching:
            if (changed && st.pullPackFought)
            {
                // the fight ended with the pack itself still standing: it reset
                st.pullPackFought = false;
                ++st.pullFights;
                DungeonLead::RecordEvent(botAI, "pack_reset", pack.name + " count=" + std::to_string(st.pullFights));
            }
            if (changed && st.pullFights >= kMaxPackResets)
            {
                DungeonRouteStep const& step = route->steps[st.stepIndex];
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} #{} {} reset {} times",
                         bot->GetName(), pack.id, pack.name, st.pullFights);
                if (DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::PullPlanning,
                                               pack.bossPack ? DungeonFailureReason::BossEvade
                                                             : DungeonFailureReason::ObjectiveTimeout,
                                               "reset_too_often"))
                    return;  // session stopped
            }
            break;
        case PullState::Failed:
        {
            if (!changed)
                break;
            // A pull that never got its mark placed is a failed try too (attempts otherwise count
            // only from Initiating) - without this a marking that keeps timing out loops forever.
            if (previous == PullState::Marking || previous == PullState::Approaching ||
                previous == PullState::WaitingParty)
                ++st.pullAttempts;
            st.pullNoSightSince = 0;  // the next try gets its own time (it failed at once)
            DungeonLead::RecordEvent(botAI, "pull_failed", pack.name + " attempt=" + std::to_string(st.pullAttempts) +
                                                               " from=" + DungeonLeadKernel::ToString(previous));
            if (st.pullAttempts < policy.maxAttempts)
                break;  // DecidePull goes back to Approaching for another attempt

            // Out of attempts: the objective failure policy decides - skip optional content, retry
            // or stop on a boss. Never a silent route advance.
            DungeonRouteStep const& step = route->steps[st.stepIndex];
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} #{} {}: {} failed pull(s)",
                     bot->GetName(), pack.id, pack.name, st.pullAttempts);
            if (DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::PullPlanning,
                                           pack.bossPack ? DungeonFailureReason::BossEvade
                                                         : DungeonFailureReason::ObjectiveTimeout,
                                           "pull_failed"))
                return;  // session stopped
            break;
        }
        default:
            break;
    }
    // The failure of the last try moved the route on (FailObjective skips the step): what follows belongs to
    // the row that was left. The next pass is of the new step; the published holds of the old row run out.
    if (st.stepIndex != stepBefore)
    {
        PublishBossHold(bot, group, {});
        ReleaseLeaderHold(bot);
        return;
    }
    UpdateBossOpen(botAI, st, pack, group, next, target, sighting);
    UpdateLeaderHold(botAI, st, pack, next, target, sighting, f, policy);
    LookAtPullStay(botAI, st, next == PullState::None || next == PullState::Failed, target);
}

bool DungeonPullController::BossOpenLive(Player* bot)
{
    if (!bot)
        return false;
    std::lock_guard<std::mutex> lock(g_bossHoldMtx);
    auto const it = g_bossHolds.find(bot->GetGUID().GetRawValue());
    return it != g_bossHolds.end() && DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second.second, getMSTime()));
}

bool DungeonPullController::LeaderHoldLive(Player* leader)
{
    if (!leader)
        return false;
    std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
    auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
    return it != g_leaderHolds.end() && DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second.ts, getMSTime()));
}

bool DungeonPullController::BossOpenHolds(Player* bot, Unit const* target)
{
    if (!bot || !target)
        return false;
    bool held = false;
    {
        std::lock_guard<std::mutex> lock(g_bossHoldMtx);
        auto const it = g_bossHolds.find(bot->GetGUID().GetRawValue());
        if (it != g_bossHolds.end() && DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second.second, getMSTime())))
            held = std::find(it->second.first.begin(), it->second.first.end(), target->GetGUID().GetRawValue()) !=
                   it->second.first.end();
    }
    return DungeonLeadKernel::BossOpenBlocksAttack(held, target->GetVictim() != nullptr);
}

bool DungeonPullController::LeaderHolds(Player* leader, Unit const* target)
{
    if (!leader || !target)
        return false;
    bool held = false, standRow = false;
    {
        std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
        auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
        if (it != g_leaderHolds.end() && DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second.ts, getMSTime())))
        {
            held = std::find(it->second.units.begin(), it->second.units.end(), target->GetGUID().GetRawValue()) !=
                   it->second.units.end();
            standRow = it->second.stand;
        }
    }
    if (!held)
        return false;
    // a creature that already attacks the party is engaged wherever it stands
    bool attacksParty = false;
    if (Unit* victim = target->GetVictim())
        if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
            attacksParty = victimPlayer == leader || leader->IsInSameGroupWith(victimPlayer);
    // a member that fights something right now (a patrol on the healer) needs the tank elsewhere - not at a
    // stand row, whose den the tank must not charge for a fight elsewhere
    bool const memberFights = !standRow && AnyMemberFightsLive(leader);
    if (!DungeonLeadKernel::LeaderHoldBlocksAttack(held, leader->IsInCombat(), attacksParty, memberFights, standRow))
        return false;
    std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
    auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
    if (it != g_leaderHolds.end())
        ++it->second.blocked;
    return true;
}

bool DungeonPullController::TryOwnRangedPull(PlayerbotAI* botAI, Unit* target, char const*& why)
{
    why = "";
    Player* bot = botAI->GetBot();
    if (!target || !DungeonLead::HasSession(botAI))
        return false;
    bool const heroic = bot->GetMap() && bot->GetMap()->IsHeroic();
    if (!DungeonLeadKernel::OwnRangedPullCovers(sDungeonLeadConfig.dungeonLeadOwnRangedPull, heroic))
        return false;

    DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    Creature const* creature = target->ToCreature();
    PullStrategy* strategy = PullStrategy::Get(botAI);

    DungeonLeadKernel::OwnPullHowFacts f;
    f.mode = sDungeonLeadConfig.dungeonLeadOwnRangedPull;
    f.heroicMap = heroic;
    f.rowUnit = creature && route && InCurrentRow(*route, st, creature);
    // a unit that beats the party already, a fight that is on, a member fighting something: the stock attack
    // (the tank engages it, wherever it stands)
    bool attacksParty = false;
    if (Unit* victim = target->GetVictim())
        if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
            attacksParty = victimPlayer == bot || bot->IsInSameGroupWith(victimPlayer);
    f.engaged = attacksParty || bot->IsInCombat() || AnyMemberFightsLive(bot);
    f.busy = strategy && (strategy->IsPullPendingToStart() || strategy->HasPullStarted());
    f.isTank = PlayerbotAI::IsTank(bot);
    f.canPull = creature && strategy && strategy->CanDoPullAction(target);
    f.inSight = bot->IsWithinLOSInMap(target);
    f.msSinceFailed = OwnPullFailedMs(bot);

    DungeonLeadKernel::OwnPullHow const verdict = DungeonLeadKernel::DecideOwnPullHow(f);
    if (!DungeonLeadKernel::OwnPullRecorded(verdict))
        return false;  // the stock attack in a case the setting does not concern: nothing to say
    why = DungeonLeadKernel::ToString(verdict);
    if (verdict != DungeonLeadKernel::OwnPullHow::Ranged)
        return false;  // the stock attack follows at once, and NoteOwnAttack records it

    // "pull my target" takes the unit from an event whose source is "attack anything"
    bool const ordered = botAI->DoSpecificAction("pull my target", Event("attack anything", target->GetGUID()), /*silent*/ true);
    NoteOwnPullOrder(bot, ordered);
    if (!ordered)
    {
        why = "refused";
        return false;
    }
    ArmPullEnd(bot, /*own*/ true);
    // the damage dealers and the healer stay back until the pack has the tank as its victim, for a few seconds
    std::vector<uint64> const pack = OwnPullPack(bot, target);
    PublishBossHold(bot, bot->GetGroup(), pack, DungeonLeadKernel::kOwnPullHoldMs);
    BeginOwnPullRecord(bot, target, "ranged", "ranged", true, uint32(pack.size()));
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} pulls {} at range ({} yd, {} unit(s) held from the party)",
             bot->GetName(), target->GetName(), int(bot->GetDistance(target)), pack.size());
    return true;
}

void DungeonPullController::NoteOwnAttack(PlayerbotAI* botAI, Unit* target, char const* why, bool accepted)
{
    if (!target || !why || !*why)
        return;
    BeginOwnPullRecord(botAI->GetBot(), target, "attack", why, accepted, 0);
}

void DungeonPullController::ForgetLeader(ObjectGuid leader)
{
    uint64 const key = leader.GetRawValue();
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        g_ownPulls.erase(key);
    }
    {
        std::lock_guard<std::mutex> lock(g_pullEndMtx);
        g_pullEnds.erase(key);
    }
    std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
    g_leaderHolds.erase(key);
}
