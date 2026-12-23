/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonLeadBrain.h"
#include "DungeonRunBack.h"

#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonPartyState.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "Playerbots.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "Timer.h"

#include <algorithm>
#include <cmath>

using DungeonLeadKernel::LeadState;
using DungeonLeadKernel::TransitionReason;

std::string DungeonLeadObjective::Describe() const
{
    if (!valid)
        return "none";
    if (type == DungeonRouteNodeType::End)
        return "end";
    return std::string(ToString(type)) + ":" + name + "@" + std::to_string(stepIndex);
}

DungeonLeadObjective DungeonLeadBrain::CurrentObjective(DungeonLeadState const& st)
{
    DungeonLeadObjective o;
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    if (!route)
        return o;
    o.valid = true;

    if (st.state == LeadState::WipeRecovery)
    {
        // the party gathers at the entrance (the run back walks the dead there)
        DungeonRouteMgr::Entrance e;
        o.type = DungeonRouteNodeType::Recovery;
        o.name = "entrance";
        if (sDungeonRouteMgr.GetEntrance(*route, e))
        {
            o.x = e.x;
            o.y = e.y;
            o.z = e.z;
        }
        return o;
    }

    DungeonRouteStep const* step = nullptr;
    if (st.state != LeadState::Completing && st.stepIndex < route->steps.size())
    {
        step = &route->steps[st.stepIndex];
        o.type = step->NodeType();
    }
    if (!step)
    {
        o.type = DungeonRouteNodeType::End;
        return o;
    }
    o.stepIndex = int32_t(step - route->steps.data());
    o.name = step->boss;
    o.x = step->x;
    o.y = step->y;
    o.z = step->z;
    return o;
}

void DungeonLeadBrain::TransitionTo(PlayerbotAI* botAI, DungeonLeadState& st, LeadState next,
                                    TransitionReason reason, std::string const& detail)
{
    // A fresh entry has no state yet; report it as such instead of as the default value.
    bool const fresh = st.stateSinceTs == 0;
    if (!fresh && st.state == next)
        return;

    char const* const from = fresh ? "none" : DungeonLeadKernel::ToString(st.state);
    uint32 const inStateMs = fresh ? 0 : GetMSTimeDiffToNow(st.stateSinceTs);
    st.state = next;
    st.stateSinceTs = getMSTime();
    if (!st.stateSinceTs)
        st.stateSinceTs = 1;  // 0 means "no state yet" above

    std::string line = std::string(from) + "->" + DungeonLeadKernel::ToString(next) + " reason=" +
                       DungeonLeadKernel::ToString(reason) + " after_ms=" + std::to_string(inStateMs) +
                       " objective=" + CurrentObjective(st).Describe();
    if (!detail.empty())
        line += " " + detail;
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} state {} (run={})", botAI->GetBot()->GetName(), line,
             st.runId);
    DungeonLead::RecordEvent(botAI, "state_transition", line,
                             DungeonLeadKernel::JsonLine()
                                 .Str("from", from)
                                 .Str("to", DungeonLeadKernel::ToString(next))
                                 .Str("reason", DungeonLeadKernel::ToString(reason))
                                 .Num("after_ms", uint32_t(inStateMs))
                                 .Str("objective", CurrentObjective(st).Describe())
                                 .Done());
}

namespace
{
    // Whether a member of the party cast a friendly buff since the last pass (the hold at the start of a run):
    //  - a member casts a beneficial spell that is no heal, or
    //  - the set of beneficial auras that a party member put on a party member changed (a buff landed or ran out), or
    //  - one of them is fresh (applied or renewed within kFreshMs).
    // Food and drink, auras without an end and passives are no buffs. The first pass only learns the set.
    constexpr int32 kFreshMs = 1500;

    bool BuffActivity(DungeonLeadState& st, DungeonPartySnapshot const& party)
    {
        std::vector<ObjectGuid> guids;
        for (size_t i = 0; i < party.members.size(); ++i)
            if (party.members[i])
                guids.push_back(party.members[i]->GetGUID());

        bool activity = false;
        uint32 sig = 0;
        for (size_t i = 0; i < party.members.size(); ++i)
        {
            Player* member = party.members[i];
            if (!member || i >= party.facts.members.size() || !party.facts.members[i].alive ||
                !party.facts.members[i].sameMap || !member->IsInWorld())
                continue;
            if (Spell* cast = member->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            {
                SpellInfo const* info = cast->GetSpellInfo();
                if (info && info->IsPositive() && !info->HasEffect(SPELL_EFFECT_HEAL) &&
                    !info->HasEffect(SPELL_EFFECT_HEAL_MAX_HEALTH))
                    activity = true;
            }
            for (auto const& entry : member->GetAppliedAuras())
            {
                AuraApplication const* app = entry.second;
                Aura const* aura = app ? app->GetBase() : nullptr;
                if (!aura || !app->IsPositive() || aura->IsPermanent() || aura->GetCasterGUID().IsEmpty())
                    continue;
                SpellInfo const* info = aura->GetSpellInfo();
                if (!info || info->IsPassive() || info->HasAura(SPELL_AURA_MOD_REGEN) ||
                    info->HasAura(SPELL_AURA_MOD_POWER_REGEN))
                    continue;
                if (std::find(guids.begin(), guids.end(), aura->GetCasterGUID()) == guids.end())
                    continue;
                sig += (entry.first * 2654435761u) ^ uint32(aura->GetCasterGUID().GetCounter() * 40503u) ^
                       uint32(member->GetGUID().GetCounter() * 9973u);
                if (aura->GetMaxDuration() > 0 && aura->GetMaxDuration() - aura->GetDuration() < kFreshMs)
                    activity = true;
            }
        }
        if (st.buffUpAuraSigSeen && sig != st.buffUpAuraSig)
            activity = true;
        st.buffUpAuraSig = sig;
        st.buffUpAuraSigSeen = true;
        return activity;
    }

    // The hold for a member that bleeds out, under the configured bounds (DungeonLeadKernel::BleedHoldEnabled).
    bool BleedHoldOn(DungeonLeadState const& st, DungeonPartySnapshot const& party)
    {
        return DungeonLeadKernel::BleedHoldEnabled(sDungeonLeadConfig.dungeonLeadHeroicRestSeconds * IN_MILLISECONDS,
                                                   sDungeonLeadConfig.dungeonLeadHeroicRestBleedSeconds * IN_MILLISECONDS,
                                                   float(sDungeonLeadConfig.dungeonLeadHeroicRestHealthPct)) &&
               DungeonLeadKernel::BleedRestHold(party.facts, st.restBleed);
    }
}

void DungeonLeadBrain::ArmBuffUp(PlayerbotAI* botAI, DungeonLeadState& st)
{
    st.buffUp = DungeonLeadKernel::BuffUpHold{};
    st.buffUpStepTs = 0;
    st.buffUpAuraSig = 0;
    st.buffUpAuraSigSeen = false;
    // Bots alone (a test run, a validation campaign, an unattended canary) have no one to wait for: no hold, the
    // same timing as without the setting.
    Player* master = botAI->GetMaster();
    bool const masterIsPlayer = master && master != botAI->GetBot() && !DungeonLead::IsBotActor(master);
    if (DungeonLeadKernel::BuffUpApplies(sDungeonLeadConfig.dungeonLeadStartBuffSeconds, st.testMode,
                                         !st.campaignId.empty(), st.origin == DungeonLeadSessionOrigin::AutoCanary,
                                         masterIsPlayer))
        DungeonLeadKernel::ArmBuffUp(st.buffUp);
}

uint32_t DungeonLeadBrain::PostCombatPause(Player* bot, DungeonLeadState const& st, DungeonPartySnapshot const& party)
{
    bool const heroicMap = bot->GetMap() && bot->GetMap()->IsHeroic();
    bool const needsRest = heroicMap && st.state == LeadState::PostCombat &&
                           DungeonLeadKernel::NeedsRest(party.facts, float(sDungeonLeadConfig.dungeonLeadHeroicRestHealthPct));
    return DungeonLeadKernel::PostCombatPauseMs(sDungeonLeadConfig.dungeonLeadPostCombatMinSeconds * IN_MILLISECONDS, heroicMap,
                                                needsRest, sDungeonLeadConfig.dungeonLeadHeroicRestSeconds * IN_MILLISECONDS,
                                                BleedHoldOn(st, party),
                                                sDungeonLeadConfig.dungeonLeadHeroicRestBleedSeconds * IN_MILLISECONDS);
}

bool DungeonLeadBrain::Update(PlayerbotAI* botAI, DungeonPartySnapshot const& party)
{
    Player* bot = botAI->GetBot();
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    if (!DungeonLeadKernel::IsActive(st.state))
        return true;

    DungeonLeadKernel::ActiveFacts f;
    f.current = st.state;
    f.leaderAlive = bot->IsAlive();
    f.paused = st.paused;
    f.routeComplete = st.doneTold;
    f.anyInCombat = DungeonLeadKernel::AnyInCombat(party.facts);
    f.walkReady = DungeonPartyState::Readiness(party, DungeonLeadKernel::ReadyPurpose::Walk).status ==
                  DungeonLeadKernel::ReadyStatus::Ready;
    f.msInState = st.stateSinceTs ? GetMSTimeDiffToNow(st.stateSinceTs) : 0;
    // In a heroic dungeon the pause after a fight lasts, for a bounded time, while a member who can be
    // healed stands below the rest health (DungeonLeadKernel::PostCombatPauseMs).
    uint32 const baseMs = sDungeonLeadConfig.dungeonLeadPostCombatMinSeconds * IN_MILLISECONDS;
    f.postCombatMinMs = PostCombatPause(bot, st, party);
    bool const heroicMapNow = bot->GetMap() && bot->GetMap()->IsHeroic();
    bool const resting = DungeonLeadKernel::PartyRests(st.state == LeadState::PostCombat, f.msInState, baseMs, f.postCombatMinMs);
    st.restBleed = heroicMapNow && st.state == LeadState::PostCombat &&
                   BleedHoldOn(st, party);
    if (st.restBleed)
        st.restBleedSeen = true;
    if (st.state != LeadState::PostCombat)
    {
        st.restHeldSince = 0;
        st.restBleedSeen = false;
    }
    else if (resting && f.msInState >= baseMs && !st.restHeldSince)
    {
        // the pause goes beyond the one every fight gets: how hurt the party was when that began
        st.restHeldSince = getMSTime();
        st.restStartHealthPct = DungeonLeadKernel::LowestRestHealthPct(party.facts);
    }
    f.preparingPull = DungeonLeadKernel::PullHoldsLeader(st.pullState,
                                                         st.pullStateTs ? GetMSTimeDiffToNow(st.pullStateTs) : 0);
    f.recovering = st.recovery.reason != DungeonLeadKernel::RecoveryReason::None;
    f.bossPack = st.bossPackCurrent;
    f.bossEngaged = st.bossEngaged;
    f.pulling = st.pullState == DungeonLeadKernel::PullState::Initiating ||
                st.pullState == DungeonLeadKernel::PullState::Establishing;

    // The hold for the party's buffs (DungeonLeadKernel::BuffUpHold): it runs while the party is ready for the walk
    // and ends on quiet, on its bound, on the player's "ready" or when something else takes the party.
    std::string buffUpDetail;
    if (st.buffUp.armed)
    {
        uint32 const clock = getMSTime();
        uint32 const now = clock ? clock : 1;
        uint32 const dt = st.buffUpStepTs ? getMSTimeDiff(st.buffUpStepTs, now) : 0;
        st.buffUpStepTs = now;
        bool const wasRunning = st.buffUp.running;
        bool const buffSeen = BuffActivity(st, party);
        bool const interrupted = f.anyInCombat || !f.leaderAlive || f.pulling || f.preparingPull || f.recovering ||
                                 f.routeComplete;
        uint32 const maxMs = sDungeonLeadConfig.dungeonLeadStartBuffSeconds * IN_MILLISECONDS;
        DungeonLeadKernel::BuffUpEnd const end =
            DungeonLeadKernel::StepBuffUp(st.buffUp, f.walkReady, buffSeen, interrupted, dt, maxMs);
        if (!wasRunning && st.buffUp.running)
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} buff-up hold begins (run={}, at most {} s)", bot->GetName(),
                     st.runId, sDungeonLeadConfig.dungeonLeadStartBuffSeconds);
            DungeonLead::RecordEventV2(botAI, "buff_up",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("phase", "start")
                                           .Num("max_ms", maxMs)
                                           .Num("wipes", uint32_t(st.wipeCount))
                                           .Done());
            if (st.origin != DungeonLeadSessionOrigin::AutoCanary)
                botAI->TellMaster(sDungeonLeadConfig.dungeonLeadPartyChat ? "Dungeon lead: buffing up first - say ready to go on"
                                                                       : "Dungeon lead: buffing up first");
        }
        if (end != DungeonLeadKernel::BuffUpEnd::None)
        {
            DungeonLead::RecordEventV2(botAI, "buff_up",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("phase", "end")
                                           .Str("why", DungeonLeadKernel::ToString(end))
                                           .Num("held_ms", st.buffUp.heldMs)
                                           .Num("quiet_ms", st.buffUp.quietMs)
                                           .Num("buff_passes", st.buffUp.buffs)
                                           .Num("max_ms", maxMs)
                                           .Num("wipes", uint32_t(st.wipeCount))
                                           .Done());
            buffUpDetail = std::string("buff_up=") + DungeonLeadKernel::ToString(end) +
                           " held_ms=" + std::to_string(st.buffUp.heldMs);
            f.buffHoldEnded = true;
        }
        f.buffHold = st.buffUp.armed;
    }

    // An approach hold (a member cut off from the leader near an enemy, DungeonLeadKernel::
    // ApproachOffender) is reported once, from whatever state it began in: who, and how far.
    if (!st.paused && st.approachHold.since && st.approachHoldTold != st.approachHold.since)
    {
        DungeonLeadKernel::ReadinessPolicy const policy = DungeonPartyState::Policy();
        int const who = DungeonLeadKernel::ApproachOffender(party.facts, policy, DungeonLeadKernel::ReadyPurpose::Walk);
        if (who >= 0)
        {
            st.approachHoldTold = st.approachHold.since;
            DungeonLeadKernel::PartyMemberFacts const& m = party.facts.members[who];
            DungeonLeadKernel::JsonLine j;
            j.Str("member", party.Member(who) ? party.Member(who)->GetName() : std::string())
                .Bool("healer", m.isHealerBySpec)
                .Str("state", DungeonLeadKernel::ToString(st.state))
                .Num("dist", m.distance)
                .Num("level_diff", m.levelDiff)
                .Bool("sight", m.lineOfSight)
                .Bool("closing", m.closing)
                .Num("enemy_dist", party.facts.enemyNearYd);
            // the way along the navmesh, when it was measured: absent, or "no_way" when there is none
            if (m.pathDistance >= DungeonLeadKernel::kUnreachableYd)
                j.Bool("no_way", true);
            else if (m.pathDistance >= 0.0f)
                j.Num("path", m.pathDistance);
            DungeonLead::RecordEventV2(botAI, "approach_hold", j.Done());
        }
    }

    DungeonLeadKernel::Transition const t = DungeonLeadKernel::DecideActive(f);
    if (st.restHeldSince && (!resting || t.next != LeadState::PostCombat))
    {
        // the rest is over (the state may stay PostCombat for another reason): how long, and how it ended
        float const limit = float(sDungeonLeadConfig.dungeonLeadHeroicRestHealthPct);
        DungeonLead::RecordEventV2(
            botAI, "rest_hold",
            DungeonLeadKernel::JsonLine()
                .Num("held_ms", GetMSTimeDiffToNow(st.restHeldSince))
                .Str("why", DungeonLeadKernel::RestEndReason(t.next, st.paused, DungeonLeadKernel::NeedsRest(party.facts, limit)))
                .Num("lowest_health_pct", uint32_t(DungeonLeadKernel::LowestRestHealthPct(party.facts)))
                .Num("start_health_pct", uint32_t(st.restStartHealthPct))
                .Num("limit_pct", uint32_t(limit))
                .Bool("bleed", st.restBleedSeen)
                .Done());
        st.restHeldSince = 0;
        st.restBleedSeen = false;
    }
    if (t.next != st.state)
    {
        // Wipe bookkeeping rides on the transitions in and out of WipeRecovery. wipeCount is
        // never cleared: it is the run's honest tally, reported in the run summary.
        if (t.next == LeadState::WipeRecovery)
        {
            ++st.wipeCount;
            st.lastWipeTs = getMSTime();
            st.ForgetStuckEnemies();
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} died while leading (run={}, wipe #{}) - "
                     "recovering, {}s before giving up", bot->GetName(), st.runId, st.wipeCount,
                     sDungeonLeadConfig.dungeonLeadWipeRecoverySeconds);
            DungeonLead::RecordEvent(botAI, "wipe_detected", "wipe #" + std::to_string(st.wipeCount),
                                     DungeonLeadKernel::JsonLine().Num("wipe", uint32_t(st.wipeCount)).Done());
        }
        else if (st.state == LeadState::WipeRecovery)
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} recovered from wipe #{} on run={} - resuming",
                     bot->GetName(), st.wipeCount, st.runId);
            DungeonLead::RecordEvent(botAI, "wipe_recovered", "wipe #" + std::to_string(st.wipeCount),
                                     DungeonLeadKernel::JsonLine().Num("wipe", uint32_t(st.wipeCount)).Done());
            DungeonLead::RestoreCheckpoint(botAI, st);
            ArmBuffUp(botAI, st);  // all are up again: the same short hold for the buffs before walking on
        }
        // every fight gets its own anchor, and keeps it: leaving and re-entering Combat inside one
        // fight (a tick without a combat flag) does not move it
        bool const fightOpen = !st.fightUnits.empty();
        bool const fightAnchor = !DungeonLeadKernel::ReanchorFight(st.anchorSet, st.anchorFightId, st.fightId, fightOpen);
        if (t.next == LeadState::Combat && !fightAnchor)
        {
            // a fight that begins at the stand spot of the step is held there, with the unit of the
            // step within the leash radius of it; any other fight is held where it began
            float const leash = sDungeonLeadConfig.dungeonLeadCombatLeashRadius;
            bool const atStand = st.standCurrent &&
                                 DungeonLeadKernel::StandHoldsFight(
                                     true, std::hypot(bot->GetPositionX() - st.standX, bot->GetPositionY() - st.standY),
                                     st.standUnitYd, leash);
            st.anchorSet = true;
            st.anchorX = atStand ? st.standX : bot->GetPositionX();
            st.anchorY = atStand ? st.standY : bot->GetPositionY();
            st.anchorZ = atStand ? st.standZ : bot->GetPositionZ();
            st.anchorRadius = 0.f;  // CombatLeashRadius
            st.anchorFightId = DungeonLeadKernel::AnchorFightId(st.fightId, fightOpen);
            DungeonLeadKernel::JsonLine j;
            j.Str("kind", atStand ? "stand" : "fight_start")
                .Num("x", st.anchorX)
                .Num("y", st.anchorY)
                .Num("z", st.anchorZ)
                .Num("radius", leash);
            if (atStand)
                j.Num("unit_dist", st.standUnitYd);
            DungeonLead::RecordEventV2(botAI, "combat_anchor_set", j.Done());
        }
        else if (t.next == LeadState::BossCombat && st.bossLeash > 0.f)
        {
            // A boss fight is held where the boss lives, with the boss leash - also when it starts
            // out of a fight with its trash next to it; a fight that runs farther away stays there.
            // (only the anchor of this very fight counts, not an earlier fight's)
            // A boss row with a stand spot holds it at the spot instead, as long as the boss is within
            // the leash radius of it; a boss out of reach of the spot is fought as any other.
            float const fightDist = fightAnchor ? std::hypot(st.anchorX - st.bossTankX, st.anchorY - st.bossTankY) : 0.f;
            bool const atStand = st.standCurrent &&
                                 DungeonLeadKernel::StandHoldsFight(
                                     true,
                                     fightAnchor ? std::hypot(st.anchorX - st.standX, st.anchorY - st.standY)
                                                 : std::hypot(bot->GetPositionX() - st.standX, bot->GetPositionY() - st.standY),
                                     st.standUnitYd, st.bossLeash);
            bool const atHome = !atStand && DungeonLeadKernel::BossAnchorAtHome(fightAnchor, fightDist, st.bossLeash);
            if (atStand)
            {
                st.anchorX = st.standX;
                st.anchorY = st.standY;
                st.anchorZ = st.standZ;
            }
            else if (atHome)
            {
                st.anchorX = st.bossTankX;
                st.anchorY = st.bossTankY;
                st.anchorZ = st.bossTankZ;
            }
            st.anchorSet = true;
            st.anchorRadius = st.bossLeash;
            st.anchorFightId = DungeonLeadKernel::AnchorFightId(st.fightId, fightOpen);
            DungeonLead::RecordEvent(botAI, "boss_combat",
                                     "tank_pos=(" + std::to_string(int(st.anchorX)) + "," +
                                         std::to_string(int(st.anchorY)) + ") leash=" +
                                         std::to_string(int(st.bossLeash)) +
                                         (atStand || atHome ? "" : " held_at_fight=" + std::to_string(int(fightDist))) +
                                         (atStand ? " stand" : ""));
            DungeonLead::RecordEventV2(botAI, "combat_anchor_set",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("kind", atStand ? "stand" : atHome ? "boss_home" : "held_at_fight")
                                           .Num("x", st.anchorX)
                                           .Num("y", st.anchorY)
                                           .Num("z", st.anchorZ)
                                           .Num("radius", st.bossLeash)
                                           .Num("boss_home_dist", fightDist)
                                           .Done());
        }
        else if (t.next == LeadState::BossPrep)
        {
            // Facing is mod-playerbots' "tank face" (turns the target away from the group); tank
            // specs get it by default. A non-tank leader gets it for the boss.
            bool const hadFace = botAI->HasStrategy("tank face", BOT_STATE_COMBAT);
            if (!hadFace)
                botAI->ChangeStrategy("+tank face", BOT_STATE_COMBAT);
            DungeonLead::RecordEvent(botAI, "boss_prep",
                                     "tank_pos=(" + std::to_string(int(st.bossTankX)) + "," +
                                         std::to_string(int(st.bossTankY)) + ") leash=" +
                                         std::to_string(int(st.bossLeash)) +
                                         " tank_face=" + (hadFace ? "default" : "added"));
        }
        else if (t.next == LeadState::Travelling)
        {
            st.anchorSet = false;  // walking on - the next fight gets its own anchor
            st.anchorFightId = 0;
            // Stuck/arrival timers measure walking only: time spent fighting or waiting is not
            // being stuck. A kill while away starts the measurement over; otherwise it goes on where
            // it stopped, minus the time away - a loop of fights without a kill is no progress, and
            // used to restart the watch every time (DungeonLeadKernel::DecideWalkClockAtTravel).
            if (DungeonLeadKernel::DecideWalkClockAtTravel(st.walkKillSeen) == DungeonLeadKernel::WalkClockAtTravel::Restart)
            {
                st.bestDist = 0.f;
                st.stuckTs = 0;
                st.stuckAttempts = 0;
            }
            else if (st.walkLeftTs)
                st.stuckTs = DungeonLeadKernel::WalkClockAfterAway(st.stuckTs, GetMSTimeDiffToNow(st.walkLeftTs));
            st.walkKillSeen = false;
            st.walkLeftTs = 0;
            st.arrivedTold = false;
        }
        std::string detail;
        if (t.next == LeadState::Combat || t.next == LeadState::BossCombat)
            detail = "anchor=(" + std::to_string(int(st.anchorX)) + "," + std::to_string(int(st.anchorY)) + ")";
        else if (st.state == LeadState::PostCombat)
        {
            // The decision between two packs, with what it was based on.
            float lowestHealth = 100.f, healerMana = 100.f;
            for (DungeonLeadKernel::PartyMemberFacts const& m : party.facts.members)
            {
                if (!m.alive)
                    continue;
                lowestHealth = std::min(lowestHealth, m.healthPct);
                if (m.isHealerRole && !m.isSelf)
                    healerMana = std::min(healerMana, m.manaPct);
            }
            DungeonLeadKernel::Readiness const r =
                DungeonPartyState::Readiness(party, DungeonLeadKernel::ReadyPurpose::Walk);
            detail = std::string("readiness=") + DungeonLeadKernel::ToString(r.status) +
                     " lowest_health=" + std::to_string(int(lowestHealth)) +
                     " healer_mana=" + std::to_string(int(healerMana)) +
                     " waited_ms=" + std::to_string(f.msInState);
            DungeonLead::RecordEvent(botAI, "post_combat_decision",
                                     std::string(DungeonLeadKernel::ToString(t.next)) + " " + detail);
        }
        if (!buffUpDetail.empty())
            detail += (detail.empty() ? "" : " ") + buffUpDetail;
        if (st.state == LeadState::Travelling)
            st.walkLeftTs = getMSTime();  // the walk's stuck clock stops here
        TransitionTo(botAI, st, t.next, t.reason, detail);
    }

    if (st.state != LeadState::WipeRecovery)
        return true;

    // The run back brings the dead leader back (a resurrection in place, or the ghost's walk to the
    // portal); this only has to give it enough time (WipeRecoverySeconds, plus the run back's own
    // bounds while the leader is on its way) and then give up instead of holding the session forever.
    // Too many wipes means the party cannot do this dungeon and more recovery will not change that.
    char const* giveUp = nullptr;
    uint32 const recoveryMs = sDungeonLeadConfig.dungeonLeadWipeRecoverySeconds * IN_MILLISECONDS +
                              (DungeonLead::RunBackActive(st, bot) ? DungeonLeadKernel::kRezHoldMaxMs + DungeonLeadKernel::kRunBackMaxMs : 0);
    if (sDungeonLeadConfig.dungeonLeadMaxWipesPerRun && st.wipeCount > sDungeonLeadConfig.dungeonLeadMaxWipesPerRun)
        giveUp = "wipe limit reached";
    else if (GetMSTimeDiffToNow(st.stateSinceTs) >= recoveryMs)
        giveUp = "recovery timed out";
    if (!giveUp)
        return true;

    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} giving up run={} after wipe #{} ({})", bot->GetName(),
             st.runId, st.wipeCount, giveUp);
    st.outcome = DungeonRunOutcome::Partial;
    st.failureDomain = DungeonFailureDomain::Combat;
    st.failureReason = DungeonFailureReason::PartyWipe;
    DungeonLead::RecordEvent(botAI, "wipe_giveup", giveUp,
                             DungeonLeadKernel::JsonLine().Num("wipes", uint32_t(st.wipeCount)).Str("reason", giveUp).Done());
    DungeonLead::RecordRunSummary(botAI, "wipe");
    DungeonLead::Stop(botAI, /*giveLeaderBack*/ true);
    return false;
}
