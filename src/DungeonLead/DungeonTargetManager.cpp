/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonTargetManager.h"

#include <algorithm>

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonPack.h"
#include "DungeonPartyState.h"
#include "DungeonRouteMgr.h"
#include "Group.h"
#include "Log.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "DungeonTelemetryV2.h"
#include "Player.h"
#include "Playerbots.h"
#include "RtiTargetValue.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"
#include "Timer.h"

namespace
{
    // Running for help (flee for assistance: AttackStop + an assistance move) or plain fleeing.
    bool IsRunningForHelp(Creature* c)
    {
        return c->HasUnitState(UNIT_STATE_FLEEING) ||
               c->GetMotionMaster()->GetCurrentMovementGeneratorType() == ASSISTANCE_MOTION_TYPE;
    }
}

namespace
{
    // Before a pull: hostiles this close to the pack's live creature belong to its fight.
    // During a fight: units in combat this close to the leader.
    constexpr float kPackRadius = 20.0f;
    constexpr float kFightRadius = 40.0f;

    // The crowd control spells mod-playerbots' class strategies cast on a "cc" target
    // (CastCrowdControlSpellAction and the hunter's "on cc" actions). Only a party bot with the
    // combat "cc" strategy uses them; a player's own CC is not planned for.
    char const* const kCcSpells[] = {"polymorph", "banish",        "fear",          "hibernate",
                                     "entangling roots", "cyclone", "freezing trap", "scare beast"};

    bool PartyCanCc(Group* group, Creature* target)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsAlive() || m->GetMap() != target->GetMap() || !DungeonLead::IsBotActor(m))
                continue;
            PlayerbotAI* ai = GET_PLAYERBOT_AI(m);
            if (!ai || !ai->HasStrategy("cc", BOT_STATE_COMBAT))
                continue;
            for (char const* spell : kCcSpells)
                if (ai->CanCastSpell(spell, target))
                    return true;
        }
        return false;
    }

    bool IsElite(Creature const* c)
    {
        CreatureTemplate const* ct = c->GetCreatureTemplate();
        return ct && (ct->rank == CREATURE_ELITE_ELITE || ct->rank == CREATURE_ELITE_RAREELITE ||
                      ct->rank == CREATURE_ELITE_WORLDBOSS);
    }

    bool IsBoss(Creature const* c)
    {
        CreatureTemplate const* ct = c->GetCreatureTemplate();
        return c->IsDungeonBoss() || (ct && ct->rank == CREATURE_ELITE_WORLDBOSS);
    }

    // The entry is the boss of one of the route's boss rows.
    bool IsRouteBossEntry(DungeonRoute const* route, uint32 entry)
    {
        if (!route)
            return false;
        for (DungeonRouteStep const& step : route->steps)
            if (step.entry == entry && step.NodeType() == DungeonRouteNodeType::Boss)
                return true;
        return false;
    }

    // In combat and attacking the party: its victim is a member, or a member's attacker list has it.
    bool FightsParty(Group* group, Creature* c)
    {
        if (!c->IsInCombat())
            return false;
        Unit* victim = c->GetVictim();
        Player* victimPlayer = victim ? victim->ToPlayer() : nullptr;
        if (victimPlayer && group->IsMember(victimPlayer->GetGUID()))
            return true;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* m = ref->GetSource())
                if (m->GetMap() == c->GetMap() && m->getAttackers().count(c))
                    return true;
        return false;
    }

    std::string NameOf(PlayerbotAI* botAI, ObjectGuid guid)
    {
        Unit* u = guid.IsEmpty() ? nullptr : botAI->GetUnit(guid);
        return u ? u->GetName() : "-";
    }

    // Moves `index` to `want` only if the icon is free, on a dead unit, or ours already - never
    // over a mark someone else placed on a living unit. Tracks ownership in `owned`.
    bool SyncMark(PlayerbotAI* botAI, Group* group, int8 index, ObjectGuid want, ObjectGuid& owned)
    {
        Player* bot = botAI->GetBot();
        ObjectGuid const current = group->GetTargetIcon(index);
        if (current == want)
            return false;
        Unit* holder = current.IsEmpty() ? nullptr : botAI->GetUnit(current);
        bool const free = !holder || !holder->IsAlive() || current == owned;
        if (!free)
            return false;
        if (want.IsEmpty() && current != owned)
            return false;  // nothing to place, and the icon isn't ours to clear
        group->SetTargetIcon(index, bot->GetGUID(), want);
        owned = want;
        return true;
    }
}

bool DungeonTargetManager::StandMarksHeld(PlayerbotAI* botAI, DungeonLeadState const& st)
{
    Player* bot = botAI->GetBot();
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    if (!route || st.stepIndex >= route->steps.size() || !route->steps[st.stepIndex].hasStand)
        return false;
    DungeonRouteStep const& step = route->steps[st.stepIndex];
    return DungeonLeadKernel::StandHoldsMarks(true, DungeonPartyState::LeaderFightsEnemy(bot),
                                              bot->GetExactDist(step.standX, step.standY, step.standZ),
                                              sDungeonLeadConfig.dungeonLeadArriveDistance, st.standHoldTold);
}

bool DungeonTargetManager::Update(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !DungeonLead::InFiveMan(bot))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());

    // Where the fight is (or is about to be).
    bool const inCombat = DungeonPartyState::LeaderFightsEnemy(bot);
    bool haveAnchor = false;
    float ax = 0.f, ay = 0.f, az = 0.f;
    DungeonRoute const* const route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    DungeonPack pack;  // the row being pulled (before a pull only)
    if (inCombat)
    {
        // The fight's own anchor (where it began, or the boss's spot), so the candidate area does
        // not move with the tank into a neighbouring pack; the tank's position only as a fallback.
        haveAnchor = true;
        ax = st.anchorSet ? st.anchorX : bot->GetPositionX();
        ay = st.anchorSet ? st.anchorY : bot->GetPositionY();
        az = st.anchorSet ? st.anchorZ : bot->GetPositionZ();
    }
    else if (route)
    {
        pack = DungeonPacks::ForStep(*route, st.stepIndex, st.spotIndex);
        if (pack.Pulled())
            if (Creature* lead = DungeonPacks::Observe(bot, pack, st.instanceId).firstAlive)
            {
                haveAnchor = true;
                ax = lead->GetPositionX();
                ay = lead->GetPositionY();
                az = lead->GetPositionZ();
            }
    }

    // The creatures the current row names to kill first (`first=` in its note): they count only in a
    // fight, once they are part of it.
    std::vector<uint32_t> const* killFirst = nullptr;
    if (inCombat && route && st.stepIndex < route->steps.size() && !route->steps[st.stepIndex].killFirst.empty())
        killFirst = &route->steps[st.stepIndex].killFirst;

    std::vector<DungeonLeadKernel::TargetCandidate> candidates;
    std::vector<ObjectGuid> guids;  // parallel: candidate id -> guid
    if (haveAnchor)
    {
        float const radius = inCombat ? kFightRadius : kPackRadius;
        // the leash in force for this fight's anchor (a boss fight has its own)
        float const leash = st.anchorRadius > 0.f ? st.anchorRadius : sDungeonLeadConfig.dungeonLeadCombatLeashRadius;
        for (ObjectGuid const& guid : botAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets")->Get())
        {
            Creature* c = botAI->GetCreature(guid);
            if (!c || !c->IsAlive() || !c->IsInWorld() || !bot->IsValidAttackTarget(c))
                continue;
            if (DungeonLeadKernel::StuckIgnored(st.stuckIgnored, guid.GetRawValue()))
                continue;  // left out of the combat rule (DungeonStuckEnemy): no mark, no plan
            if (DungeonLead::EvadeVerdictFor(bot, st, c) == DungeonLeadKernel::EvadeVerdict::Evading)
                continue;  // in evade mode (it beats nobody): no mark, no plan, until it is out of it
            float const d = c->GetExactDist(ax, ay, az);
            bool const runningForHelp = inCombat && c->IsInCombat() && IsRunningForHelp(c);
            // a mob running for help is the first kill target while it is within the leash radius of
            // the anchor; beyond it the party is not sent after it (the tank holds, ranged members
            // finish it or it comes back)
            bool const fleeing = DungeonLeadKernel::FleeingIsTarget(runningForHelp, d, leash);
            if (runningForHelp && std::find(st.fleeReported.begin(), st.fleeReported.end(), guid) == st.fleeReported.end())
            {
                st.fleeReported.push_back(guid);
                DungeonLead::RecordEventV2(botAI, "mob_fleeing",
                                           DungeonLeadKernel::JsonLine()
                                               .Str("name", c->GetName())
                                               .Num("entry", uint32_t(c->GetEntry()))
                                               .Num("spawn", uint32_t(c->GetSpawnId()))
                                               .Num("health_pct", uint32_t(c->GetHealthPct()))
                                               .Num("x", c->GetPositionX())
                                               .Num("y", c->GetPositionY())
                                               .Num("z", c->GetPositionZ())
                                               .Num("fight_id", uint32_t(st.fightId))
                                               .Done());
            }
            if (inCombat)
            {
                Unit* victim = c->GetVictim();
                Player* victimPlayer = victim ? victim->ToPlayer() : nullptr;
                DungeonLeadKernel::FightCandidateFacts ff;
                // an enemy totem in the fight area counts even when it isn't flagged in combat
                ff.inCombat = c->IsInCombat() || c->IsTotem();
                ff.attackingParty = victimPlayer && group->IsMember(victimPlayer->GetGUID());
                // the tank as victim has no distance to itself: the anchor bound alone applies
                if (ff.attackingParty && victimPlayer != bot)
                    ff.victimDistFromTank = bot->GetExactDist(victimPlayer);
                ff.fleeing = fleeing;
                ff.distToAnchor = d;
                if (!DungeonLeadKernel::IsFightCandidate(ff, radius, leash, sDungeonLeadConfig.dungeonLeadPickupRadius))
                    continue;
            }
            else
            {
                if (d > radius)
                    continue;
                // a boss standing near a pack row is not that row's to pull or mark
                DungeonLeadKernel::BossScanFacts bf;
                bf.boss = IsBoss(c) || IsRouteBossEntry(route, c->GetEntry());
                bf.bossRow = pack.bossPack;
                bf.ownEntry = std::find(pack.expectedEntries.begin(), pack.expectedEntries.end(), c->GetEntry()) !=
                              pack.expectedEntries.end();
                bf.engagedWithParty = bf.boss && FightsParty(group, c);
                if (DungeonLeadKernel::BossOutOfPackScan(bf))
                    continue;
            }
            DungeonLeadKernel::TargetCandidate t;
            t.id = guids.size() + 1;
            t.boss = IsBoss(c);
            t.caster = c->getPowerType() == POWER_MANA;
            t.elite = IsElite(c);
            t.distToAnchor = d;
            t.healthPct = uint8(c->GetHealthPct());
            t.totem = c->IsTotem();
            t.controlled = c->HasBreakableByDamageCrowdControlAura();
            t.ccRefused = std::find(st.ccFailed.begin(), st.ccFailed.end(), guid) != st.ccFailed.end();
            t.fleeing = fleeing;
            t.killFirst = killFirst && std::find(killFirst->begin(), killFirst->end(), c->GetEntry()) != killFirst->end();
            // only for a mob that could get the moon at all (the spell checks are not free)
            if (sDungeonLeadConfig.dungeonLeadMarkCc && t.elite && !t.boss && !t.totem)
                t.ccCastable = PartyCanCc(group, c);
            candidates.push_back(t);
            guids.push_back(guid);
        }
    }

    // Map the previous plan's guids to this round's candidate ids.
    auto idOf = [&](ObjectGuid g) -> uint64_t
    {
        for (size_t i = 0; i < guids.size(); ++i)
            if (guids[i] == g)
                return i + 1;
        return 0;
    };
    auto guidOf = [&](uint64_t id) { return id ? guids[id - 1] : ObjectGuid::Empty; };

    DungeonLeadKernel::TargetPlan prev;
    prev.primary = idOf(st.targetPrimary);
    prev.secondary = idOf(st.targetSecondary);
    prev.cc = idOf(st.targetCc);
    DungeonLeadKernel::TargetPlan const plan =
        DungeonLeadKernel::PickTargetPlan(candidates, prev, sDungeonLeadConfig.dungeonLeadMarkCc);

    ObjectGuid const primary = guidOf(plan.primary);
    ObjectGuid const secondary = guidOf(plan.secondary);
    ObjectGuid const cc = guidOf(plan.cc);

    // Our CC target dropped out of the plan while still alive (it is the last enemy): take the moon
    // off so the party kills it now instead of waiting for the CC to break.
    if (!st.targetCc.IsEmpty() && cc.IsEmpty() && st.ccGuid == st.targetCc && idOf(st.targetCc))
    {
        if (group->GetTargetIcon(RtiTargetValue::moonIndex) == st.ccGuid)
            group->SetTargetIcon(RtiTargetValue::moonIndex, bot->GetGUID(), ObjectGuid::Empty);
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} CC on {} released - last enemy left", bot->GetName(),
                 NameOf(botAI, st.ccGuid));
        DungeonLead::RecordEvent(botAI, "cc_released", NameOf(botAI, st.ccGuid) + " reason=last_enemy");
        RecordCcOutcome(botAI, botAI->GetCreature(st.ccGuid), "released_last_enemy",
                        GetMSTimeDiffToNow(st.ccMarkedAbsoluteTs));
        st.ccGuid.Clear();
    }
    if (primary != st.targetPrimary || secondary != st.targetSecondary || cc != st.targetCc)
    {
        st.targetPrimary = primary;
        st.targetSecondary = secondary;
        st.targetCc = cc;
        if (!primary.IsEmpty() || !secondary.IsEmpty() || !cc.IsEmpty())
        {
            std::string const line = "primary=" + NameOf(botAI, primary) + " secondary=" + NameOf(botAI, secondary) +
                                     " cc=" + NameOf(botAI, cc) + " candidates=" + std::to_string(candidates.size());
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} target plan {}", bot->GetName(), line);
            DungeonLead::RecordEvent(botAI, "target_plan", line);
        }
    }

    // Mirror the plan in the raid marks. An empty plan leaves existing marks alone (a fight's
    // marks stay until their units die, and the next plan reuses the icons).
    // Not while the leader is on its way to a stand spot: the party's own assist attacks whatever is
    // marked, wherever the leader is, and opens the fight from there. The marks of ours that are up
    // (a unit left marked by an earlier round) are taken off, and the plan stays as it is: the pull
    // controller and the walk read it, and the marks follow once the leader holds the spot.
    bool changed = false;
    // (and while a member fights something where the leader waits for the pull: DungeonLeadKernel::
    // MemberFightHoldsMarks - the skull counts as an attacker, the tank's assist would charge the row)
    bool const standHeld = StandMarksHeld(botAI, st);
    bool const holdMarks = standHeld || st.pullMemberFights;
    if (holdMarks)
    {
        changed |= SyncMark(botAI, group, RtiTargetValue::skullIndex, ObjectGuid::Empty, st.skullGuid);
        changed |= SyncMark(botAI, group, RtiTargetValue::crossIndex, ObjectGuid::Empty, st.crossGuid);
        if (standHeld && !st.markHoldTold && (!primary.IsEmpty() || !secondary.IsEmpty()))
        {
            st.markHoldTold = true;
            DungeonRouteStep const& step = route->steps[st.stepIndex];  // StandMarksHeld found it
            DungeonLead::RecordEventV2(botAI, "mark_hold",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("why", "stand_spot")
                                           .Str("name", step.boss)
                                           .Num("step", uint32_t(st.stepIndex))
                                           .Str("primary", NameOf(botAI, primary))
                                           .Str("secondary", NameOf(botAI, secondary))
                                           .Num("leader_dist_stand", bot->GetExactDist(step.standX, step.standY, step.standZ))
                                           .Done());
        }
    }
    else
    {
        if (!primary.IsEmpty())
            changed |= SyncMark(botAI, group, RtiTargetValue::skullIndex, primary, st.skullGuid);
        if (!secondary.IsEmpty())
            changed |= SyncMark(botAI, group, RtiTargetValue::crossIndex, secondary, st.crossGuid);
    }

    // The moon has its own lifecycle (DungeonLead::CheckCcMark releases it when CC doesn't land in
    // time): place it only when no CC mark of ours is live.
    if (!cc.IsEmpty() && sDungeonLeadConfig.dungeonLeadMarkCc && !holdMarks)
    {
        Unit* moon = botAI->GetUnit(group->GetTargetIcon(RtiTargetValue::moonIndex));
        if (!moon || !moon->IsAlive())
        {
            group->SetTargetIcon(RtiTargetValue::moonIndex, bot->GetGUID(), cc);
            st.ccGuid = cc;
            st.ccMarkedTs = getMSTime();
            st.ccMarkedAbsoluteTs = st.ccMarkedTs;
            st.ccLandedTold = false;
            DungeonLead::RecordEvent(botAI, "mark_moon", NameOf(botAI, cc));
            changed = true;
        }
    }
    return changed;
}

void DungeonTargetManager::RecordCcOutcome(PlayerbotAI* botAI, Creature* c, char const* outcome, uint32_t markedMs)
{
    Player* bot = botAI ? botAI->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!c || !group)
        return;

    DungeonLeadKernel::JsonLine j;
    j.Str("outcome", outcome)
        .Str("name", c->GetName())
        .Num("entry", uint32_t(c->GetEntry()))
        .Num("spawn", uint32_t(c->GetSpawnId()))
        .Num("marked_ms", markedMs)
        .Bool("in_combat", c->IsInCombat())
        .Num("health_pct", uint32_t(c->GetHealthPct()));

    // The aura that makes Unit::HasBreakableByDamageCrowdControlAura() true (same aura types),
    // so a frost nova root is told apart from a polymorph.
    AuraEffect const* control = nullptr;
    for (AuraType type : {SPELL_AURA_MOD_CONFUSE, SPELL_AURA_MOD_FEAR, SPELL_AURA_MOD_STUN, SPELL_AURA_MOD_ROOT,
                          SPELL_AURA_TRANSFORM})
    {
        for (AuraEffect const* eff : c->GetAuraEffectsByType(type))
            if (eff->GetSpellInfo()->AuraInterruptFlags & AURA_INTERRUPT_FLAG_TAKE_DAMAGE)
            {
                control = eff;
                break;
            }
        if (control)
            break;
    }
    if (control)
    {
        Unit* caster = ObjectAccessor::GetUnit(*bot, control->GetCasterGUID());
        j.Num("spell_id", uint32_t(control->GetSpellInfo()->Id))
            .Str("spell", control->GetSpellInfo()->SpellName[0] ? control->GetSpellInfo()->SpellName[0] : "")
            .Str("caster", caster ? caster->GetName() : "-");
    }

    std::string casters;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || m->GetMap() != c->GetMap() || !DungeonLead::IsBotActor(m))
            continue;
        PlayerbotAI* ai = GET_PLAYERBOT_AI(m);
        if (!ai || !ai->HasStrategy("cc", BOT_STATE_COMBAT))
            continue;
        bool canCast = false;
        if (m->IsAlive())
            for (char const* spell : kCcSpells)
                if (ai->CanCastSpell(spell, c))
                {
                    canCast = true;
                    break;
                }
        Spell const* current = m->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        casters += (casters.empty() ? "" : ",") +
                   DungeonLeadKernel::JsonLine()
                       .Str("name", m->GetName())
                       .Num("class", uint32_t(m->getClass()))
                       .Bool("alive", m->IsAlive())
                       .Num("dist", m->GetDistance(c))
                       .Bool("los", m->IsWithinLOSInMap(c))
                       .Bool("can_cast", canCast)
                       .Num("casting", uint32_t(current ? current->m_spellInfo->Id : 0))
                       .Bool("targets_it", m->GetTarget() == c->GetGUID())
                       .Bool("moving", m->isMoving())
                       .Done();
    }
    j.Raw("casters", "[" + casters + "]");
    DungeonLead::RecordEventV2(botAI, "cc_outcome", j.Done());
}
