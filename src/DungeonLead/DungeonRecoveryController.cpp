/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonRecoveryController.h"
#include "CellImpl.h"
#include "Creature.h"

#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonPack.h"
#include "DungeonPartyState.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "DungeonTelemetryV2.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Log.h"
#include "MotionMaster.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "Timer.h"

#include <algorithm>
#include <cmath>
#include <list>

using DungeonLeadKernel::LeadState;
using DungeonLeadKernel::RecoveryReason;
using DungeonLeadKernel::RecoveryStep;

namespace
{
    // A straggler usually just catches up: only walk back to it once it has stayed behind this long.
    constexpr uint32 kRegroupGraceMs = 8000;

    bool IsBotMember(Player* p)
    {
        return DungeonLead::IsBotActor(p);
    }

    // Ends the combat of every bot of the party that has no enemy left (DungeonLeadKernel::EndsStaleCombat) and says what held
    // it. Returns how many.
    uint32 EndStaleCombat(PlayerbotAI* botAI, bool escalated)
    {
        Player* bot = botAI->GetBot();
        Group* group = bot->GetGroup();
        uint32 ended = 0;
        DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
        DungeonRoute const* const route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        for (GroupReference* ref = group ? group->GetFirstMember() : nullptr; ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || m->GetMap() != bot->GetMap())
                continue;
            auto const& refs = m->GetCombatManager().GetPvECombatRefs();
            if (refs.empty())
                continue;
            DungeonLeadKernel::StaleCombatFacts f;
            f.isBot = IsBotMember(m);
            f.alive = m->IsAlive();
            f.inCombat = m->IsInCombat();
            f.fightsEnemy = f.inCombat && DungeonPartyState::MemberFightsEnemy(bot, m);
            f.escalated = escalated;
            f.holdersFar = true;
            for (auto const& [guid, combat] : refs)
            {
                Unit* other = combat->GetOther(m);
                if (!other || !other->IsAlive())
                    continue;
                bool const near = DungeonLeadKernel::EnemyCounts(other->IsInMap(m), m->GetDistance(other));
                Creature* creature = other->ToCreature();
                bool const boss = creature &&
                                  (creature->IsDungeonBoss() || (route && DungeonPacks::IsRouteBossUnit(*route, creature))) &&
                                  !DungeonLeadKernel::StuckIgnored(st.stuckIgnored, creature->GetGUID().GetRawValue());
                Unit* victim = other->GetVictim();
                Player* attacked = victim ? victim->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
                if (attacked && group->IsMember(attacked->GetGUID()) && (near || !IsBotMember(attacked)))
                    f.fightsEnemy = true;
                f.holdersFar = f.holdersFar && !near && !boss;
                f.bossNear = f.bossNear || (near && boss);
            }
            if (!DungeonLeadKernel::EndsStaleCombat(f))
                continue;
            Unit* holder = refs.begin()->second->GetOther(m);
            Creature* creature = holder ? holder->ToCreature() : nullptr;
            DungeonLead::RecordEventV2(botAI, "stale_combat_ended",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("who", m->GetName())
                                           .Num("combat_refs", uint32_t(refs.size()))
                                           .Num("pvp_refs", uint32_t(m->GetCombatManager().GetPvPCombatRefs().size()))
                                           .Str("holder", holder ? holder->GetName() : "")
                                           .Num("holder_entry", uint32_t(holder ? holder->GetEntry() : 0))
                                           .Num("holder_spawn", uint32_t(creature ? creature->GetSpawnId() : 0))
                                           .Bool("holder_alive", holder && holder->IsAlive())
                                           .Num("holder_dist", holder && holder->IsInMap(m) ? m->GetDistance(holder) : -1.f)
                                           .Done());
            m->GetCombatManager().EndAllPvECombat();
            auto const it = std::find_if(st.staleCombatEnded.begin(), st.staleCombatEnded.end(),
                                         [&](auto const& p) { return p.first == m->GetGUID(); });
            if (it != st.staleCombatEnded.end())
                it->second = getMSTime();
            else
                st.staleCombatEnded.emplace_back(m->GetGUID(), getMSTime());
            ++ended;
        }
        return ended;
    }

    // The enemies that would take a member arriving alone at the leader's spot (DungeonLeadKernel::BringSpotDanger):
    // hostile, not fighting the party, and either in a fight already near the spot, or awake with an aggro distance
    // (against that member) that reaches the spot and a line of sight to it. `nearest` is the distance of the nearest
    // one, -1 when there is none.
    uint32 BringSpotDangers(Player* leader, Player* member, float& nearest)
    {
        nearest = -1.f;
        std::list<Unit*> units;
        float const range = DungeonLeadKernel::kBringSpotScanYd;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(leader, leader, range);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(leader, units, check);
        Cell::VisitObjects(leader, searcher, range);
        Group* group = leader->GetGroup();
        uint32 count = 0;
        for (Unit* unit : units)
        {
            Creature* c = unit->ToCreature();
            if (!c || !c->IsInWorld())
                continue;
            DungeonLeadKernel::BringSpotUnit u;
            u.alive = c->IsAlive();
            u.hostile = !c->IsPet() && !c->IsTotem() && !c->IsTrigger() && !c->IsCritter() && !c->IsCivilian() &&
                        c->GetReactState() != REACT_PASSIVE && c->IsHostileTo(leader) && leader->IsValidAttackTarget(c);
            // fighting the party: it attacks a member (or a member's pet), or a member attacks it
            if (Unit* victim = c->GetVictim())
            {
                Player* target = victim->ToPlayer();
                if (!target && victim->GetCharmerOrOwner())
                    target = victim->GetCharmerOrOwner()->ToPlayer();
                u.fightsParty = target && (target == leader || (group && target->GetGroup() == group));
            }
            if (!u.fightsParty && group)
                for (GroupReference* ref = group->GetFirstMember(); ref && !u.fightsParty; ref = ref->next())
                    if (Player* member = ref->GetSource(); member && member->GetMap() == c->GetMap())
                        u.fightsParty = member->GetVictim() == c;
            u.inCombat = c->IsInCombat();
            // (stunned, confused, fleeing, evading: the core does not look for anything to attack then)
            u.asleep = c->getStandState() == UNIT_STAND_STATE_SLEEP || c->HasUnitState(UNIT_STATE_SIGHTLESS);
            u.heightDiff = c->GetPositionZ() - leader->GetPositionZ();
            u.dist = leader->GetExactDist(c);
            // the attack distance reads the member's auras: a member on another map (MemberLost, or one in a far teleport with no map) is not read, the
            // leader stands in for it (same level range; only the distance matters here)
            u.attackDist = c->GetAttackDistance(member->FindMap() == leader->FindMap() ? member : leader);
            u.lineOfSight = !u.inCombat && !u.asleep && u.dist <= u.attackDist && c->IsWithinLOSInMap(leader);
            if (!DungeonLeadKernel::BringSpotDanger(u))
                continue;
            ++count;
            nearest = nearest < 0.f ? u.dist : std::min(nearest, u.dist);
        }
        return count;
    }

    // What needs recovering right now, and who it is about.
    // `pullHoldExpired`: the pull at the current pack has waited past kPullHoldStillMaxMs for a
    // member outside the soft range - that spread is a regroup here.
    RecoveryReason Observe(PlayerbotAI* botAI, DungeonPartySnapshot const& party, bool pullHoldExpired, Player*& who,
                           bool& byPlayer)
    {
        who = nullptr;
        byPlayer = false;
        Player* bot = botAI->GetBot();
        Group* group = bot->GetGroup();
        if (group && group->GetLeaderGUID() != bot->GetGUID())
            return RecoveryReason::LeadershipLost;

        DungeonLeadKernel::Readiness const r = DungeonPartyState::Readiness(party, DungeonLeadKernel::ReadyPurpose::Walk);
        bool healerAlive = false;
        if (r.status == DungeonLeadKernel::ReadyStatus::HealerUnavailable)
            for (size_t i = 0; i < party.facts.members.size(); ++i)
                if (party.facts.members[i].isHealerBySpec && party.facts.members[i].alive)
                {
                    healerAlive = true;
                    who = party.Member(int(i));
                }
        // No healer alive: the readiness result names nobody, but the recovery waits for the dead
        // healer - and must know it, to see that it is on its way back (RunBackActive below).
        if (r.status == DungeonLeadKernel::ReadyStatus::HealerUnavailable && !healerAlive)
            who = party.Member(DungeonLeadKernel::FindDeadHealer(party.facts));
        // MasterUnavailable/MasterTooFar carry no offender index (EvaluateReadiness reports -1 -
        // there is exactly one master, not a list to name an index into); name the master
        // explicitly instead, for the recovery_start/escalate/failed telemetry. This can resolve
        // to nullptr too (the master is offline) - every caller of `who` already handles that, and
        // neither reason is in the Escalate `movable` whitelist below, so a resolved master here
        // is never at risk of being teleported.
        if (!who && (r.status == DungeonLeadKernel::ReadyStatus::MasterUnavailable ||
                    r.status == DungeonLeadKernel::ReadyStatus::MasterTooFar))
            for (size_t i = 0; i < party.facts.members.size(); ++i)
                if (party.facts.members[i].isMaster)
                {
                    who = party.Member(int(i));
                    break;
                }
        if (!who)
            who = party.Member(r.offender);
        if (r.status == DungeonLeadKernel::ReadyStatus::Ready && pullHoldExpired)
        {
            DungeonLeadKernel::Readiness const pull =
                DungeonPartyState::Readiness(party, DungeonLeadKernel::ReadyPurpose::Pull);
            if (pull.status == DungeonLeadKernel::ReadyStatus::PartySpread)
            {
                who = party.Member(pull.offender);
                return RecoveryReason::PartyFragmented;
            }
        }
        byPlayer = r.byPlayer;
        return DungeonLeadKernel::RecoveryFor(r.status, healerAlive);
    }
}

bool DungeonRecoveryController::Update(PlayerbotAI* botAI, DungeonPartySnapshot const& party)
{
    Player* bot = botAI->GetBot();
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    uint32 const now = getMSTime();

    // The player's absence is timed on every pass, before any early return below: a fight, a
    // pause, the leader's death or a bot's run back must not stop the minute the player needs to be
    // back, nor let a new absence continue the clock of a finished one.
    DungeonLeadKernel::PresenceChange const presence = DungeonLeadKernel::ObservePlayerPresence(
        st.recovery, party.facts, DungeonPartyState::Policy(), now);
    if (presence.kind == DungeonLeadKernel::PresenceChange::Kind::Started)
        DungeonLead::RecordEventV2(
            botAI, "player_absence_start",
            DungeonLeadKernel::JsonLine()
                .Str("why", DungeonLeadKernel::ToString(presence.cause))
                .Num("distance", party.facts.master.sameMap ? double(party.facts.master.distance) : -1.0)
                .Str("state", DungeonLeadKernel::ToString(st.state))
                .Done());
    else if (presence.kind == DungeonLeadKernel::PresenceChange::Kind::Ended)
        DungeonLead::RecordEventV2(botAI, "player_absence_end",
                                   DungeonLeadKernel::JsonLine()
                                       .Num("ms", presence.awayMs)
                                       .Num("back_ms", DungeonLeadKernel::kPlayerBackMs)
                                       .Str("why", DungeonLeadKernel::ToString(presence.cause))
                                       .Str("how", "back_for_minute")
                                       .Str("state", DungeonLeadKernel::ToString(st.state))
                                       .Done());

    if (bot->IsAlive() && !st.paused && getMSTimeDiff(st.staleCombatEndTs, now) >= DungeonLeadKernel::kStaleCombatAgainMs)
    {
        st.staleCombatEndTs = now;
        EndStaleCombat(botAI, st.recovery.reason == RecoveryReason::PersistentWait && st.recovery.step == RecoveryStep::Escalate);
    }

    // Only between fights, with the leader alive: in combat the fight comes first, and the
    // leader's own death is WipeRecovery.
    // ... and a pull at the pack held for the party past its still-wait.
    bool const pullHoldExpired = DungeonLeadKernel::PullHoldExpired(
        st.pullState, st.pullStateTs ? GetMSTimeDiffToNow(st.pullStateTs) : 0);
    // the jump's start is held for the master (gone, or the hold for him): the 15-minute rule of his absence must still
    // end the run with his reason - the recovery then sees nothing but him (JumpRecoveryObserved), so it moves nobody
    bool const jumpWaitsForPlayer = st.jumpPhase == DungeonLeadKernel::JumpPhase::Jumping && !st.paused &&
                                    (st.playerHold || DungeonLeadKernel::MasterUnavailable(party.facts));
    bool const eligible = (st.state == LeadState::WaitingReady || st.state == LeadState::PostCombat ||
                           st.state == LeadState::Recovery ||
                           (pullHoldExpired && (st.state == LeadState::PrePull || st.state == LeadState::BossPrep))) &&
                          bot->IsAlive() && !st.paused &&
                          (st.jumpPhase != DungeonLeadKernel::JumpPhase::Jumping ||  // the party is going down a jump:
                           jumpWaitsForPlayer) &&  // only the wait for the player goes on (observed below)
                          !DungeonLead::MidJump(st, bot, now);  // or the leader is in its flight
    Player* who = nullptr;
    bool resourceByPlayer = false;
    // "The player is too far" from a leader that is not the party's position (dead, in the
    // graveyard's map, on its way back) is no recovery: see RecoveryObservedFor.
    RecoveryReason const observed = DungeonLeadKernel::RecoveryObservedFor(
        eligible ? DungeonLeadKernel::JumpRecoveryObserved(st.jumpPhase == DungeonLeadKernel::JumpPhase::Jumping,
                                                           Observe(botAI, party, pullHoldExpired, who, resourceByPlayer))
                 : RecoveryReason::None,
        party.facts);

    // A fight is not waiting: a recovery kept open through one starts its clocks over when the fight
    // is over (DungeonLeadKernel::RestartAfterFight), so a long fight cannot use up the windows or
    // the episode cap of a wait that began before it.
    if (DungeonLeadKernel::RestartAfterFight(st.recovery, DungeonLeadKernel::IsFightState(st.state), now))
        DungeonLead::RecordEventV2(botAI, "recovery_clock_restart",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("reason", DungeonLeadKernel::ToString(st.recovery.reason))
                                       .Str("state", DungeonLeadKernel::ToString(st.state))
                                       .Done());

    // An ordinary wait (eating, drinking, healing up) does not run through a fight: its clock would
    // be long past the abort mark when the fight ends. It starts afresh after the fight if still
    // needed.
    if (!eligible && DungeonLeadKernel::RecoveryClosesWhenIneligible(st.recovery.reason))
    {
        DungeonLeadKernel::ObserveRecovery(st.recovery, RecoveryReason::None, getMSTime());
        st.escalationDeferSince = 0;
        return true;
    }

    // In combat etc. (not eligible) an open recovery is kept as it is, and its clocks run on. Once
    // the session is walking on again, whatever it was is resolved.
    if (!eligible && observed == RecoveryReason::None && st.state != LeadState::Travelling)
        return true;

    RecoveryReason const previous = st.recovery.reason;
    if (observed == RecoveryReason::None)
    {
        if (previous != RecoveryReason::None)
        {
            uint32 const ms = getMSTimeDiff(st.recovery.reasonSince, now);
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} recovery {} complete after {} ms", bot->GetName(),
                     DungeonLeadKernel::ToString(previous), ms);
            DungeonLead::RecordEvent(botAI, "recovery_complete",
                                     std::string(DungeonLeadKernel::ToString(previous)) + " ms=" + std::to_string(ms),
                                     DungeonLeadKernel::JsonLine()
                                         .Str("reason", DungeonLeadKernel::ToString(previous))
                                         .Num("ms", uint32_t(ms))
                                         .Done());
        }
        DungeonLeadKernel::ObserveRecovery(st.recovery, observed, now);
        st.escalationDeferSince = 0;
        st.bringHold = DungeonLeadKernel::GapClock();
        // The walk back to a straggler ends with the recovery: the spline would otherwise carry the
        // leader on to the straggler's old spot, possibly back behind a door it has passed.
        if (st.recoveryWalkBack)
        {
            st.recoveryWalkBack = false;
            if ((bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == ESCORT_MOTION_TYPE || bot->isMoving()) &&
                !DungeonLead::MidJump(st, bot, now))
            {
                bot->GetMotionMaster()->Clear();
                bot->StopMoving();
                DungeonLead::RecordEventV2(botAI, "recovery_walk_stopped",
                                           DungeonLeadKernel::JsonLine().Str("reason", DungeonLeadKernel::ToString(previous)).Done());
            }
        }
        return true;
    }

    // A new reason gets its own fresh window (it must not inherit an almost-expired timeout); the
    // episode as a whole stays capped - see DungeonLeadKernel::ObserveRecovery / DecideRecovery.
    if (DungeonLeadKernel::ObserveRecovery(st.recovery, observed, now, who ? who->GetGUID().GetRawValue() : 0))
    {
        st.bringHold = DungeonLeadKernel::GapClock();  // a new recovery does not continue an old hold
        std::string detail = std::string(DungeonLeadKernel::ToString(observed)) + " member=" + (who ? who->GetName() : "-");
        if (previous != RecoveryReason::None)
            detail += " after=" + std::string(DungeonLeadKernel::ToString(previous));
        if (st.recovery.relapse)
            detail += " relapse_after_ms=" + std::to_string(getMSTimeDiff(st.recovery.reasonSince, now));
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} recovery start: {}", bot->GetName(), detail);
        DungeonLead::RecordEvent(botAI, "recovery_start", detail,
                                 DungeonLeadKernel::JsonLine()
                                     .Str("reason", DungeonLeadKernel::ToString(observed))
                                     .Str("member", who ? who->GetName() : "")
                                     .Str("previous", previous != RecoveryReason::None ? DungeonLeadKernel::ToString(previous) : "")
                                     .Bool("relapse", st.recovery.relapse)
                                     .Done());
    }

    // A dead bot or a bot straggler comes back on foot (DungeonRunBack.cpp): a straggler gets a walk
    // order to the leader - every bot straggler beyond the hard range, not only the one named - and
    // the leader waits. While a bot is on its way back the recovery holds: the walk has its own
    // bound and its teleport fallback, so the recovery's clocks restart instead of escalating.
    // A bot that keeps falling behind is not walked back for ever: once it was brought to the leader
    // kMaxStragglerBroughtPerStep times on one route step, or kMaxStragglerBroughtPerRun times in the
    // run, the recovery runs its course and ends the run (below).
    auto const broughtOften = [&st](Player* p) {
        return DungeonLead::StragglerLimitOf(st, p->GetGUID().GetRawValue()) != DungeonLeadKernel::StragglerLimit::None;
    };
    // (Not for a bot walking back after a death: that walk has its own bound and its own count of
    // deaths, and the bring history of its time as a straggler says nothing about it.)
    bool const giveUpStraggler = observed == RecoveryReason::PartyFragmented && who && IsBotMember(who) &&
                                 broughtOften(who) && !DungeonLead::RunBackReturning(st, who);
    if (sDungeonLeadConfig.dungeonLeadRunBackOnFoot && observed == RecoveryReason::PartyFragmented && who &&
        IsBotMember(who) && who->IsAlive() && !giveUpStraggler)
    {
        DungeonLead::OrderStragglerWalk(botAI, st, who);
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* m = ref->GetSource();
                if (m && m != who && m != bot && IsBotMember(m) && m->IsAlive() && m->GetMap() == bot->GetMap() &&
                    bot->GetDistance(m) > sDungeonLeadConfig.dungeonLeadPartyHardRange)
                    DungeonLead::OrderStragglerWalk(botAI, st, m);
            }
    }
    // Members cut off from the leader (another level, or a way much longer than the straight
    // line) are ordered together: none of them comes by itself, and waiting one escalation window
    // per member would leave the leader standing for minutes. The walk order searches its way over
    // steep ground, which a bot's own path search leaves out, and ends when the member is no longer
    // cut off (DungeonLeadKernel::CutOffWalkDone), not at the soft range.
    if (sDungeonLeadConfig.dungeonLeadRunBackOnFoot && observed == RecoveryReason::PartyFragmented && !giveUpStraggler)
        for (size_t i : DungeonLeadKernel::CutOffOrderTargets(party.facts, DungeonPartyState::Policy()))
            if (Player* m = party.Member(int(i)); m && IsBotMember(m) && m->IsAlive())
                DungeonLead::OrderStragglerWalk(botAI, st, m, /*cutOff*/ true);
    if ((observed == RecoveryReason::PartyFragmented || observed == RecoveryReason::MemberDead) && !giveUpStraggler &&
        DungeonLead::RunBackActive(st, who))
    {
        st.recovery.reasonSince = now;
        st.recovery.episodeSince = now;
        st.recovery.step = RecoveryStep::Act;
        return true;
    }

    // A session a player started waits for its player (bounded by kPlayerWaitMaxMs of one absence,
    // not by the recovery windows; see PlayerWaitClock for the episode). Closing a resource wait
    // above does not end the absence: only the player's presence does (ObservePlayerPresence).
    bool const waitsForPlayer = DungeonLeadKernel::RecoveryWaitsForPlayer(
        observed, DungeonLeadKernel::SessionRequestedByPlayer(true, st.origin == DungeonLeadSessionOrigin::AutoCanary),
        party.facts.master, DungeonLeadKernel::LeaderIsReference(party.facts));
    uint32 const playerWaitMs = DungeonLeadKernel::PlayerWaitClock(st.recovery, waitsForPlayer, now);

    DungeonLeadKernel::RecoveryPolicy policy;
    policy.actMs = sDungeonLeadConfig.dungeonLeadRecoveryTimeoutSeconds * IN_MILLISECONDS;
    policy.escalateMs = sDungeonLeadConfig.dungeonLeadRecoveryEscalationSeconds * IN_MILLISECONDS;
    uint32 const msInReason = getMSTimeDiff(st.recovery.reasonSince, now);
    RecoveryStep step = DungeonLeadKernel::DecideRecovery(observed, msInReason,
                                                         getMSTimeDiff(st.recovery.episodeSince, now), policy);
    if (waitsForPlayer)
        step = DungeonLeadKernel::DecidePlayerWait(playerWaitMs);
    else if (DungeonLeadKernel::PlayerResourceWait(
                 observed, resourceByPlayer,
                 DungeonLeadKernel::SessionRequestedByPlayer(true, st.origin == DungeonLeadSessionOrigin::AutoCanary)))
        step = DungeonLeadKernel::DecidePlayerWait(msInReason);  // a real player's drink or mana: no recovery window ends the run
    bool const abortTurned =
        DungeonLeadKernel::AbortWaitsForEscalation(step == RecoveryStep::Abort, st.recovery.step == RecoveryStep::Escalate);
    if (abortTurned)
        step = RecoveryStep::Escalate;  // the clock ran on through a fight: still try the escalation once
    // A bot straggler that stands still is stuck: skip the walk back and bring it. The clock runs
    // across the recovery ending and starting again (the walk back clears it each time).
    if (observed == RecoveryReason::PartyFragmented && who && IsBotMember(who) && who->IsAlive())
    {
        if (who->GetGUID() != st.stragglerGuid || getMSTimeDiff(st.stragglerSeenTs, now) > DungeonLeadKernel::kStragglerClockStaleMs)
        {
            st.stragglerGuid = who->GetGUID();
            st.stragglerStillSince = who->isMoving() ? 0 : now;
        }
        else if (who->isMoving())
            st.stragglerStillSince = 0;
        else if (!st.stragglerStillSince)
            st.stragglerStillSince = now;
        st.stragglerSeenTs = now;
        uint32 const stillMs = st.stragglerStillSince ? getMSTimeDiff(st.stragglerStillSince, now) : 0;
        step = DungeonLeadKernel::EscalateStuckStraggler(step, observed, stillMs);
    }
    // The same bot brought to the leader again and again is not going to stay: give up instead of
    // looping (the run's own timeout is the only other bound).
    if (step == RecoveryStep::Escalate && observed == RecoveryReason::PartyFragmented && who && IsBotMember(who) &&
        broughtOften(who))
        step = RecoveryStep::Abort;
    bool const newStep = step != st.recovery.step;
    st.recovery.step = step;

    switch (step)
    {
        case RecoveryStep::Act:
            // Regroup: walk back toward the straggler until it is close enough to follow again.
            if (observed == RecoveryReason::PartyFragmented && who && who->GetMap() == bot->GetMap() &&
                msInReason >= kRegroupGraceMs &&
                bot->GetDistance(who) > sDungeonLeadConfig.dungeonLeadPartySoftRange && !bot->isMoving())
            {
                // Only along a real path: a plain MovePoint to a straggler the navmesh can't reach
                // can move the tank straight through rock. No path -> stay; the escalation brings
                // the straggler instead. Follow exactly the computed points: a MovePoint would path
                // again on its own and fall back to a straight line when that fails. Not from off
                // the mesh at all (FARFROMPOLY_START is not an accepted type).
                PathGenerator path(bot);
                path.CalculatePath(who->GetPositionX(), who->GetPositionY(), who->GetPositionZ());
                if (!(path.GetPathType() & ~(PATHFIND_NORMAL | PATHFIND_INCOMPLETE | PATHFIND_SHORT | PATHFIND_FARFROMPOLY_END)) &&
                    path.GetPath().size() > 1)
                {
                    G3D::Vector3 const& end = path.GetActualEndPosition();
                    // a partial path that is only a straight line to the straggler crosses whatever is between
                    bool const air = DungeonLead::PathHangsInAir(bot, path.GetPathType(), path.GetPath().size(), end,
                                                                 who->GetPositionX(), who->GetPositionY(),
                                                                 who->GetPositionZ());
                    if (!air && bot->GetExactDist(end.x, end.y, end.z) > 5.0f)
                    {
                        Movement::PointsArray points = path.GetPath();
                        bot->GetMotionMaster()->MoveSplinePath(&points);
                        st.recoveryWalkBack = true;
                    }
                }
            }
            break;
        case RecoveryStep::Escalate:
        {
            // (a hold that is open asks again on every tick, the step is kept)
            if (!DungeonLeadKernel::EscalationTicks(newStep, DungeonLeadKernel::GapClockOpen(st.bringHold, now)))
                break;
            // Never bring anyone to a leader that is itself off the ground (inside the rock): wait
            // for it to be put back on its feet (MoveRouteTo's last-good-spot move) and escalate
            // then.
            float const ground = bot->GetMapHeight(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() + 2.0f);
            bool const heightSaysOff = ground <= INVALID_HEIGHT + 1.0f || std::fabs(bot->GetPositionZ() - ground) > 5.0f;
            bool onNavmesh = false;
            if (heightSaysOff)
            {
                // a one-yard probe: a start position far from any navmesh polygon is flagged
                PathGenerator probe(bot);
                probe.CalculatePath(bot->GetPositionX() + 1.0f, bot->GetPositionY(), bot->GetPositionZ());
                onNavmesh = !(probe.GetPathType() & (PATHFIND_FARFROMPOLY_START | PATHFIND_NOPATH));
            }
            bool const offGround = DungeonLeadKernel::LeaderOffGround(heightSaysOff, onNavmesh);
            if (offGround && !st.escalationDeferSince)
                st.escalationDeferSince = getMSTime();
            uint32 const deferred = offGround ? GetMSTimeDiffToNow(st.escalationDeferSince) : 0;
            bool const haveLastGood = st.lastGoodSet && bot->GetExactDist(st.lastGoodX, st.lastGoodY, st.lastGoodZ) > 5.0f;
            DungeonLeadKernel::EscalationGate const gate = DungeonLeadKernel::DecideEscalationGate(offGround, deferred, haveLastGood);
            if (gate == DungeonLeadKernel::EscalationGate::Defer)
            {
                st.recovery.step = RecoveryStep::Act;  // try the escalation again next tick
                if (deferred < 2500)  // once per deferral, not every tick
                    DungeonLead::RecordEvent(botAI, "recovery_escalate_deferred",
                                             std::string(DungeonLeadKernel::ToString(observed)) + " leader_off_ground z=" +
                                                 std::to_string(int(bot->GetPositionZ())) + " ground=" + std::to_string(int(ground)));
                break;
            }
            if (gate == DungeonLeadKernel::EscalationGate::LeaderToLastGood)
            {
                std::string const back = "recovery from=(" + std::to_string(int(bot->GetPositionX())) + "," +
                                         std::to_string(int(bot->GetPositionY())) + "," + std::to_string(int(bot->GetPositionZ())) +
                                         ") ground=" + std::to_string(int(ground)) + " to=(" + std::to_string(int(st.lastGoodX)) +
                                         "," + std::to_string(int(st.lastGoodY)) + "," + std::to_string(int(st.lastGoodZ)) + ")";
                DungeonLead::RecordEvent(botAI, "leader_unstuck", back);
                bot->GetMotionMaster()->Clear();
                bot->NearTeleportTo(st.lastGoodX, st.lastGoodY, st.lastGoodZ, bot->GetOrientation());
                st.lastGoodSet = false;  // once; next time the escalation goes ahead
                st.escalationDeferSince = 0;
                st.recovery.step = RecoveryStep::Act;
                break;
            }
            st.escalationDeferSince = 0;
            // MasterUnavailable/MasterTooFar/PersistentWait are about the real player (or a
            // wait on one), never a bot - this enum-OR list must never grow to include them (or any
            // future human-only reason): it is the only thing standing between "escalate" and
            // actually teleporting a human player. Keep it an explicit allow-list of the two
            // bot-regroup reasons, not a deny-list of the human ones.
            bool const movable = who && IsBotMember(who) && who->IsAlive() &&
                                 (observed == RecoveryReason::PartyFragmented || observed == RecoveryReason::MemberLost);
            std::string detail = std::string(DungeonLeadKernel::ToString(observed)) + " member=" +
                                 (who ? who->GetName() : "-");
            if (movable)
            {
                // Not into enemies: a group that is awake near the leader and not fighting the party wakes at the
                // arrival of a lone member, who dies there (a revived healer over and over). Hold the escalation while
                // one is near, up to DungeonLeadKernel::kBringSpotWaitMaxMs, and look again next tick.
                float nearestEnemy = -1.f;
                uint32 const dangers = BringSpotDangers(bot, who, nearestEnemy);
                uint32 heldMs = 0;
                if (dangers > 0)
                {
                    heldMs = DungeonLeadKernel::ObserveGapClock(st.bringHold, now);
                    bool const partyFighting = bot->IsInCombat() || !st.fightUnits.empty();
                    // (the hold only uses the time before the abort; an abort that is due brings at once)
                    uint32 const msBeforeAbort = DungeonLeadKernel::MsBeforeAbort(
                        abortTurned, msInReason, getMSTimeDiff(st.recovery.episodeSince, now), policy);
                    if (DungeonLeadKernel::DecideBringSpot(partyFighting, dangers, heldMs, msBeforeAbort) ==
                        DungeonLeadKernel::BringSpotVerdict::Hold)
                    {
                        if (heldMs == 0)
                            DungeonLead::RecordEventV2(botAI, "bring_held",
                                                       DungeonLeadKernel::JsonLine()
                                                           .Str("reason", DungeonLeadKernel::ToString(observed))
                                                           .Str("who", who->GetName())
                                                           .Num("enemies", dangers)
                                                           .Num("nearest", nearestEnemy)
                                                           .Num("limit_ms", DungeonLeadKernel::kBringSpotWaitMaxMs)
                                                           .Done());
                        // the step stays Escalate: the recovery's clocks are not touched, and the next tick asks
                        // again (EscalationTicks); an abort the clocks decide is not turned into one more escalation
                        break;
                    }
                    detail += " enemies_near=" + std::to_string(dangers) + " held_ms=" + std::to_string(heldMs);
                }
                st.bringHold = DungeonLeadKernel::GapClock();
                detail += " action=brought_to_leader";
                if (observed == RecoveryReason::PartyFragmented)
                    DungeonLead::NoteStragglerBrought(st, who->GetGUID().GetRawValue());
                // A living bot outside the leader's map has no walk back; a straggler gets here only
                // after its walk orders: the fallback, with its reason.
                DungeonLead::TeleportMember(botAI, who, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(),
                                            bot->GetPositionZ(), bot->GetOrientation(),
                                            observed == RecoveryReason::MemberLost ? "other_map" : "escalation", "recovery");
                // Every other bot straggler too: bringing only the farthest leaves the next one
                // behind to run the same recovery out.
                if (observed == RecoveryReason::PartyFragmented)
                    if (Group* group = bot->GetGroup())
                        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                        {
                            Player* m = ref->GetSource();
                            if (m && m != who && m != bot && IsBotMember(m) && m->IsAlive() &&
                                m->GetMap() == bot->GetMap() &&
                                bot->GetDistance(m) > sDungeonLeadConfig.dungeonLeadPartyHardRange)
                            {
                                detail += " +" + m->GetName();
                                DungeonLead::TeleportMember(botAI, m, bot->GetMapId(), bot->GetPositionX(),
                                                            bot->GetPositionY(), bot->GetPositionZ(),
                                                            bot->GetOrientation(), "escalation", "recovery");
                            }
                        }
            }
            else
            {
                st.bringHold = DungeonLeadKernel::GapClock();
                st.staleCombatEndTs = now;
                uint32 const ended = observed == RecoveryReason::PersistentWait ? EndStaleCombat(botAI, true) : 0;
                detail += ended ? " action=stale_combat_ended bots=" + std::to_string(ended) : std::string(" action=none");
            }
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} recovery escalate: {}", bot->GetName(), detail);
            DungeonLead::RecordEvent(botAI, "recovery_escalate", detail);
            break;
        }
        case RecoveryStep::Abort:
        {
            std::string const detail = std::string(DungeonLeadKernel::ToString(observed)) + " member=" +
                                       (who ? who->GetName() : "-");
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} recovery failed ({}) - stopping the run (run={})",
                      bot->GetName(), detail, st.runId);
            // A bot brought to the leader again and again is the party that cannot be kept together,
            // not a missing player.
            DungeonLeadKernel::StragglerLimit const limit =
                observed == RecoveryReason::PartyFragmented && who && IsBotMember(who)
                    ? DungeonLead::StragglerLimitOf(st, who->GetGUID().GetRawValue())
                    : DungeonLeadKernel::StragglerLimit::None;
            DungeonLeadKernel::StragglerBrought brought;
            if (who)
                if (auto const it = st.stragglerBrought.find(who->GetGUID().GetRawValue()); it != st.stragglerBrought.end())
                    brought = it->second;
            st.outcome = DungeonRunOutcome::Failed;
            st.failureDomain = DungeonFailureDomain::Recovery;
            // player_missing only when the reason concerns the session's player (the master, or a member
            // that is no bot); a bot's reason is a recovery that timed out
            switch (DungeonLeadKernel::RecoveryFailureFor(observed, limit != DungeonLeadKernel::StragglerLimit::None,
                                                          who && !IsBotMember(who)))
            {
                case DungeonLeadKernel::RecoveryFailure::InternalInvariant:
                    st.failureReason = DungeonFailureReason::InternalInvariant;
                    break;
                case DungeonLeadKernel::RecoveryFailure::StragglerLimit:
                    st.failureReason = DungeonFailureReason::StragglerLimit;
                    break;
                case DungeonLeadKernel::RecoveryFailure::PlayerMissing:
                    st.failureReason = DungeonFailureReason::PlayerMissing;
                    break;
                case DungeonLeadKernel::RecoveryFailure::RecoveryTimeout:
                    st.failureReason = DungeonFailureReason::RecoveryTimeout;
                    break;
            }
            DungeonLead::RecordEvent(botAI, "recovery_failed", detail,
                                     DungeonLeadKernel::JsonLine()
                                         .Str("reason", DungeonLeadKernel::ToString(observed))
                                         .Str("member", who ? who->GetName() : "")
                                         .Bool("player_wait", waitsForPlayer)
                                         .Str("why", DungeonLeadKernel::ToString(st.recovery.absence.cause))
                                         .Num("away_ms", DungeonLeadKernel::PlayerAbsentMs(st.recovery, now))
                                         .Num("bound_ms", waitsForPlayer ? DungeonLeadKernel::kPlayerWaitMaxMs : uint32_t(0))
                                         .Str("straggler_limit", DungeonLeadKernel::ToString(limit))
                                         .Num("brought_step", DungeonLeadKernel::StragglerBroughtOnStep(brought, st.stepIndex))
                                         .Num("brought_run", brought.inRun)
                                         .Done());
            DungeonLead::RecordRunSummary(botAI, "recovery_failed");
            botAI->TellMasterNoFacing("Dungeon lead: can't recover (" + detail + "), stopping");
            DungeonLead::Stop(botAI, /*giveLeaderBack*/ observed != RecoveryReason::LeadershipLost);
            return false;
        }
        default:
            break;
    }
    return true;
}
