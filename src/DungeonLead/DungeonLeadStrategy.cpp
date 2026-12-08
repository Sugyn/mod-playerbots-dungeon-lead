/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonLeadStrategy.h"

#include "Action.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "Timer.h"
#include "MotionMaster.h"
#include "Creature.h"
#include "DungeonPartyState.h"
#include "DungeonPullController.h"
#include "DungeonRunBack.h"
#include "DungeonTelemetryV2.h"
#include "DungeonSimPlayer.h"
#include "Playerbots.h"

namespace
{
    // The first refusal of a pickup (per unit and fight) is written with what it was about: the
    // target, the member it was beating, how that member and the tank stood, and what the chase
    // rule without bounds (follow any mob beating a member) would have done. Written from the
    // bot's own update; the ledger behind it has its own lock, and what happens to the hold
    // afterwards is reported by the guard pass (DungeonLead::ObserveCombatEvidence). Evidence
    // only: nothing here changes the refusal.
    void RecordPickupHold(PlayerbotAI* botAI, DungeonLeadState& st, Unit* target, DungeonLeadKernel::LeashFacts const& leash,
                          float leashRadius)
    {
        Player* bot = botAI->GetBot();
        Creature* c = target->ToCreature();
        Unit* victim = target->GetVictim();
        Player* victimPlayer = victim ? victim->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
        bool const beatsMember = leash.targetAttackingParty && victimPlayer;
        bool const runningForHelp =
            c && c->IsInCombat() &&
            (c->HasUnitState(UNIT_STATE_FLEEING) || c->GetMotionMaster()->GetCurrentMovementGeneratorType() == ASSISTANCE_MOTION_TYPE);
        uint32 const now = getMSTime();
        // a refusal before the fight's units were seen belongs to the fight that is about to be numbered
        uint32 const fightId = st.fightUnits.empty() ? st.fightId + 1 : st.fightId;
        bool first;
        {
            std::lock_guard<std::mutex> lock(st.holdBook->mtx);
            first = st.holdBook->ledger.Note(target->GetGUID().GetRawValue(), c ? c->GetEntry() : 0, target->GetName(),
                                             beatsMember ? victimPlayer->GetGUID().GetRawValue() : 0,
                                             beatsMember ? victimPlayer->GetName() : std::string(), fightId, now);
        }
        if (!first)
            return;
        DungeonLeadKernel::JsonLine j;
        j.Num("fight_id", fightId)
            .Str("why", leash.targetAttackingParty ? "pickup" : "leash")
            .Str("unit", target->GetName())
            .Num("entry", uint32_t(c ? c->GetEntry() : 0))
            .Num("unit_health_pct", uint32_t(target->GetHealthPct()))
            .Num("dist_anchor", leash.targetDistFromAnchor)
            .Num("pickup_radius", sDungeonLeadConfig.dungeonLeadPickupRadius)
            .Num("leash_radius", leashRadius)
            .Bool("fleeing", runningForHelp)
            .Bool("unbounded_chase_would_follow", DungeonLeadKernel::UnboundedChaseFollows(leash, runningForHelp, leashRadius))
            .Num("tank_health_pct", uint32_t(bot->GetHealthPct()))
            .Str("tank_target", bot->GetVictim() ? bot->GetVictim()->GetName() : std::string());
        if (beatsMember)
        {
            j.Str("victim", victimPlayer->GetName())
                .Str("victim_role", PlayerbotAI::IsTank(victimPlayer)   ? "tank"
                                    : PlayerbotAI::IsHeal(victimPlayer) ? "healer"
                                                                        : "dps")
                .Bool("victim_is_tank", victimPlayer == bot)
                .Num("victim_health_pct", uint32_t(victimPlayer->GetHealthPct()))
                .Num("victim_dist_tank", victimPlayer == bot ? 0.0f : bot->GetExactDist(victimPlayer));
        }
        DungeonLead::RecordEventV2(botAI, "pickup_hold", j.Done());
    }
}

void DungeonLeadStrategy::InitTriggers(std::vector<TriggerNode*>& triggers)
{
    // below "attack anything" (4.0, from grind) and food/drink (4.1/4.2): fight and eat first, walk on after
    triggers.push_back(new TriggerNode("dungeon lead idle", { NextAction("dungeon lead next", 3.5f) }));
    triggers.push_back(new TriggerNode("dungeon lead boss near", { NextAction("dungeon lead mark", 15.0f) }));  // > ACTION_NORMAL (mark rti), boss keeps the skull over a low-HP add
    triggers.push_back(new TriggerNode("dungeon lead left instance", { NextAction("dungeon lead stop", 9.0f) }));
    // "often" fires regardless of combat state - unlike "dungeon lead idle" above, which must not
    // fire mid-fight. A stale CC mark needs releasing *during* combat (the marked target staying
    // alive and fighting keeps everyone flagged in combat, so gating this on !IsInCombat() would
    // mean it can never run in exactly the situation that created the problem).
    triggers.push_back(new TriggerNode("often", { NextAction("dungeon lead cc watch", ACTION_NORMAL) }));
}

void DungeonLeadStrategy::InitMultipliers(std::vector<Multiplier*>& multipliers)
{
    multipliers.push_back(new DungeonLeadMultiplier(botAI));
}

namespace
{
    // Whether the leader's own pull (the grind strategy's "attack anything") is held back for the
    // target it has chosen: too far from the leader, the party is waiting at a talk NPC, or the target
    // evades or evaded a moment ago, and the target is not beating the party already
    // (DungeonLeadKernel::DecideOwnPull). Said once every ten seconds.
    bool OwnPullHeld(PlayerbotAI* botAI, DungeonLeadState const& st, Action* action)
    {
        Player* bot = botAI->GetBot();
        Unit* target = action->GetTarget();
        if (!target)
            return false;
        DungeonLeadKernel::OwnPullFacts facts;
        facts.targetYd = bot->GetExactDist(target);
        facts.reachYd = sDungeonLeadConfig.dungeonLeadPullRange;
        // a creature that is already beating the party is engaged wherever it stands
        if (Unit* victim = target->GetVictim())
            if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
                facts.attacksParty = victimPlayer == bot || bot->IsInSameGroupWith(victimPlayer);
        // a unit that evades, or evaded right after the party engaged it a moment ago, is not pulled
        facts.evade = DungeonLead::EvadeVerdictFor(bot, st, target);
        if (DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr)
            if (st.stepIndex < route->steps.size())
            {
                DungeonRouteStep const& step = route->steps[st.stepIndex];
                facts.talkNpcNear = step.kind == DungeonRouteKind::Talk && step.entry &&
                                    bot->FindNearestCreature(step.entry, DungeonLeadKernel::kTalkNpcHoldYd, /*alive*/ true);
                // the step's fight is opened from its stand spot by the pull controller, not by a pull of the leader's own
                facts.standStep = step.hasStand;
            }
        DungeonLeadKernel::OwnPull const verdict = DungeonLeadKernel::DecideOwnPull(facts);
        if (verdict == DungeonLeadKernel::OwnPull::Allowed)
            return false;
        DungeonLeadState& mine = sDungeonRouteMgr.State(bot->GetGUID());
        if (!mine.lastOwnPullHoldTs || GetMSTimeDiffToNow(mine.lastOwnPullHoldTs) > 10000)
        {
            mine.lastOwnPullHoldTs = getMSTime();
            DungeonLead::RecordEventV2(botAI, "pull_gate",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("why", DungeonLeadKernel::ToString(verdict))
                                           .Str("target", target->GetName())
                                           .Num("dist", facts.targetYd)
                                           .Num("reach", facts.reachYd)
                                           .Done());
        }
        return true;
    }
}

float DungeonLeadMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;

    std::string const name = action->getName();

    // The leader waits for the controller's pull: its own opening actions are not made on the units of a row
    // the controller works, until it has ordered the pull or a fight has begun
    // (DungeonPullController::LeaderHolds). Anything else about the action is decided below as before.
    // (a live hold is asked for first: the action's target is worked out only while there is one)
    if (DungeonLeadKernel::IsLeaderOpeningAction(name) && DungeonLead::HasSession(botAI) &&
        DungeonPullController::LeaderHoldLive(botAI->GetBot()))
    {
        Unit* held = action->GetTarget();
        if (held && DungeonPullController::LeaderHolds(botAI->GetBot(), held))
            return 0.0f;
    }

    // The leash and the pull gate belong to a session: a bot that carries the strategy without one
    // (see DungeonLead::SweepOrphanStrategies) is left to its stock behaviour.
    bool const leashAction = name == "reach melee" || name == "reach spell";
    bool const pullAction = name == "attack anything" || name == "pull my target" || name == "pull rti target";
    if ((leashAction || pullAction) && !DungeonLead::HasSession(botAI))
        return 1.0f;

    // Combat leash: don't chase a target that has left the area the fight began in.
    if (leashAction)
    {
        Player* bot = botAI->GetBot();
        DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
        Unit* target = action->GetTarget();
        float targetDist = 0.0f, victimDist = 0.0f;
        bool victimInParty = false, victimIsTank = false;
        if (target)
        {
            targetDist = target->GetExactDist(st.anchorX, st.anchorY, st.anchorZ);
            Unit* victim = target->GetVictim();
            Player* victimPlayer = victim ? victim->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
            victimInParty = victimPlayer && (victimPlayer == bot || bot->IsInSameGroupWith(victimPlayer));
            victimIsTank = victimPlayer == bot;
            if (victimInParty && !victimIsTank)
                victimDist = bot->GetExactDist(victimPlayer);
        }
        DungeonLeadKernel::LeashFacts const leash = DungeonLeadKernel::MakeLeashFacts(
            st.anchorSet, bot->IsInCombat(), target != nullptr, targetDist, victimInParty, victimIsTank, victimDist);
        float const radius = st.anchorRadius > 0.f ? st.anchorRadius : sDungeonLeadConfig.dungeonLeadCombatLeashRadius;
        if (DungeonLeadKernel::ChaseAllowed(leash, radius, sDungeonLeadConfig.dungeonLeadPickupRadius))
            return 1.0f;
        if (!st.lastLeashLogTs || GetMSTimeDiffToNow(st.lastLeashLogTs) > 5000)
        {
            st.lastLeashLogTs = getMSTime();
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} leash: not chasing {} ({:.0f} yd from the combat anchor)",
                     bot->GetName(), target->GetName(), leash.targetDistFromAnchor);
            DungeonLead::RecordEvent(botAI, "leash_hold",
                                     target->GetName() + " dist=" + std::to_string(int(leash.targetDistFromAnchor)) +
                                         (leash.targetAttackingParty ? " why=pickup" : " why=leash"));
        }
        RecordPickupHold(botAI, st, target, leash, radius);
        return 0.0f;
    }

    // Walking on is the brain's decision alone (the route walk runs only in Travelling). What is
    // gated here is "grind"'s own pull actions, which nothing else would stop: the tank could be
    // holding for the party yet open a fight the moment something wandered into range. They follow
    // the brain's state (no new fight while waiting, recovering, ...) and the pull readiness.
    // The session's player lies dead within the leash (DungeonLead::HoldForPlayer): the leader does not
    // follow it - to the corpse, into the next pack - and opens no pull. A fight that is running goes on.
    // Seen as of now, not as of the last guard pass: evaluated like the pull gate below, and only
    // when the master is dead, which keeps it cheap.
    if (name == "follow")
    {
        Player* bot = botAI->GetBot();
        if (!sDungeonRouteMgr.HasState(bot->GetGUID()))
            return 1.0f;
        DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
        Player* master = botAI->GetMaster();
        bool const holding =
            master && master != bot && !master->IsAlive() && DungeonLead::PlayerHoldNow(st, DungeonPartyState::Evaluate(botAI));
        return DungeonLeadKernel::HoldBlocksFollow(holding, bot->IsInCombat()) ? 0.0f : 1.0f;
    }

    if (!pullAction)
        return 1.0f;

    DungeonLeadState const& st = sDungeonRouteMgr.State(botAI->GetBot()->GetGUID());
    if (st.paused || st.playerHold || !DungeonLeadKernel::StateAllowsNewPull(st.state))
        return 0.0f;
    DungeonPartySnapshot const snap = DungeonPartyState::Evaluate(botAI);
    if (DungeonPartyState::Readiness(snap, DungeonLeadKernel::ReadyPurpose::Pull).status !=
        DungeonLeadKernel::ReadyStatus::Ready)
        return 0.0f;
    if (name == "attack anything" && OwnPullHeld(botAI, st, action))
        return 0.0f;
    return 1.0f;
}

void DungeonLeadRunBackStrategy::InitMultipliers(std::vector<Multiplier*>& multipliers)
{
    multipliers.push_back(new DungeonLeadRunBackMultiplier(botAI));
}

float DungeonLeadRunBackMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;
    std::string const name = action->getName();
    // The tank opens a boss fight: a damage dealer or healer does not attack the boss row's unit before
    // the leader has engaged it (DungeonPullController::BossOpenHolds)
    if (name == "dps assist")
    {
        if (!DungeonPullController::BossOpenLive(botAI->GetBot()))
            return 1.0f;
        Unit* target = action->GetTarget();
        return target && DungeonPullController::BossOpenHolds(botAI->GetBot(), target) ? 0.0f : 1.0f;
    }
    // ... and a melee damage dealer does not run in to the pack while it is on its way to the tank: the
    // same hold (a row's pull, the leader's own ranged pull), in heroic dungeons only, for the few seconds
    // the hold lasts (no live hold, a creature with a victim, a published hold not refreshed for 5 s: none)
    if (name == "reach melee")
    {
        Player* bot = botAI->GetBot();
        if (!bot->GetMap() || !bot->GetMap()->IsHeroic() || !DungeonPullController::BossOpenLive(bot))
            return 1.0f;
        Unit* target = action->GetTarget();
        return target && DungeonPullController::BossOpenHolds(bot, target) ? 0.0f : 1.0f;
    }
    bool const release = name == "auto release" || name == "repop";
    bool const corpseRun = name == "find corpse" || name == "spirit healer" || name == "revive from corpse";
    bool const follow = name == "follow";
    if (!release && !corpseRun && !follow)
        return 1.0f;
    // A simulated player (test tool) releases when its script says so, as a player decides.
    if ((release || corpseRun) && DungeonLead::SimPlayerHoldsRelease(botAI->GetBot()))
        return 0.0f;
    DungeonLead::RunBackGate const gate = DungeonLead::RunBackGateFor(botAI->GetBot());
    if (!gate.inSession)
        return 1.0f;
    if (follow)  // the walk order moves it now - unless it found no navmesh path (follow may still)
        return DungeonLeadKernel::FollowWaits(gate.phase, gate.onInstanceMap, gate.walkHasPath) ? 0.0f : 1.0f;
    // The session releases the bot itself, once nobody can resurrect it in place.
    if (release)
        return 0.0f;
    return DungeonLeadKernel::RunBackOwnsGhost(gate.phase, gate.onInstanceMap) ? 0.0f : 1.0f;
}
