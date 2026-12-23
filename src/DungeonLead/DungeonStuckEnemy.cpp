/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonStuckEnemy.h"

#include "Creature.h"
#include "DungeonConeDodge.h"
#include "DungeonLeadActions.h"
#include "DungeonPartyState.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "DungeonTelemetryV2.h"
#include "Event.h"
#include "Group.h"
#include "Log.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "RtiTargetValue.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"
#include "Timer.h"

#include <algorithm>

using namespace DungeonLeadKernel;

namespace
{
    char const* RoleOf(Player* m)
    {
        return PlayerbotAI::IsTank(m) ? "tank" : PlayerbotAI::IsHeal(m) ? "healer" : "dps";
    }

    std::string UnitJson(Unit const* u)
    {
        JsonLine j;
        j.Str("guid", std::to_string(u->GetGUID().GetCounter()));
        if (Creature const* c = u->ToCreature())
            j.Num("spawn", uint32_t(c->GetSpawnId()));
        j.Num("entry", uint32_t(u->GetEntry()))
            .Str("name", u->GetName())
            .Num("x", u->GetPositionX())
            .Num("y", u->GetPositionY())
            .Num("z", u->GetPositionZ());
        return j.Done();
    }

    // The core roots every passenger of a vehicle for as long as it rides (a rider on its drake): that root
    // is its seat and not a spell that ends, so it excuses nothing.
    bool CrowdControlled(Unit const* u)
    {
        return u->HasBreakableByDamageCrowdControlAura() ||
               u->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING) ||
               (u->HasUnitState(UNIT_STATE_ROOT) && !u->GetVehicle());
    }

    bool RunningAway(Creature* c)
    {
        return c->HasUnitState(UNIT_STATE_FLEEING) ||
               c->GetMotionMaster()->GetCurrentMovementGeneratorType() == ASSISTANCE_MOTION_TYPE;
    }

    // A party member that can reach it swings or casts at it right now: its melee victim from close by,
    // or a cast or a shot in progress at it - both in sight, the cast within its range.
    bool SwingsAt(Player* m, Creature* c)
    {
        // the cheap tests first, the sight ray (a map query) only for a member that passes one of them: the answer is the
        // same, the ray is not made for the many members that do not swing at it
        float const d = m->GetDistance(c);
        bool swings = m->GetVictim() == c && d <= kStuckMeleeYd;
        if (!swings)
            for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_AUTOREPEAT_SPELL})
                if (Spell const* spell = m->GetCurrentSpell(type))
                    if (spell->m_targets.GetUnitTargetGUID() == c->GetGUID() && d <= kStuckCastYd)
                    {
                        swings = true;
                        break;
                    }
        return swings && m->IsWithinLOSInMap(c);
    }

    // Nobody of the party has a way to it: every living bot that could hit it (its victim and the healers aside) has had no
    // enemy in sight and found no whole path to this one (DungeonTargetManager::GoToFarFight). The core does not always call
    // such a unit cut off: one on a dock above a swimming party has a path, only an incomplete one.
    bool NoWayTo(DungeonLeadState const& st, Group* group, Creature* c)
    {
        uint32 const now = getMSTime();
        bool any = false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != c->GetMap() || m == c->GetVictim() ||
                !DungeonLead::IsBotActor(m) || PlayerbotAI::IsHeal(m, /*bySpec*/ true))
                continue;
            auto const it = st.farFight.find(m->GetGUID().GetCounter());
            if (it == st.farFight.end() || !DungeonLeadKernel::FarFightNoWay(it->second, now, c->GetGUID().GetRawValue()))
                return false;
            any = true;
        }
        return any;
    }

    // The core's own flag, or the unit stands over (or under) the member it fights, out of its reach.
    bool CutOffFromVictim(Creature* c)
    {
        if (c->CanNotReachTarget())
            return true;
        Unit* victim = c->GetVictim();
        Player* p = victim ? victim->ToPlayer() : nullptr;
        return p && p->IsInWorld() && p->GetMap() == c->GetMap() &&
               DungeonLeadKernel::StandsOverVictim(c->GetExactDist2d(p->GetPositionX(), p->GetPositionY()), c->GetPositionZ() - p->GetPositionZ(),
                                                   c->IsWithinMeleeRange(p));
    }

    StuckEnemySample SampleOf(Player* bot, Group* group, Creature* c)
    {
        StuckEnemySample s;
        s.health = c->GetHealth();
        s.maxHealth = c->GetMaxHealth();
        s.attackable = bot->IsValidAttackTarget(c);
        s.evading = c->IsInEvadeMode();
        s.unreachable = CutOffFromVictim(c) || NoWayTo(sDungeonRouteMgr.State(bot->GetGUID()), group, c);
        s.crowdControlled = CrowdControlled(c);
        s.immuneFlag = c->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC) || c->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE);
        s.fleeing = RunningAway(c);
        s.damageImmune = c->IsImmunedToDamage(SPELL_SCHOOL_MASK_NORMAL) && c->IsImmunedToDamage(SPELL_SCHOOL_MASK_MAGIC);
        s.shielded = !c->GetAuraEffectsByType(SPELL_AURA_SCHOOL_ABSORB).empty();
        float nearest = -1.0f;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != c->GetMap())
                continue;
            float const d = m->GetDistance(c);
            if (nearest < 0.0f || d < nearest)
                nearest = d;
            if (SwingsAt(m, c))
                s.partyAttacking = true;
        }
        s.nearestPartyYd = std::max(nearest, 0.0f);
        return s;
    }

    DungeonRouteStep const* CurrentStep(DungeonLeadState const& st)
    {
        DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        return route && st.stepIndex < route->steps.size() ? &route->steps[st.stepIndex] : nullptr;
    }

    // What the route needs of a unit: a dungeon boss, a locked member of the current pack, or the
    // creature the current step is about (the last two are the current step's own). Anything else the
    // party may leave alive.
    struct Requirement
    {
        char const* why = "";
        bool belongsToStep = false;
        bool required() const { return *why != '\0'; }
    };

    Requirement RequirementOf(DungeonLeadState const& st, Creature* c)
    {
        Requirement r;
        CreatureTemplate const* ct = c->GetCreatureTemplate();
        if (std::find(st.packLocked.begin(), st.packLocked.end(), c->GetGUID()) != st.packLocked.end())
        {
            r.why = "pack";
            r.belongsToStep = true;
        }
        else if (DungeonRouteStep const* step = CurrentStep(st); step && step->entry && step->entry == c->GetEntry())
        {
            r.why = "step";
            r.belongsToStep = true;
        }
        else if (c->IsDungeonBoss() || (ct && ct->rank == CREATURE_ELITE_WORLDBOSS))
            r.why = "boss";
        return r;
    }

    bool IsPartyMember(Player* bot, Unit* u)
    {
        Player* p = u ? u->ToPlayer() : nullptr;
        return p && (p == bot || bot->IsInSameGroupWith(p));
    }

    std::string MembersJson(Player* bot, Group* group, Creature* c)
    {
        std::string out = "[";
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != c->GetMap())
                continue;
            Spell const* generic = m->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            Spell const* repeating = m->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL);
            if (out.size() > 1)
                out += ",";
            out += JsonLine()
                       .Str("name", m->GetName())
                       .Str("role", RoleOf(m))
                       .Bool("bot", DungeonLead::IsBotActor(m))
                       .Bool("leader", m == bot)
                       .Num("dist", m->GetDistance(c))
                       .Bool("los", m->IsWithinLOSInMap(c))
                       .Bool("sees_it", m->CanSeeOrDetect(c))
                       .Bool("targets_it", m->GetTarget() == c->GetGUID())
                       .Bool("victim_is_it", m->GetVictim() == c)
                       .Bool("on_threat_list", c->GetThreatMgr().IsThreatenedBy(m))
                       .Num("spell", uint32_t(generic ? generic->m_spellInfo->Id : 0))
                       .Bool("casting_at_it", generic && generic->m_targets.GetUnitTargetGUID() == c->GetGUID())
                       .Num("autorepeat", uint32_t(repeating ? repeating->m_spellInfo->Id : 0))
                       .Bool("moving", m->isMoving())
                       .Num("attackers", uint32_t(m->getAttackers().size()))
                       .Bool("in_combat", m->IsInCombat())
                       .Num("health_pct", uint32_t(m->GetHealthPct()))
                       .Num("mana_pct", uint32_t(m->GetPowerPct(POWER_MANA)))
                       .Done();
        }
        return out + "]";
    }

    // The evidence of the first report: everything that tells why nobody can hurt it.
    std::string DetectedJson(DungeonLeadState const& st, Player* bot, Group* group, Creature* c,
                             StuckEnemyTracker const& t, StuckDecision const& d, StuckEnemySample const& s, uint32_t now,
                             uint32_t msSinceKill, Requirement const& req)
    {
        Unit* victim = c->GetVictim();
        Player* victimPlayer = victim ? victim->ToPlayer() : nullptr;
        Unit* cannotReach = c->GetCannotReachTarget() ? ObjectAccessor::GetUnit(*bot, c->GetCannotReachTarget()) : nullptr;
        PathGenerator probe(bot);
        probe.CalculatePath(c->GetPositionX(), c->GetPositionY(), c->GetPositionZ());
        CreatureData const* spawn = c->GetSpawnId() ? sObjectMgr->GetCreatureData(c->GetSpawnId()) : nullptr;
        JsonLine j;
        j.Str("phase", "detected")
            .Raw("unit", UnitJson(c))
            .Num("health_pct", uint32_t(c->GetHealthPct()))
            .Num("health", uint64_t(s.health))
            .Num("max_health", uint64_t(s.maxHealth))
            .Bool("attackable", s.attackable)
            .Bool("evading", s.evading)
            .Bool("unreachable", s.unreachable)
            .Bool("crowd_controlled", s.crowdControlled)
            .Bool("immune_flag", s.immuneFlag)
            .Bool("fleeing", s.fleeing)
            .Bool("core_ignores_damage", c->IsEvadingAttacks())
            .Bool("damage_immune", s.damageImmune)
            .Bool("shielded", s.shielded)
            .Bool("party_attacking", s.partyAttacking)
            .Bool("polymorphed", c->IsPolymorphed())
            .Bool("seen_by_leader", bot->CanSeeOrDetect(c))
            .Bool("in_combat", c->IsInCombat())
            .Num("ms_no_damage", d.msNoDamage)
            .Num("ms_unreachable", d.msUnreachable)
            .Num("ms_tracked", now - t.seenTs)
            .Num("ms_since_kill", msSinceKill)
            .Num("fight_id", uint32_t(st.fightId))
            .Num("fight_ms", uint32_t(st.fightStartTs ? GetMSTimeDiffToNow(st.fightStartTs) : 0))
            .Bool("required", req.required())
            .Str("required_why", req.why)
            .Bool("belongs_to_step", req.belongsToStep)
            .Str("victim", victim ? victim->GetName() : "")
            .Str("victim_role", victimPlayer ? RoleOf(victimPlayer) : "")
            .Bool("victim_in_party", IsPartyMember(bot, victim))
            .Bool("victim_real_player", victimPlayer && !DungeonLead::IsBotActor(victimPlayer))
            .Str("cannot_reach", cannotReach ? cannotReach->GetName() : "")
            .Num("threat_list_size", uint32_t(c->GetThreatMgr().GetThreatListSize()))
            .Num("motion", uint32_t(c->GetMotionMaster()->GetCurrentMovementGeneratorType()))
            .Bool("moving", c->isMoving())
            .Num("leader_dist", bot->GetDistance(c))
            .Num("leader_dz", c->GetPositionZ() - bot->GetPositionZ())
            .Num("path_type", uint32_t(probe.GetPathType()))
            .Num("best_party_yd", t.bestYd);
        if (spawn)
            j.Num("home_x", spawn->posX).Num("home_y", spawn->posY).Num("home_z", spawn->posZ)
                .Num("home_dist", c->GetExactDist(spawn->posX, spawn->posY, spawn->posZ));
        j.Raw("members", MembersJson(bot, group, c));
        return j.Done();
    }

    void Report(PlayerbotAI* botAI, Creature* c, char const* phase, std::string const& detail, std::string const& payload)
    {
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} stuck enemy {} {}: {}", botAI->GetBot()->GetName(), c->GetName(),
                 phase, detail);
        DungeonLead::RecordEvent(botAI, "stuck_enemy", std::string("phase=") + phase + " " + c->GetName() + " " + detail,
                                 payload);
    }

    // The bot a unit fights can walk to it now: it is free to move, near, and a whole path leads there.
    constexpr float kStepToMaxYd = 12.0f;
    constexpr float kStepToMaxPathYd = 25.0f;
    bool CanStepTo(Player* victim, Creature* c)
    {
        if (!victim || !victim->IsAlive() || victim->GetMap() != c->GetMap() || victim->GetVehicle() || victim->isMoving() ||
            victim->HasUnitState(UNIT_STATE_ROOT | UNIT_STATE_STUNNED | UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING) ||
            victim->IsNonMeleeSpellCast(false, false, true) || DungeonLead::InJumpFlight(victim) ||
            DungeonLead::AvoidingArea(victim) || !victim->IsWithinDistInMap(c, kStepToMaxYd) ||
            victim->GetExactDist(c->GetPositionX(), c->GetPositionY(), c->GetPositionZ()) < 0.8f)
            return false;
        PathGenerator path(victim);
        return path.CalculatePath(c->GetPositionX(), c->GetPositionY(), c->GetPositionZ()) &&
               path.GetPathType() == PATHFIND_NORMAL && path.getPathLength() <= kStepToMaxPathYd;
    }

    // The skull on it again (and as the plan's primary, so the next plan keeps it), our moon off it,
    // and the attack order the pull uses.
    void Retarget(PlayerbotAI* botAI, DungeonLeadState& st, Group* group, Creature* c)
    {
        Player* bot = botAI->GetBot();
        st.ccFailed.erase(std::remove(st.ccFailed.begin(), st.ccFailed.end(), c->GetGUID()), st.ccFailed.end());
        if (st.ccGuid == c->GetGUID())
        {
            if (group->GetTargetIcon(RtiTargetValue::moonIndex) == c->GetGUID())
                group->SetTargetIcon(RtiTargetValue::moonIndex, bot->GetGUID(), ObjectGuid::Empty);
            st.ccGuid.Clear();
        }
        if (st.targetThird == c->GetGUID())
            st.targetThird.Clear();
        if (st.targetCc == c->GetGUID())
            st.targetCc.Clear();
        if (st.targetSecondary == c->GetGUID())
            st.targetSecondary.Clear();
        st.targetPrimary = c->GetGUID();
        group->SetTargetIcon(RtiTargetValue::skullIndex, bot->GetGUID(), c->GetGUID());
        st.skullGuid = c->GetGUID();
        botAI->DoSpecificAction("attack rti target", Event(), /*silent*/ true);
    }

    bool HoldsFightWith(Player* m, Creature* c)
    {
        return m->GetVictim() == c || m->getAttackers().count(c) != 0 ||
               m->GetCombatManager().GetPvECombatRefs().count(c->GetGUID()) != 0 || c->GetThreatMgr().IsThreatenedBy(m);
    }

    // Takes the party's bots out of the fight with the unit: a same-map teleport ends the bot's combat
    // and clears its threat and combat references with every enemy, so no bot is left holding a combat
    // flag that keeps it at the unit. Each bot goes to the leader's spot (the leader stays where it is);
    // a real player is never moved.
    std::string ReleaseMembers(PlayerbotAI* botAI, Group* group, Creature* c)
    {
        Player* bot = botAI->GetBot();
        std::vector<Player*> holders;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (m && m->IsInWorld() && m->IsAlive() && m->GetMap() == c->GetMap() && DungeonLead::IsBotActor(m) &&
                HoldsFightWith(m, c))
                holders.push_back(m);
        }
        std::string names = "[";
        for (Player* m : holders)
        {
            float const x = bot->GetPositionX(), y = bot->GetPositionY(), z = bot->GetPositionZ(), o = bot->GetOrientation();
            if (DungeonLead::TeleportMember(botAI, m, m->GetMapId(), m == bot ? m->GetPositionX() : x,
                                            m == bot ? m->GetPositionY() : y, m == bot ? m->GetPositionZ() : z,
                                            m == bot ? m->GetOrientation() : o, "stuck_enemy", "stuck_enemy"))
                names += (names.size() > 1 ? "," : "") + std::string("\"") + m->GetName() + "\"";
        }
        return names + "]";
    }

    // Takes the unit out of the module's combat rule: it holds no combat flag for the brain, the
    // readiness, the walk or the target plan, none of our marks stay on it, and the bots it holds are
    // released from it. Returns the released bots as a JSON array of names.
    std::string Quarantine(PlayerbotAI* botAI, DungeonLeadState& st, Group* group, Creature* c, uint32_t now)
    {
        Player* bot = botAI->GetBot();
        StuckIgnoreEntry* e = FindStuckIgnore(st.stuckIgnored, c->GetGUID().GetRawValue());
        if (!e)
        {
            st.stuckIgnored.emplace_back();
            e = &st.stuckIgnored.back();
            e->id = c->GetGUID().GetRawValue();
        }
        e->active = true;
        e->sinceTs = now;
        e->x = c->GetPositionX();
        e->y = c->GetPositionY();
        e->z = c->GetPositionZ();
        e->unreachableSeenTs = CutOffFromVictim(c) ? now : 0;
        e->lastHealth = c->GetHealth();
        Unit* victim = c->GetVictim();
        e->victimId = victim ? victim->GetGUID().GetRawValue() : 0;
        e->victimHealth = victim ? victim->GetHealth() : 0;
        auto const release = [&](int8 index, ObjectGuid& owned)
        {
            if (owned == c->GetGUID() && group->GetTargetIcon(index) == c->GetGUID())
                group->SetTargetIcon(index, bot->GetGUID(), ObjectGuid::Empty);
            if (owned == c->GetGUID())
                owned.Clear();
        };
        release(RtiTargetValue::skullIndex, st.skullGuid);
        release(RtiTargetValue::crossIndex, st.crossGuid);
        release(RtiTargetValue::squareIndex, st.squareGuid);
        release(RtiTargetValue::moonIndex, st.ccGuid);
        if (st.targetPrimary == c->GetGUID())
            st.targetPrimary.Clear();
        if (st.targetSecondary == c->GetGUID())
            st.targetSecondary.Clear();
        if (st.targetCc == c->GetGUID())
            st.targetCc.Clear();
        st.stuckLeftOutTs = now;
        st.stuckHeldTold = false;
        return ReleaseMembers(botAI, group, c);
    }

    // After a unit was left out: says when the party walked on (the brain is Travelling again), or that
    // it has not within a minute and who still holds a combat flag.
    void WatchWalkOn(PlayerbotAI* botAI, DungeonLeadState& st, uint32_t now)
    {
        if (!st.stuckLeftOutTs)
            return;
        uint32_t const ms = now - st.stuckLeftOutTs;
        Player* bot = botAI->GetBot();
        if (st.state == LeadState::Travelling)
        {
            DungeonLead::RecordEvent(botAI, "stuck_enemy", "phase=walked_on ms=" + std::to_string(ms),
                                     JsonLine()
                                         .Str("phase", "walked_on")
                                         .Num("ms", ms)
                                         .Num("step", uint32_t(st.stepIndex))
                                         .Bool("held_told", st.stuckHeldTold)
                                         .Done());
            st.stuckLeftOutTs = 0;
            return;
        }
        if (ms >= kStuckWalkWatchMs)
        {
            st.stuckLeftOutTs = 0;
            return;
        }
        if (ms < kStuckHeldReportMs || st.stuckHeldTold)
            return;
        st.stuckHeldTold = true;
        std::string holders = "[";
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* m = ref->GetSource();
                if (!m || !m->IsInWorld() || !m->IsAlive() || !m->IsInCombat())
                    continue;
                holders += (holders.size() > 1 ? "," : "") +
                           JsonLine()
                               .Str("name", m->GetName())
                               .Bool("leader", m == bot)
                               .Bool("bot", DungeonLead::IsBotActor(m))
                               .Num("combat_refs", uint32_t(m->GetCombatManager().GetPvECombatRefs().size()))
                               .Num("attackers", uint32_t(m->getAttackers().size()))
                               .Bool("rule_counts", DungeonPartyState::MemberFightsEnemy(bot, m))
                               .Done();
            }
        DungeonLead::RecordEvent(botAI, "stuck_enemy", "phase=held ms=" + std::to_string(ms),
                                 JsonLine()
                                     .Str("phase", "held")
                                     .Num("ms", ms)
                                     .Str("state", DungeonLeadKernel::ToString(st.state))
                                     .Raw("holders", holders + "]")
                                     .Done());
    }

    // A unit left out comes back into the combat rule when it hurts somebody or is hurt, fights the
    // party again, moves, or after a long while. A unit that died, or left the world, is forgotten:
    // its guid belongs to its next life.
    void RestoreIgnored(PlayerbotAI* botAI, DungeonLeadState& st, uint32_t now)
    {
        Player* bot = botAI->GetBot();
        for (StuckIgnoreEntry& e : st.stuckIgnored)
        {
            // dead or gone, left out or not: the entry goes with the unit
            Unit* u = ObjectAccessor::GetUnit(*bot, ObjectGuid(e.id));
            Creature* c = u ? u->ToCreature() : nullptr;
            if (!c || !c->IsInWorld() || !c->IsAlive())
            {
                e.active = false;
                e.id = 0;  // spent: erased below
                continue;
            }
            if (!e.active)
                continue;
            if (CutOffFromVictim(c))
                e.unreachableSeenTs = now;
            StuckIgnoreFacts f;
            f.msIgnored = now - e.sinceTs;
            f.damageImmune = StuckIgnoreUnreachable(e, now);
            f.movedYd = c->GetExactDist(e.x, e.y, e.z);
            f.victimIsParty = IsPartyMember(bot, c->GetVictim());
            f.unitDamaged = c->GetHealth() < e.lastHealth;
            e.lastHealth = std::min<uint64_t>(e.lastHealth, c->GetHealth());
            if (e.victimId)
            {
                Unit* v = ObjectAccessor::GetUnit(*bot, ObjectGuid(e.victimId));
                f.victimHarmed = !v || !v->IsAlive() || v->GetHealth() < e.victimHealth;
                if (v && v->IsAlive())
                    e.victimHealth = std::min<uint64_t>(e.victimHealth, v->GetHealth());
            }
            StuckRestore const why = DecideStuckRestore(f);
            if (why == StuckRestore::None)
                continue;
            e.active = false;
            ++e.restores;
            Unit* victim = c->GetVictim();
            Report(botAI, c, "restored", std::string("why=") + ToString(why),
                   JsonLine()
                       .Str("phase", "restored")
                       .Raw("unit", UnitJson(c))
                       .Str("why", ToString(why))
                       .Num("ms_ignored", f.msIgnored)
                       .Num("moved_yd", f.movedYd)
                       .Num("restores", uint32_t(e.restores))
                       .Str("victim", victim ? victim->GetName() : "")
                       .Bool("victim_in_party", f.victimIsParty)
                       .Num("health_pct", uint32_t(c->GetHealthPct()))
                       .Done());
        }
        st.stuckIgnored.erase(std::remove_if(st.stuckIgnored.begin(), st.stuckIgnored.end(),
                                             [](StuckIgnoreEntry const& e) { return !e.id; }),
                              st.stuckIgnored.end());
    }
}

bool DungeonStuckEnemy::Update(PlayerbotAI* botAI, DungeonLeadState& st, std::vector<Unit*> const& enemies,
                               bool fightWatched, uint32_t msSinceKill)
{
    Player* bot = botAI->GetBot();
    uint32 const now = getMSTime();
    RestoreIgnored(botAI, st, now);
    WatchWalkOn(botAI, st, now);
    Group* group = bot->GetGroup();

    StuckPassInput in;
    in.now = now;
    in.fightWatched = fightWatched && group;
    in.msSinceKill = msSinceKill;
    in.stepIndex = st.stepIndex;
    std::vector<Creature*> units;
    std::vector<Requirement> requirements;
    if (in.fightWatched)
        for (Unit* u : enemies)
            if (Creature* c = u ? u->ToCreature() : nullptr)
                if (c->IsAlive() && c->IsInWorld())
                {
                    Requirement const req = RequirementOf(st, c);
                    StuckUnitInput unit;
                    unit.id = c->GetGUID().GetRawValue();
                    unit.sample = SampleOf(bot, group, c);
                    unit.required = req.required();
                    unit.belongsToStep = req.belongsToStep;
                    Player* victimPlayer = c->GetVictim() ? c->GetVictim()->ToPlayer() : nullptr;
                    unit.victimIsRealPlayer = victimPlayer && !DungeonLead::IsBotActor(victimPlayer);
                    // the path is asked for only when the unit is cut off from the bot it fights
                    unit.victimCanStep = unit.sample.unreachable && victimPlayer && IsPartyMember(bot, victimPlayer) &&
                                         !unit.victimIsRealPlayer && CanStepTo(victimPlayer, c);
                    StuckIgnoreEntry* e = FindStuckIgnore(st.stuckIgnored, unit.id);
                    unit.restores = e ? e->restores : 0;
                    in.units.push_back(unit);
                    units.push_back(c);
                    requirements.push_back(req);
                }
    std::vector<StuckDecision> const decisions = StuckPass(st.stuckTrackers, in);

    for (StuckDecision const& d : decisions)
    {
        size_t index = 0;
        while (index < units.size() && units[index]->GetGUID().GetRawValue() != d.id)
            ++index;
        if (index == units.size())
            continue;
        Creature* c = units[index];
        StuckEnemySample const& s = in.units[index].sample;
        Requirement const& req = requirements[index];
        StuckEnemyTracker const* t = nullptr;
        for (StuckEnemyTracker const& x : st.stuckTrackers)
            if (x.id == d.id)
                t = &x;

        switch (d.action)
        {
            case StuckAction::None:
                break;
            case StuckAction::Detect:
                if (d.snapshot && t)
                    Report(botAI, c, "detected",
                           "no_damage_ms=" + std::to_string(d.msNoDamage) + " unreachable=" + std::to_string(s.unreachable) +
                               " required=" + std::to_string(req.required()),
                           DetectedJson(st, bot, group, c, *t, d, s, now, msSinceKill, req));
                break;
            case StuckAction::Retarget:
                Retarget(botAI, st, group, c);
                Report(botAI, c, "retarget", "attempt=" + std::to_string(d.attempt),
                       JsonLine()
                           .Str("phase", "retarget")
                           .Raw("unit", UnitJson(c))
                           .Num("health_pct", uint32_t(c->GetHealthPct()))
                           .Num("attempt", uint32_t(d.attempt))
                           .Num("ms_no_damage", d.msNoDamage)
                           .Done());
                break;
            case StuckAction::StepTo:
            {
                Player* victim = c->GetVictim() ? c->GetVictim()->ToPlayer() : nullptr;
                if (!victim)
                    break;
                Report(botAI, c, "step_to", "attempt=" + std::to_string(d.attempt) + " victim=" + victim->GetName(),
                       JsonLine()
                           .Str("phase", "step_to")
                           .Raw("unit", UnitJson(c))
                           .Raw("from", UnitJson(victim))
                           .Num("attempt", uint32_t(d.attempt))
                           .Num("ms_no_damage", d.msNoDamage)
                           .Num("ms_unreachable", d.msUnreachable)
                           .Done());
                victim->GetMotionMaster()->MovePoint(0, c->GetPositionX(), c->GetPositionY(), c->GetPositionZ(),
                                                     FORCED_MOVEMENT_NONE, 0.0f, 0.0f, true, false);
                break;
            }
            case StuckAction::Quarantine:
            {
                std::string const released = Quarantine(botAI, st, group, c, now);
                Report(botAI, c, "ignored", "no_damage_ms=" + std::to_string(d.msNoDamage) + " released=" + released,
                       JsonLine()
                           .Str("phase", "ignored")
                           .Raw("unit", UnitJson(c))
                           .Num("health_pct", uint32_t(c->GetHealthPct()))
                           .Num("ms_no_damage", d.msNoDamage)
                           .Num("ms_unreachable", d.msUnreachable)
                           .Raw("released", released)
                           .Done());
                break;
            }
            case StuckAction::FailObjective:
            {
                DungeonRouteStep const* step = CurrentStep(st);
                if (!step)
                    break;
                Report(botAI, c, "objective_failed", std::string("required=") + req.why,
                       JsonLine()
                           .Str("phase", "objective_failed")
                           .Raw("unit", UnitJson(c))
                           .Str("required_why", req.why)
                           .Num("ms_no_damage", d.msNoDamage)
                           .Num("ms_unreachable", d.msUnreachable)
                           .Done());
                if (DungeonLead::FailObjective(botAI, st, *step, DungeonFailureDomain::Encounter,
                                               st.bossPackCurrent ? DungeonFailureReason::BossEvade
                                                                  : DungeonFailureReason::ObjectiveTimeout,
                                               "stuck_enemy"))
                    return false;  // the session stopped
                break;
            }
            case StuckAction::Clear:
                Report(botAI, c, "cleared", std::string("why=") + d.why,
                       JsonLine().Str("phase", "cleared").Raw("unit", UnitJson(c)).Str("why", d.why).Done());
                break;
        }
    }
    return true;
}

std::string DungeonStuckEnemy::LadderJson(DungeonLeadState const& st)
{
    uint32 const now = getMSTime();
    std::string units = "[";
    for (StuckEnemyTracker const& t : st.stuckTrackers)
    {
        if (units.size() > 1)
            units += ",";
        units += JsonLine()
                     .Str("guid", std::to_string(ObjectGuid(t.id).GetCounter()))
                     .Str("rung", ToString(t.rung))
                     .Str("excused", ToString(t.excuse))
                     .Bool("required", t.required)
                     .Num("attempts", uint32_t(t.attempts))
                     .Num("ms_no_damage", StuckNoDamageMs(t, now))
                     .Num("ms_unreachable", StuckUnreachableFor(t, now))
                     .Done();
    }
    std::string ignored = "[";
    for (StuckIgnoreEntry const& e : st.stuckIgnored)
        if (e.active)
            ignored += (ignored.size() > 1 ? "," : "") + std::string("\"") + std::to_string(ObjectGuid(e.id).GetCounter()) + "\"";
    return JsonLine().Raw("tracked", units + "]").Raw("ignored", ignored + "]").Done();
}
