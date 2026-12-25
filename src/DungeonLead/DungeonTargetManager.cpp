/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonTargetManager.h"

#include <algorithm>
#include <string_view>

#include "Creature.h"
#include "DungeonCcOpen.h"
#include "DungeonConeDodge.h"
#include "DungeonFleeGuard.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonPack.h"
#include "DungeonPartyState.h"
#include "DungeonPullController.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "DungeonThreatMgr.h"
#include "Group.h"
#include "Log.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "DungeonTelemetryV2.h"
#include "Player.h"
#include "Playerbots.h"
#include "RtiTargetValue.h"
#include "Spell.h"
#include "TemporarySummon.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

namespace
{
    // Running for help (flee for assistance: AttackStop + an assistance move) or plain fleeing.
    bool IsRunningForHelp(Creature* c)
    {
        return DungeonLead::FleeGuard::RunningForHelp(c);
    }
}

namespace
{
    // The auras of a crowd control that a member of the party (first) or a member's pet (else) put on the unit and that a hit
    // breaks: the control effects, with the interrupt flag of damage or the mechanic of a sap or a polymorph. An aura of anyone
    // else (a boss, a script, the unit itself) is never taken off. Returns the number removed.
    uint32 BreakPartyHold(Player* bot, Group* group, Creature* c)
    {
        std::vector<std::pair<uint32, ObjectGuid>> byMember, byPet;
        for (AuraType type : {SPELL_AURA_MOD_CONFUSE, SPELL_AURA_MOD_FEAR, SPELL_AURA_MOD_STUN, SPELL_AURA_MOD_ROOT,
                              SPELL_AURA_TRANSFORM})
            for (AuraEffect const* eff : c->GetAuraEffectsByType(type))
            {
                SpellInfo const* info = eff->GetSpellInfo();
                Mechanics const mech = info->GetEffectMechanic(eff->GetEffIndex());
                if (!(info->AuraInterruptFlags & AURA_INTERRUPT_FLAG_TAKE_DAMAGE) && mech != MECHANIC_SAPPED &&
                    mech != MECHANIC_POLYMORPH)
                    continue;
                ObjectGuid const casterGuid = eff->GetCasterGUID();
                if (casterGuid.IsPlayer() && group->IsMember(casterGuid))
                {
                    byMember.emplace_back(info->Id, casterGuid);
                    continue;
                }
                Unit* caster = casterGuid.IsEmpty() ? nullptr : ObjectAccessor::GetUnit(*bot, casterGuid);
                ObjectGuid const owner = caster ? caster->GetCharmerOrOwnerGUID() : ObjectGuid::Empty;
                if (caster && caster != c && owner.IsPlayer() && group->IsMember(owner))
                    byPet.emplace_back(info->Id, casterGuid);
            }
        std::vector<std::pair<uint32, ObjectGuid>> const& chosen = byMember.empty() ? byPet : byMember;
        uint32 removed = 0;
        for (auto const& [spellId, casterGuid] : chosen)
            if (c->HasAura(spellId, casterGuid))
            {
                c->RemoveAurasDueToSpell(spellId, casterGuid);
                ++removed;
            }
        return removed;
    }
}

namespace
{
    // An enemy that fights a party member and is not under breakable crowd control: while there is one, no hold is broken.
    bool EnemyFightsFree(Player* bot, Group* group, DungeonLeadState const& st)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != bot->GetMap())
                continue;
            for (Unit* a : m->getAttackers())
            {
                Creature* c = a ? a->ToCreature() : nullptr;
                if (!c || !c->IsInWorld() || !c->IsAlive() || c->IsPet() || c->IsTrigger() || c->IsInEvadeMode() ||
                    !c->IsHostileTo(bot))
                    continue;
                if (DungeonLeadKernel::StuckIgnored(st.stuckIgnored, c->GetGUID().GetRawValue()))
                    continue;
                if (!c->HasBreakableByDamageCrowdControlAura())
                    return true;
            }
        }
        return false;
    }

    // A member swings or casts at it already (a rooted unit that the party is killing needs no opening).
    bool MemberAttacks(Group* group, Creature* c)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (m && m->IsInWorld() && m->IsAlive() && m->GetVictim() == c)
                return true;
        }
        return false;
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

    // `unholdable`: a summoned unit is no unit to hold (it is gone before a hold matters), and a spell that the unit is immune to
    // by its creature data, or whose kind does not hit its creature type, is no spell to ask the class AI for (CcExtras).
    bool PartyCanCc(Group* group, Creature* target, bool unholdable)
    {
        if (unholdable && target->IsSummon())
            return false;
        CreatureTemplate const* ct = target->GetCreatureTemplate();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsAlive() || m->GetMap() != target->GetMap() || !DungeonLead::IsBotActor(m))
                continue;
            PlayerbotAI* ai = GET_PLAYERBOT_AI(m);
            if (!ai || !ai->HasStrategy("cc", BOT_STATE_COMBAT))
                continue;
            for (char const* spell : kCcSpells)
            {
                // a fear (and a scared beast) sends the unit running into the next pack: not a hold of ours (NoFear)
                if (sDungeonLeadConfig.dungeonLeadNoFear && DungeonLeadKernel::IsFearAction(spell))
                    continue;
                if (unholdable)
                {
                    uint32 const kind = DungeonLeadKernel::CcKindOfSpellName(spell);
                    if (kind < DungeonLeadKernel::kCcKinds && !DungeonLeadKernel::CcKindHitsType(kind, ct ? ct->type : 0))
                        continue;
                    uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spell)->Get();
                    SpellInfo const* info = id ? sSpellMgr->GetSpellInfo(id) : nullptr;
                    if (info && target->IsImmunedToSpell(info))
                        continue;
                }
                if (ai->CanCastSpell(spell, target))
                    return true;
            }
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

    // A creature that bursts when it is killed, with a member other than a tank in its reach. Only while the members leave such
    // a creature at all (ConeDodge).
    bool BurstWaits(Group* group, Creature* c)
    {
        DungeonLeadKernel::HazardCreature const* h =
            sDungeonLeadConfig.dungeonLeadConeDodge == DungeonLeadKernel::kConeDodgeOff
                ? nullptr
                : DungeonLeadKernel::FindHazardCreature(c->GetMapId(), c->GetEntry());
        if (!h || !h->bursts)
            return false;
        float nearest = -1.0f;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != c->GetMap() || PlayerbotAI::IsTank(m))
                continue;
            float const d = m->GetExactDist2d(c);
            if (nearest < 0.0f || d < nearest)
                nearest = d;
        }
        return DungeonLeadKernel::BurstHoldsTarget(h, nearest, c->GetMap()->IsHeroic());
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
    // over a mark someone else placed on a living unit. Tracks ownership in `owned`. The unit that gets the icon
    // loses the other one it carries (the core's way): the skull always goes to the plan's primary, the cross not to a
    // unit a crowd control order or marker is for (`ordered`, empty while the party's own crowd control plan is off).
    bool SyncMark(PlayerbotAI* botAI, Group* group, int8 index, ObjectGuid want, ObjectGuid& owned,
                  std::vector<uint64_t> const& ordered, DungeonLeadState const& st)
    {
        Player* bot = botAI->GetBot();
        ObjectGuid const current = group->GetTargetIcon(index);
        if (current == want)
            return false;
        // another icon on the unit that is not one of ours is a player's or a crowd control marker: it stays for the cross and
        // the square (the skull takes the unit whatever it carries)
        bool otherIcon = false;
        if (!want.IsEmpty() && want != st.skullGuid && want != st.crossGuid && want != st.squareGuid)
            for (int8 i = 0; i < 8; ++i)
                otherIcon = otherIcon || (i != index && group->GetTargetIcon(i) == want);
        if (!want.IsEmpty() &&
            DungeonLeadKernel::MarkRefused(index == RtiTargetValue::skullIndex,
                                           std::find(ordered.begin(), ordered.end(), want.GetRawValue()) != ordered.end(), otherIcon))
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

bool DungeonTargetManager::MarksWait(PlayerbotAI* botAI, DungeonLeadState const& st)
{
    return DungeonLeadKernel::MarksWait(sDungeonLeadConfig.dungeonLeadMarksWithPull,
                                        DungeonPartyState::LeaderFightsEnemy(botAI->GetBot()), st.state, st.pullState);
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
    bool const heroicMap = bot->GetMap() && bot->GetMap()->IsHeroic();
    uint64_t const groupKey = group->GetGUID().GetRawValue();
    bool const killOrder = DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadKillOrder, heroicMap);
    bool const ccOpen = DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcOpen, heroicMap);
    // The party's own crowd control plan (CcOpen) holds the units that come with the pull and owns their markers while it
    // lives: the older single moon adds no second unit then. Before a pull the plan comes with the pull order, so no moon
    // is put up ahead of it; in a fight that no plan was made for (a pull of someone else's) the old moon stays as it was.
    // With CcInFight the fight's first seconds are the in-fight plan's: no moon of the old kind goes up before it was made (it
    // would count as a held unit in that plan and the class AI would act on it besides); when it made no order the moon follows.
    // (CcExtras: the plan for the units that join a fight is the plan's, and a unit it holds is the plan's too, in any dungeon)
    bool const extrasLive = sDungeonLeadConfig.dungeonLeadCcExtras && inCombat && DungeonLead::CcOpen::GroupActive(groupKey);
    bool const markCc = sDungeonLeadConfig.dungeonLeadMarkCc &&
                        !(ccOpen && (!inCombat || DungeonLead::CcOpen::GroupActive(groupKey))) && !extrasLive &&
                        !(inCombat && DungeonLead::CcOpen::InFightPending(botAI, st));
    // the units a crowd control order or marker is for are not kill targets (a unit has one icon only: a skull on a
    // planned unit takes its marker away)
    std::vector<uint64_t> ordered;
    if (ccOpen || extrasLive)
        DungeonLead::CcOpen::OrderedTargets(groupKey, ordered);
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
            if (BurstWaits(group, c))
                continue;  // it goes off when it is killed: no target before the members have left it
            {
                // a critter, a unit that is no enemy of the party and, in a fight, one with no threat on a member is no kill target
                // a critter that has a party member as its victim is a fighter like any other
                bool victimOnParty = false;
                if (inCombat)
                {
                    Unit* v = c->GetVictim();
                    Player* vp = v ? v->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
                    victimOnParty = vp && group->IsMember(vp->GetGUID());
                }
                bool const critterType = c->GetCreatureType() == CREATURE_TYPE_CRITTER;
                bool const totemLike = c->IsTotem() || c->GetCreatureType() == CREATURE_TYPE_TOTEM;
                bool threat = false;
                if (inCombat && !victimOnParty && !critterType && !totemLike)
                    for (GroupReference* r = group->GetFirstMember(); r && !threat; r = r->next())
                        threat = r->GetSource() && c->GetThreatMgr().IsThreatenedBy(r->GetSource());
                DungeonLeadKernel::EnemyKind const kind = DungeonLeadKernel::MakeEnemyKind(
                    critterType, c->IsHostileTo(bot), totemLike, inCombat, victimOnParty, threat);
                if (!DungeonLeadKernel::CountsAsEnemy(kind))
                    continue;
            }
            if (DungeonLead::EvadeVerdictFor(bot, st, c) == DungeonLeadKernel::EvadeVerdict::Evading)
                continue;  // in evade mode (it beats nobody): no mark, no plan, until it is out of it
            float const d = c->GetExactDist(ax, ay, az);
            bool const totemLike = c->IsTotem() || c->GetCreatureType() == CREATURE_TYPE_TOTEM;
            bool const runningForHelp = inCombat && c->IsInCombat() && IsRunningForHelp(c);
            // a mob running for help is the first kill target while it is within the leash radius of
            // the anchor; beyond it the party is not sent after it (the tank holds, ranged members
            // finish it or it comes back)
            // (the flee guard: a unit at the end of its health is a kill target as far as the fight reaches, for the members that
            // have a ranged attack to finish it; the tank is held back from it by the leash multiplier)
            bool const guarded = runningForHelp && DungeonLead::FleeGuard::Guarded(c, bot);
            bool const fleeing = DungeonLeadKernel::FleeingIsTarget(runningForHelp, d, leash) ||
                                 DungeonLeadKernel::FleeGuardIsTarget(guarded, d, kFightRadius);
            if (guarded && std::find(st.fleeGuardReported.begin(), st.fleeGuardReported.end(), guid) == st.fleeGuardReported.end())
            {
                st.fleeGuardReported.push_back(guid);
                DungeonLead::RecordEventV2(botAI, "flee_guard",
                                           DungeonLeadKernel::JsonLine()
                                               .Str("what", "target")
                                               .Str("unit", c->GetName())
                                               .Num("entry", uint32_t(c->GetEntry()))
                                               .Num("health_pct", uint32_t(c->GetHealthPct()))
                                               .Num("dist", d)
                                               .Bool("within_leash", d <= leash)
                                               .Num("fight_id", uint32_t(st.fightId))
                                               .Done());
            }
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
                // an enemy totem in the fight area counts even when it isn't flagged in combat; so does a ward that an enemy
                // summoned (the totem creature type without the totem's unit mask), through its summoner as well
                ff.inCombat = c->IsInCombat();
                ff.totem = totemLike;
                if (totemLike)
                {
                    Unit* owner = c->GetOwner();
                    if (!owner)
                        if (TempSummon const* summon = c->ToTempSummon())
                            owner = summon->GetSummonerUnit();
                    ff.ownerFights = owner && owner != c && owner->IsAlive() && owner->IsInCombat() &&
                                     owner->GetExactDist(ax, ay, az) <= radius;
                }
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
                bf.boss = IsBoss(c) || (route && DungeonPacks::IsRouteBossUnit(*route, c));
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
            t.totem = totemLike;
            // (a root on a guarded unit is the party's own stop, not a hold: it is killed)
            t.controlled = !guarded && (c->HasBreakableByDamageCrowdControlAura() ||
                           std::find(ordered.begin(), ordered.end(), guid.GetRawValue()) != ordered.end());
            t.ccRefused = std::find(st.ccFailed.begin(), st.ccFailed.end(), guid) != st.ccFailed.end();
            t.fleeing = fleeing;
            t.killFirst = killFirst && std::find(killFirst->begin(), killFirst->end(), c->GetEntry()) != killFirst->end();
            if (inCombat && DungeonLeadKernel::StandRuleCovers(sDungeonLeadConfig.dungeonLeadMeleeStand, heroicMap,
                                                               DungeonPullController::RowKeepsSpot(bot)))
            {
                float const tankYd = bot->GetDistance(c);
                t.apart = DungeonLeadKernel::UnitStandsApart(
                    true, t.boss, c->isMoving(), tankYd,
                    tankYd > DungeonLeadKernel::kMeleeStandTankYd && DungeonPullController::IdleEnemyBeside(bot, c));
            }
            // only for a mob that could get the moon at all (the spell checks are not free)
            if (markCc && t.elite && !t.boss && !t.totem)
                t.ccCastable = PartyCanCc(group, c, sDungeonLeadConfig.dungeonLeadCcExtras);
            candidates.push_back(t);
            guids.push_back(guid);
        }
    }

    // The threat table's kill order: a weak unit first, then the units the pack plan (or a boss plan) names, then the rows'
    // order class (the heroic row in a heroic dungeon); two units of one class are told apart by their distance. Before a
    // pull the table ranks only the row's own pack (what stands near its lead; a boss row has no other), the units of a
    // neighbouring group come after it, and a pack plan has to fit the row's own pack. A unit without a row keeps the
    // module's own rank.
    DungeonThreat::Plan const* needPlan = nullptr;  // the pack plan that fits the group, for the need of crowd control below
    if (DungeonLeadKernel::ThreatTableCovers(sDungeonLeadConfig.dungeonLeadThreatTable, heroicMap) && candidates.size() > 1)
    {
        DungeonThreatMgr& mgr = DungeonThreatMgr::instance();
        bool const ownOnly = !inCombat && !pack.bossPack;
        auto const own = [&](size_t i) { return !ownOnly || candidates[i].distToAnchor <= DungeonPacks::kMemberRadius; };
        std::vector<uint32_t> present;
        uint32_t livingUnits = 0;
        for (size_t i = 0; i < guids.size(); ++i)
            if (own(i))
                if (Creature* c = botAI->GetCreature(guids[i]))
                {
                    ++livingUnits;
                    if (std::find(present.begin(), present.end(), c->GetEntry()) == present.end())
                        present.push_back(c->GetEntry());
                }
        DungeonThreat::Plan const* plan = DungeonLeadKernel::ThreatPlanFor(mgr.Plans(), bot->GetMapId(), present, livingUnits);
        needPlan = plan;
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            if (!own(i))
            {
                candidates[i].otherGroup = true;
                continue;
            }
            if (Creature* c = botAI->GetCreature(guids[i]))
                candidates[i].threatKey = DungeonLeadKernel::ThreatKillKey(mgr.Get(), plan, c->GetEntry(), heroicMap);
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
    prev.third = idOf(st.targetThird);
    // the square is free to be a kill target in a fight and while no crowd control order uses it
    bool const squareFree = inCombat && !DungeonLead::CcOpen::IconWanted(groupKey, DungeonLeadKernel::kIconSquare);
    // The older single moon is put on a new unit only when the group needs a hold (AiPlayerbot.DungeonLead.CcNeed): the size rule
    // of DungeonLeadKernel::CcNeedHolds, with the pack plan of the table when there is one (a boss plan counts as a boss).
    bool newCc = true;
    if (markCc && DungeonLeadKernel::CcNeedCovers(sDungeonLeadConfig.dungeonLeadCcNeed, heroicMap))
    {
        DungeonLeadKernel::CcNeedFacts need;
        need.covered = true;
        need.units = uint32_t(candidates.size());
        for (DungeonLeadKernel::TargetCandidate const& c : candidates)
        {
            need.boss = need.boss || c.boss;
            need.strong += DungeonLeadKernel::CcStrongTarget(c) ? 1u : 0u;
        }
        DungeonLeadKernel::CcNeedUsePlan(need, needPlan);
        newCc = DungeonLeadKernel::CcNeedHolds(need) != 0;
    }
    DungeonLeadKernel::TargetPlan const plan =
        killOrder ? DungeonLeadKernel::PickKillOrder(candidates, prev, markCc, squareFree, newCc)
                  : DungeonLeadKernel::PickTargetPlan(candidates, prev, markCc, newCc);

    ObjectGuid const primary = guidOf(plan.primary);
    ObjectGuid const secondary = guidOf(plan.secondary);
    ObjectGuid const cc = guidOf(plan.cc);
    ObjectGuid const third = guidOf(plan.third);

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
    if (primary != st.targetPrimary || secondary != st.targetSecondary || cc != st.targetCc || third != st.targetThird)
    {
        st.targetPrimary = primary;
        st.targetSecondary = secondary;
        st.targetCc = cc;
        st.targetThird = third;
        if (!primary.IsEmpty() || !secondary.IsEmpty() || !cc.IsEmpty())
        {
            std::string line = "primary=" + NameOf(botAI, primary) + " secondary=" + NameOf(botAI, secondary) +
                               " cc=" + NameOf(botAI, cc);
            if (killOrder)
                line += " third=" + NameOf(botAI, third);
            line += " candidates=" + std::to_string(candidates.size());
            if (auto const apart = std::count_if(candidates.begin(), candidates.end(),
                                                 [](DungeonLeadKernel::TargetCandidate const& c) { return c.apart; }))
                line += " apart=" + std::to_string(apart);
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
    // (and while the party rests or no pull is under way: DungeonLeadKernel::MarksWait - the plan already names the
    // next row's unit, and a damage dealer would open that fight)
    bool const holdMarks = standHeld || st.pullMemberFights || MarksWait(botAI, st);
    if (holdMarks)
    {
        changed |= SyncMark(botAI, group, RtiTargetValue::skullIndex, ObjectGuid::Empty, st.skullGuid, ordered, st);
        changed |= SyncMark(botAI, group, RtiTargetValue::crossIndex, ObjectGuid::Empty, st.crossGuid, ordered, st);
        changed |= SyncMark(botAI, group, RtiTargetValue::squareIndex, ObjectGuid::Empty, st.squareGuid, ordered, st);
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
            changed |= SyncMark(botAI, group, RtiTargetValue::skullIndex, primary, st.skullGuid, ordered, st);
        if (!secondary.IsEmpty())
            changed |= SyncMark(botAI, group, RtiTargetValue::crossIndex, secondary, st.crossGuid, ordered, st);
        // the square: the third kill target in a fight; down again when the unit is gone, when a crowd control
        // order wants the icon, or when the fight is over (it stays free for the plan made with the next pull)
        if (killOrder)
            changed |= SyncMark(botAI, group, RtiTargetValue::squareIndex, third, st.squareGuid, ordered, st);
    }

    // The moon has its own lifecycle (DungeonLead::CheckCcMark releases it when CC doesn't land in
    // time): place it only when no CC mark of ours is live.
    if (!cc.IsEmpty() && markCc && !holdMarks)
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
    // Every enemy of the fight is under breakable crowd control, whoever put it there (a class AI's own sheep as much as an order of
    // ours): the bots' target filters skip a held unit, so the party would wait for the hold to run out. Open on the plan's
    // primary: the hold is taken off it as a hit would, and the leader attacks it; the next one has its turn when it is dead.
    if (inCombat && !holdMarks)
    {
        uint64_t const openId = DungeonLeadKernel::ControlledOpening(candidates, plan, EnemyFightsFree(bot, group, st));
        Creature* held = openId ? botAI->GetCreature(guidOf(openId)) : nullptr;
        if (held && held->IsAlive() && held->HasBreakableByDamageCrowdControlAura() &&
            std::find(ordered.begin(), ordered.end(), held->GetGUID().GetRawValue()) == ordered.end() && !MemberAttacks(group, held) &&
            DungeonLeadKernel::ControlledOpenDue(st.ccdOpenGuid == held->GetGUID(), GetMSTimeDiffToNow(st.ccdOpenTs)))
        {
            st.ccdOpenGuid = held->GetGUID();
            st.ccdOpenTs = getMSTime();
            uint32 const broken = BreakPartyHold(bot, group, held);
            if (group->GetTargetIcon(RtiTargetValue::skullIndex) != held->GetGUID())
                group->SetTargetIcon(RtiTargetValue::skullIndex, bot->GetGUID(), held->GetGUID());
            st.skullGuid = held->GetGUID();
            botAI->DoSpecificAction("attack rti target", Event(), /*silent*/ true);
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} every enemy is held: opening on {} ({} hold(s) taken off)",
                     bot->GetName(), held->GetName(), broken);
            DungeonLead::RecordEvent(botAI, "cc_open_all_held",
                                     std::string(held->GetName()) + " candidates=" + std::to_string(candidates.size()) +
                                         " broken=" + std::to_string(broken));
            changed = true;
        }
    }
    return changed;
}

namespace
{
    // The taunts of a tank class, in the order they are tried: the spell and whether it is cast on the unit (else on the victim,
    // Righteous Defense). CanCastSpell judges the spell as the class AI does (known, off cooldown, mana or rage, range, sight).
    struct PeelSpell
    {
        char const* name;
        bool onVictim;
    };

    std::vector<PeelSpell> PeelSpellsFor(Player* bot)
    {
        switch (bot->getClass())
        {
            case CLASS_WARRIOR:      return {{"taunt", false}, {"mocking blow", false}};
            case CLASS_PALADIN:      return {{"righteous defense", true}, {"hand of reckoning", false}};
            case CLASS_DRUID:        return {{"growl", false}};
            case CLASS_DEATH_KNIGHT: return {{"dark command", false}};
            default:                 return {};
        }
    }
}

bool DungeonTargetManager::PeelHealer(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !bot->IsAlive() || !bot->IsInWorld() || !DungeonLead::InFiveMan(bot) || !PlayerbotAI::IsTank(bot) ||
        !DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadHealerPeel, bot->GetMap() && bot->GetMap()->IsHeroic()) ||
        !DungeonPartyState::LeaderFightsEnemy(bot) || bot->HasUnitState(UNIT_STATE_LOST_CONTROL))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    if (!st.anchorSet)
        return false;
    float const leashRadius = st.anchorRadius > 0.f ? st.anchorRadius : sDungeonLeadConfig.dungeonLeadCombatLeashRadius;

    std::vector<DungeonLeadKernel::PeelCandidate> candidates;
    std::vector<Creature*> units;
    std::vector<Player*> victims;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != bot->GetMap())
            continue;
        // a tank is the leader and any other tank of the party (an off-tank's taunts are not fought with): by its strategy for a
        // bot, by its talents and form for a player
        bool const isTank = m == bot || PlayerbotAI::IsTank(m);
        bool healerKnown = false, healer = false;
        for (Unit* a : m->getAttackers())
        {
            Creature* c = a ? a->ToCreature() : nullptr;
            if (!c || !c->IsInWorld() || !c->IsAlive() || c->IsPet() || c->IsTotem() || c->IsTrigger() || c->IsInEvadeMode() ||
                c->GetVictim() != m || c->HasBreakableByDamageCrowdControlAura() ||
                DungeonLeadKernel::StuckIgnored(st.stuckIgnored, c->GetGUID().GetRawValue()))
                continue;
            if (!healerKnown)
            {
                healer = !isTank && PlayerbotAI::IsHeal(m, /*bySpec*/ true);
                healerKnown = true;
            }
            DungeonLeadKernel::PeelCandidate pc;
            pc.id = candidates.size() + 1;
            pc.onTank = isTank;
            pc.onHealer = healer;
            pc.distToTank = bot->GetExactDist(c);
            // the leash as it holds for the tank's own attack (DungeonLeadMultiplier): a unit on a member is chased to the pickup bound
            pc.chaseOk = DungeonLeadKernel::ChaseAllowed(
                DungeonLeadKernel::MakeLeashFacts(true, true, true, c->GetExactDist(st.anchorX, st.anchorY, st.anchorZ), true, m == bot,
                                                  m == bot ? 0.0f : bot->GetExactDist(m), false),
                leashRadius, sDungeonLeadConfig.dungeonLeadPickupRadius);
            candidates.push_back(pc);
            units.push_back(c);
            victims.push_back(m);
        }
    }
    if (candidates.empty())
        return false;

    DungeonLeadKernel::PeelFacts facts;
    if (Unit* current = botAI->GetAiObjectContext()->GetValue<Unit*>("current target")->Get())
        if (current->IsAlive())
            if (Unit* v = current->GetVictim())
                facts.tankTargetOnTank = v == bot;
    uint32 const now = getMSTime() ? getMSTime() : 1;
    if (!st.peelGuid.IsEmpty())
    {
        facts.msSinceLast = getMSTimeDiff(st.peelTs, now);
        for (size_t i = 0; i < units.size(); ++i)
            if (units[i]->GetGUID() == st.peelGuid)
                facts.lastId = candidates[i].id;
        if (!facts.lastId)
            facts.lastId = UINT64_MAX;  // a unit that is gone: the turn to the next is a new one, but only after the gap
    }
    DungeonLeadKernel::PeelPick const pick = DungeonLeadKernel::PickPeel(candidates, facts);
    if (!pick.id)
        return false;
    Creature* unit = units[pick.id - 1];
    Player* victim = victims[pick.id - 1];

    // the class taunt first, as far as the spell goes
    char const* method = "attack";
    char const* spellUsed = "";
    for (PeelSpell const& spell : PeelSpellsFor(bot))
    {
        // Mocking Blow is a Battle Stance spell: a tank in Defensive Stance would only be refused (or leave its stance)
        if (std::string_view(spell.name) == "mocking blow" && bot->GetShapeshiftForm() != FORM_BATTLESTANCE)
            continue;
        Unit* target = spell.onVictim ? static_cast<Unit*>(victim) : static_cast<Unit*>(unit);
        if (botAI->CanCastSpell(spell.name, target) && botAI->CastSpell(spell.name, target))
        {
            method = "taunt";
            spellUsed = spell.name;
            break;
        }
    }
    // and the unit as the tank's own target, whatever the taunt did: the tank's attack builds the threat that keeps it.
    // A caster the tank does not leave its spot for is only taunted: the tank goes on with the enemy that is at it.
    Creature* own = unit;
    bool const left = DungeonPullController::PullStandLeavesAway(botAI, unit);
    if (left)
        for (Unit* a : bot->getAttackers())
        {
            Creature* c = a ? a->ToCreature() : nullptr;
            if (c && c->IsAlive() && c->GetVictim() == bot && !c->IsTotem() && !c->HasBreakableByDamageCrowdControlAura() &&
                bot->IsWithinMeleeRange(c) && (own == unit || c == bot->GetVictim()))
                own = c;
        }
    bool const alreadyOn = bot->GetVictim() == own;
    if (!alreadyOn)
    {
        botAI->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(own);
        botAI->GetAiObjectContext()->GetValue<GuidVector>("prioritized targets")->Set({own->GetGUID()});
        botAI->DoSpecificAction("melee", Event(), /*silent*/ true);
    }
    st.peelGuid = unit->GetGUID();
    st.peelTs = now;
    if (st.peelToldGuid != unit->GetGUID() || getMSTimeDiff(st.peelToldTs, now) >= 10000)
    {
        st.peelToldGuid = unit->GetGUID();
        st.peelToldTs = now;
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} peel: {} is on {} ({}{}{})", bot->GetName(), unit->GetName(),
                 victim->GetName(), method, *spellUsed ? " " : "", spellUsed);
        DungeonLeadKernel::JsonLine j;
        j.Str("unit", unit->GetName())
            .Num("entry", uint32_t(unit->GetEntry()))
            .Str("victim", victim->GetName())
            .Bool("victim_healer", pick.healer)
            .Bool("victim_real_player", !DungeonLead::IsBotActor(victim))
            .Str("method", method)
            .Str("spell", spellUsed)
            .Num("dist", bot->GetExactDist(unit))
            .Bool("left_away", left)
            .Num("fight_id", uint32_t(st.fightId));
        DungeonLead::RecordEventV2(botAI, "healer_peel", j.Done());
    }
    return true;
}

bool DungeonTargetManager::GoToFarFight(PlayerbotAI* botAI)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !bot->IsInWorld() || !DungeonLead::InFiveMan(bot) ||
        !CcOpenCovers(sDungeonLeadConfig.dungeonLeadHealerPeel, bot->GetMap() && bot->GetMap()->IsHeroic()))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());

    struct Fighter
    {
        Creature* unit;
        Player* victim;
        bool onHealer;
    };
    std::vector<Fighter> fighters;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != bot->GetMap())
            continue;
        for (Unit* a : m->getAttackers())
        {
            Creature* c = a ? a->ToCreature() : nullptr;
            if (c && c->IsInWorld() && c->IsAlive() && !c->IsPet() && !c->IsTotem() && !c->IsTrigger() && !c->IsInEvadeMode() &&
                c->GetVictim() == m && !StuckIgnored(st.stuckIgnored, c->GetGUID().GetRawValue()))
                fighters.push_back({c, m, PlayerbotAI::IsHeal(m, /*bySpec*/ true)});
        }
    }
    if (fighters.empty())
    {
        st.farFight.clear();
        return false;
    }

    uint32 const now = getMSTime();
    bool ordered = false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != bot->GetMap() || !DungeonLead::IsBotActor(m))
            continue;
        // a healer's work is the beaten member, not the enemy
        bool const heals = PlayerbotAI::IsHeal(m, /*bySpec*/ true);
        float const nearYd = heals ? kFarFightHealNearYd : kFarFightNearYd;
        std::vector<FarFightUnit> units;
        for (size_t i = 0; i < fighters.size(); ++i)
        {
            Unit* goal = heals ? static_cast<Unit*>(fighters[i].victim) : static_cast<Unit*>(fighters[i].unit);
            FarFightUnit u;
            u.id = i + 1;
            u.onBot = fighters[i].victim == m;
            u.onHealer = fighters[i].onHealer;
            u.distYd = m->GetExactDist(goal);
            u.inSight = !u.onBot && u.distYd <= nearYd && m->IsWithinLOSInMap(goal);
            units.push_back(u);
        }
        uint64_t const pick = m->IsInCombat() ? PickFarFight(units, nearYd) : 0;
        Creature* unit = pick ? fighters[pick - 1].unit : nullptr;
        bool const free = unit && !m->HasUnitState(UNIT_STATE_LOST_CONTROL | UNIT_STATE_ROOT) && !m->GetVehicle() &&
                          !m->IsInWater() && !m->IsFalling() && !m->IsNonMeleeSpellCast(false, false, true) &&
                          !DungeonLead::InJumpFlight(m) && !DungeonLead::AvoidingArea(m) && !DungeonLead::CcOpen::HasOrder(m) &&
                          (m != bot || !DungeonPullController::PullStandLeavesAway(botAI, unit));
        FarFightClock& clock = st.farFight[m->GetGUID().GetCounter()];
        uint32 const waitedSince = clock.sinceTs;
        if (!AdvanceFarFight(clock, now, unit != nullptr, free, m->isMoving()))
            continue;

        Unit* goal = heals ? static_cast<Unit*>(fighters[pick - 1].victim) : static_cast<Unit*>(unit);
        PathGenerator path(m);
        bool const whole = path.CalculatePath(goal->GetPositionX(), goal->GetPositionY(), goal->GetPositionZ()) &&
                           path.GetPathType() == PATHFIND_NORMAL && path.getPathLength() <= kFarFightPathYd;
        float stopDist = 0.f;
        if (whole)
        {
            if (m == bot)
            {
                // the leash is measured from the fight's anchor: the fight is over there now
                Player* victim = fighters[pick - 1].victim;
                if (st.anchorSet)
                {
                    st.anchorX = victim->GetPositionX();
                    st.anchorY = victim->GetPositionY();
                    st.anchorZ = victim->GetPositionZ();
                    DungeonLead::RecordEventV2(
                        botAI, "combat_anchor_set",
                        JsonLine().Str("kind", "far_fight").Num("x", st.anchorX).Num("y", st.anchorY).Num("z", st.anchorZ)
                            .Num("radius", st.anchorRadius > 0.f ? st.anchorRadius : sDungeonLeadConfig.dungeonLeadCombatLeashRadius)
                            .Done());
                }
                botAI->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(unit);
            }
            float x = goal->GetPositionX(), y = goal->GetPositionY(), z = goal->GetPositionZ();
            if (heals || PlayerbotAI::IsRanged(m))
            {
                // only as near as the bot's spells need it: the walk ends on the path, not beside the enemy
                Movement::PointsArray const& pts = path.GetPath();
                std::vector<FarFightPoint> way;
                for (G3D::Vector3 const& v : pts)
                    way.push_back({m->GetMap()->isInLineOfSight(v.x, v.y, v.z + 2.0f, x, y, z + 2.0f, m->GetPhaseMask(),
                                                                LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing),
                                   goal->GetExactDist(v.x, v.y, v.z)});
                if (!way.empty())
                {
                    size_t const stop = FarFightStop(way, heals ? kFarFightHealStopYd : kFarFightRangedYd);
                    x = pts[stop].x;
                    y = pts[stop].y;
                    z = pts[stop].z;
                }
            }
            stopDist = goal->GetExactDist(x, y, z);
            m->GetMotionMaster()->MovePoint(0, x, y, z, FORCED_MOVEMENT_NONE, 0.0f, 0.0f, true, false);
            ordered = true;
        }
        if (!NoteFarFightWay(clock, now, unit->GetGUID().GetRawValue(), whole))
            continue;
        DungeonLead::RecordEventV2(botAI, "far_fight",
                                   JsonLine()
                                       .Str("who", m->GetName())
                                       .Bool("leader", m == bot)
                                       .Str("unit", unit->GetName())
                                       .Num("entry", uint32_t(unit->GetEntry()))
                                       .Str("victim", fighters[pick - 1].victim->GetName())
                                       .Bool("victim_healer", fighters[pick - 1].onHealer)
                                       .Num("dist", m->GetExactDist(unit))
                                       .Bool("walks", whole)
                                       .Num("path_type", uint32_t(path.GetPathType()))
                                       .Num("path_yd", path.getPathLength())
                                       .Num("stop_yd", stopDist)
                                       .Bool("heals", heals)
                                       .Num("waited_ms", uint32_t(now - waitedSince))
                                       .Num("fight_id", uint32_t(st.fightId))
                                       .Done());
    }
    return ordered;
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
