/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// Runs on the AI ticks of the party's bots (map threads) and reads the leader's state, as the other combat strategies do. The
// cast throttle is data under a lock.

#include "DungeonFleeGuard.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellHistory.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace DungeonLeadKernel;

namespace
{
    // Spells of the classes that stop or slow a unit from range (or at once): the class AI's own names. Each is checked against
    // the core's data before it is used - its effects must be a root or a snare - and against the unit's immunities. The
    // roots come first: a rooted unit stands where the ranged attacks reach it.
    // Frost Nova and Piercing Howl are cast around the caster (kFleeAreaSpells): the unit must be inside the radius and, for a
    // spell that deals damage, no held unit may be (FleeAreaHoldOk).
    char const* const kFleeHoldSpells[] = {"entangling roots", "frost nova", "concussive shot", "frost shock", "chains of ice",
                                           "curse of exhaustion", "hamstring", "wing clip", "piercing howl"};

    constexpr uint64 kStopMechanics = (1ULL << MECHANIC_ROOT) | (1ULL << MECHANIC_SNARE);

    std::mutex g_mtx;
    std::unordered_map<uint64, uint32> g_castMs;  // by unit: the last cast at it

    // A cast whose result is not written yet: the stop aura of the caster on the unit, or nothing a moment after the cast. Only
    // a hold that was recorded has one (a result without its hold line is no use), and it belongs to the party of that leader.
    struct PendingHold
    {
        uint64 caster = 0;
        uint64 leader = 0;
        ObjectGuid unitGuid;
        uint32 castMs = 0;
        uint32 spellId = 0;
        bool area = false;
        std::string spell;
        std::string member;
        std::string unit;
        uint32 entry = 0;
        float healthPct = 0.f;
    };
    std::unordered_map<uint64, PendingHold> g_pending;  // by unit
    std::atomic<uint32> g_pendingCount{0};

    // What the guard did, as counts since the last heartbeat (TakeStatsJson): where the holds stop, and for the area spells which
    // rule held them back.
    enum Stat : uint32
    {
        StepCalls,
        Cast,
        CastFailed,
        HoldUnrecorded,
        AreaSeen,          // an area spell that is ready, with mana, castable by the AI's checks, and no root was chosen before it
        AreaNoSight,
        AreaOutOfRadius,
        AreaHeld,
        AreaIdle,
        AreaCannotCast,    // the AI's own check refused the area spell (the cast order or the reach to the unit it was asked for)
        AreaChosen,
        AreaCastFailed,
        ResultsWritten,
        ResultsUnitDied,
        ResultsDropped,
        StatCount
    };
    constexpr char const* kStatNames[StatCount] = {"step_calls", "cast", "cast_failed", "hold_unrecorded", "area_seen", "area_no_sight",
                                                   "area_out_of_radius", "area_held", "area_idle", "area_cannot_cast", "area_chosen",
                                                   "area_cast_failed", "results", "results_unit_died", "results_dropped"};
    constexpr uint32 kVerdictCount = 11;  // FleeHoldVerdict
    std::atomic<uint32> g_stat[StatCount];
    std::atomic<uint32> g_verdict[2][kVerdictCount];  // all members, mages (the class with an area spell of its own)

    void Count(Stat s)
    {
        g_stat[s].fetch_add(1, std::memory_order_relaxed);
    }

    void CountVerdict(Player* bot, FleeHoldVerdict v)
    {
        uint32 const i = std::min<uint32>(uint32(v), kVerdictCount - 1);
        g_verdict[0][i].fetch_add(1, std::memory_order_relaxed);
        if (bot->getClass() == CLASS_MAGE)
            g_verdict[1][i].fetch_add(1, std::memory_order_relaxed);
    }

    bool IsStopSpell(SpellInfo const* info)
    {
        return info && ((info->GetAllEffectsMechanicMask() & kStopMechanics) || info->HasAura(SPELL_AURA_MOD_ROOT) ||
                        info->HasAura(SPELL_AURA_MOD_DECREASE_SPEED));
    }

    // A root or a snare of this caster is on the unit.
    bool StopAuraFrom(Unit const* unit, ObjectGuid caster)
    {
        for (AuraType type : {SPELL_AURA_MOD_ROOT, SPELL_AURA_MOD_DECREASE_SPEED})
            for (AuraEffect const* eff : unit->GetAuraEffectsByType(type))
                if (eff->GetCasterGUID() == caster)
                    return true;
        return false;
    }

    // The leader's AI: the telemetry of a session is the leader's (a member has no session state of its own, so an event
    // recorded through a member's AI is dropped).
    PlayerbotAI* LeaderAI(Player* bot)
    {
        Group* group = bot->GetGroup();
        if (!group)
            return nullptr;
        Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
        return leader ? GET_PLAYERBOT_AI(leader) : nullptr;
    }

    // The leader's AI when its session records events (the lines of a hold go through it, and only then is a result written).
    PlayerbotAI* RecordingLeaderAI(Player* bot)
    {
        PlayerbotAI* leaderAI = LeaderAI(bot);
        return leaderAI && sDungeonRouteMgr.HasState(leaderAI->GetBot()->GetGUID()) ? leaderAI : nullptr;
    }

    // The results of the recorded holds of this party that are due: landed, the unit died, or the window passed. An entry whose unit
    // is gone, or that is too old to be this fight's, is dropped without a result.
    void ResolvePending(PlayerbotAI* botAI, Player* bot, uint32 now)
    {
        Group* group = bot->GetGroup();
        if (!group)
            return;
        uint64 const leader = group->GetLeaderGUID().GetRawValue();
        struct Due
        {
            PendingHold hold;
            FleeResultVerdict verdict;
            uint32 healthPct;
        };
        std::vector<Due> due;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (auto it = g_pending.begin(); it != g_pending.end();)
            {
                PendingHold const& p = it->second;
                if (p.leader != leader)
                {
                    ++it;
                    continue;
                }
                Unit* u = botAI->GetUnit(p.unitGuid);
                bool const found = u && u->IsInWorld() && u->GetMap() == bot->GetMap();
                SpellInfo const* info = found ? sSpellMgr->GetSpellInfo(p.spellId) : nullptr;
                FleeResultVerdict const verdict =
                    JudgeFleeResult(found, found && u->IsAlive(), found && StopAuraFrom(u, ObjectGuid(p.caster)),
                                    found && info && u->IsImmunedToSpell(info), getMSTimeDiff(p.castMs, now));
                if (verdict == FleeResultVerdict::Wait)
                {
                    ++it;
                    continue;
                }
                if (verdict != FleeResultVerdict::Drop)
                    due.push_back({p, verdict, uint32(u->GetHealthPct())});
                else
                    Count(ResultsDropped);
                it = g_pending.erase(it);
            }
            g_pendingCount.store(uint32(g_pending.size()), std::memory_order_relaxed);
        }
        if (due.empty())
            return;
        PlayerbotAI* leaderAI = RecordingLeaderAI(bot);
        for (Due const& d : due)
        {
            if (!leaderAI)
            {
                Count(ResultsDropped);
                continue;
            }
            Count(ResultsWritten);
            if (d.verdict == FleeResultVerdict::UnitDied)
                Count(ResultsUnitDied);
            DungeonLead::RecordEventV2(leaderAI, "flee_guard",
                                       DungeonLeadKernel::JsonLine()
                                           .Str("what", "hold_result")
                                           .Str("spell", d.hold.spell)
                                           .Str("member", d.hold.member)
                                           .Str("unit", d.hold.unit)
                                           .Num("entry", uint32_t(d.hold.entry))
                                           .Bool("landed", d.verdict == FleeResultVerdict::Landed)
                                           .Str("result", DungeonLeadKernel::ToString(d.verdict))
                                           .Num("ms", uint32_t(getMSTimeDiff(d.hold.castMs, now)))
                                           .Num("health_pct", d.healthPct)
                                           .Done());
        }
    }

    // The radius of the area a spell is cast around the caster, 0 for a spell that hits a target.
    float AreaRadiusOf(SpellInfo const* info, Player* bot)
    {
        if (!info->IsAffectingArea())
            return 0.f;
        float radius = 0.f;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (info->Effects[i].IsEffect() && info->Effects[i].IsTargetingArea())
                radius = std::max(radius, info->Effects[i].CalcRadius(bot));
        return radius;
    }

    // The enemies around the bot: the ones within `radius` that crowd control holds (a Polymorph breaks by damage), and the ones within
    // `radius` and the idle margin that have not noticed the party (alive, not in combat, not the guarded unit): an area spell wakes them.
    void AreaCensus(PlayerbotAI* botAI, Player* bot, Unit const* except, float radius, uint32& held, uint32& idle)
    {
        held = idle = 0;
        for (ObjectGuid const& guid : botAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets no los")->Get())
        {
            Unit* u = botAI->GetUnit(guid);
            if (!u || u == except || !u->IsAlive() || u->IsPlayer())
                continue;
            float const d = bot->GetExactDist(u);
            if (d <= radius && u->HasBreakableByDamageCrowdControlAura())
                ++held;
            if (d <= radius + DungeonLeadKernel::kFleeHoldAreaIdleYd && !u->IsInCombat())
                ++idle;
        }
    }

    // The unit of the leader's plan that is guarded: the skull, then the cross.
    Creature* GuardedUnitOf(PlayerbotAI* botAI, Player* bot)
    {
        Group* group = bot->GetGroup();
        if (!group)
            return nullptr;
        ObjectGuid const leader = group->GetLeaderGUID();
        if (!sDungeonRouteMgr.HasState(leader))
            return nullptr;
        DungeonLeadState const& st = sDungeonRouteMgr.State(leader);
        for (ObjectGuid const& guid : {st.targetPrimary, st.targetSecondary})
        {
            Unit* u = guid.IsEmpty() ? nullptr : botAI->GetUnit(guid);
            Creature* c = u ? u->ToCreature() : nullptr;
            if (c && DungeonLead::FleeGuard::Guarded(c, bot))
                return c;
        }
        return nullptr;
    }
}

bool DungeonLead::FleeGuard::RunningForHelp(Creature* unit)
{
    return unit->HasUnitState(UNIT_STATE_FLEEING) ||
           unit->GetMotionMaster()->GetCurrentMovementGeneratorType() == ASSISTANCE_MOTION_TYPE;
}

bool DungeonLead::FleeGuard::Guarded(Creature* unit, Player* member)
{
    if (!sDungeonLeadConfig.dungeonLeadFleeGuard || !unit || !member)
        return false;
    FleeGuardFacts f;
    f.enabled = true;
    f.alive = unit->IsAlive();
    f.unitInCombat = unit->IsInCombat();
    f.partyInCombat = member->IsInCombat();
    f.runningForHelp = f.alive && RunningForHelp(unit);
    f.healthPct = uint32(unit->GetHealthPct());
    return FleeGuardActive(f);
}

bool DungeonLead::FleeGuard::TankHolds(Player* tank, Unit* target)
{
    Creature* unit = target ? target->ToCreature() : nullptr;
    if (!unit || !Guarded(unit, tank))
        return false;
    Group* group = tank->GetGroup();
    bool others = false;
    auto const scan = [&](Player* m)
    {
        for (Unit* a : m->getAttackers())
        {
            Creature* c = a ? a->ToCreature() : nullptr;
            if (c && c != unit && c->IsAlive() && !c->IsPet() && !c->IsTotem() && !c->IsTrigger())
                others = true;
        }
    };
    if (group)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref && !others; ref = ref->next())
            if (Player* m = ref->GetSource(); m && m->IsAlive() && m->GetMap() == tank->GetMap())
                scan(m);
    }
    else
        scan(tank);
    return FleeGuardHoldsTank(true, others);
}

bool DungeonLead::FleeGuard::Useful(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    if (!sDungeonLeadConfig.dungeonLeadFleeGuard || !bot->GetGroup())
        return false;
    // the results of the casts made (the unit may be dead by now, with nothing guarded left)
    if (g_pendingCount.load(std::memory_order_relaxed))
        ResolvePending(botAI, bot, getMSTime());
    if (!bot->IsAlive() || !bot->IsInCombat())
        return false;
    // (the guarded unit first: it is the rare case, the role look-ups only follow it)
    if (!GuardedUnitOf(botAI, bot))
        return false;
    return !(PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot));
}

bool DungeonLead::FleeGuard::Step(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    Creature* unit = GuardedUnitOf(botAI, bot);
    if (!unit)
        return false;
    uint32 const now = getMSTime();
    uint64 const unitKey = unit->GetGUID().GetRawValue();

    Count(StepCalls);

    FleeHoldFacts f;
    f.guarded = true;
    f.tankOrHealer = PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot);
    f.busy = bot->IsNonMeleeSpellCast(false) || bot->HasUnitState(UNIT_STATE_CASTING);
    f.slowed = unit->HasAuraWithMechanic(kStopMechanics);
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_castMs.find(unitKey);
        f.throttled = it != g_castMs.end() && getMSTimeDiff(it->second, now) < kFleeHoldGapMs;
    }
    // the cheap reasons first: the spell look-ups below are for a member that could cast
    if (f.tankOrHealer || f.slowed || f.throttled || f.busy)
    {
        CountVerdict(bot, JudgeFleeHold(f));
        return false;
    }
    // the spells the member has, the first that works now
    bool const areaOn = sDungeonLeadConfig.dungeonLeadFleeGuardArea;
    char const* chosen = nullptr;
    uint32 chosenId = 0;
    bool chosenArea = false;
    bool anyNotImmune = false, anyReady = false, anyMana = false;
    bool const los = bot->IsWithinLOSInMap(unit);
    float const dist = bot->GetExactDist(unit);
    for (char const* name : kFleeHoldSpells)
    {
        uint32 const id = botAI->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        SpellInfo const* info = id && bot->HasSpell(id) ? sSpellMgr->GetSpellInfo(id) : nullptr;
        if (!IsStopSpell(info))
            continue;
        float const radius = AreaRadiusOf(info, bot);
        if (radius > 0.f && !areaOn)
            continue;  // the area spells are the setting's
        f.spellKnown = true;
        if (unit->IsImmunedToSpell(info))
            continue;
        anyNotImmune = true;
        if (bot->GetSpellHistory()->HasCooldown(id))
            continue;
        anyReady = true;
        if (info->PowerType == POWER_MANA && int32(bot->GetPower(POWER_MANA)) < info->CalcPowerCost(bot, info->GetSchoolMask()))
            continue;
        anyMana = true;
        if (chosen)
            continue;
        if (!botAI->CanCastSpell(name, unit))
        {
            if (radius > 0.f)
                Count(AreaCannotCast);
            continue;
        }
        // "can cast" says yes to a unit out of range: the reach is judged here, so that only a cast that can land is made
        if (radius > 0.f)
        {
            // around the caster: the unit inside the radius, nothing a damage would break inside it, and no creature that has not noticed
            // the party near it (the nova would wake it)
            Count(AreaSeen);
            if (!los)
            {
                Count(AreaNoSight);
                continue;
            }
            uint32 held = 0, idle = 0;
            AreaCensus(botAI, bot, unit, radius, held, idle);
            FleeAreaVerdict const area = JudgeFleeArea(info->HasEffect(SPELL_EFFECT_SCHOOL_DAMAGE), dist, radius, held, idle);
            if (area != FleeAreaVerdict::Ok)
            {
                Count(area == FleeAreaVerdict::OutOfRadius ? AreaOutOfRadius : area == FleeAreaVerdict::Held ? AreaHeld : AreaIdle);
                continue;
            }
        }
        else if (!los || dist > info->GetMaxRange(false, bot) + bot->GetCombatReach() + unit->GetCombatReach())
            continue;
        chosen = name;
        chosenId = id;
        chosenArea = radius > 0.f;
    }
    f.immune = f.spellKnown && !anyNotImmune;
    f.onCooldown = anyNotImmune && !anyReady;
    f.manaEnough = !anyReady || anyMana;
    f.inReach = chosen != nullptr;
    FleeHoldVerdict const verdict = JudgeFleeHold(f);
    CountVerdict(bot, verdict);
    if (verdict != FleeHoldVerdict::Cast)
        return false;
    // the unit is still the guarded one that runs for help (the checks above took time and the plan's skull may have moved)
    if (!Guarded(unit, bot) || !RunningForHelp(unit))
        return false;
    if (chosenArea)
        Count(AreaChosen);
    if (!botAI->CastSpell(chosen, unit))
    {
        Count(chosenArea ? AreaCastFailed : CastFailed);
        return false;
    }
    Count(Cast);
    // the hold line and its result are the leader's session's: a cast of a party that records nothing has neither
    PlayerbotAI* leaderAI = RecordingLeaderAI(bot);
    if (leaderAI)
        DungeonLead::RecordEventV2(leaderAI, "flee_guard",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("what", "hold")
                                       .Str("spell", chosen)
                                       .Bool("area", chosenArea)
                                       .Str("member", bot->GetName())
                                       .Str("unit", unit->GetName())
                                       .Num("entry", uint32_t(unit->GetEntry()))
                                       .Num("health_pct", uint32_t(unit->GetHealthPct()))
                                       .Num("dist", dist)
                                       .Done());
    else
        Count(HoldUnrecorded);
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        g_castMs[unitKey] = now;
        if (leaderAI)
        {
            PendingHold p;
            p.caster = bot->GetGUID().GetRawValue();
            p.leader = leaderAI->GetBot()->GetGUID().GetRawValue();
            p.unitGuid = unit->GetGUID();
            p.castMs = now;
            p.spellId = chosenId;
            p.area = chosenArea;
            p.spell = chosen;
            p.member = bot->GetName();
            p.unit = unit->GetName();
            p.entry = unit->GetEntry();
            p.healthPct = unit->GetHealthPct();
            g_pending[unitKey] = p;
        }
        if (g_castMs.size() > 64)
            for (auto it = g_castMs.begin(); it != g_castMs.end();)
                it = getMSTimeDiff(it->second, now) > 60000 ? g_castMs.erase(it) : std::next(it);
        // (an entry nobody resolved - its party left the fight - goes with the window)
        for (auto it = g_pending.begin(); it != g_pending.end();)
            it = getMSTimeDiff(it->second.castMs, now) > kFleeResultStaleMs ? g_pending.erase(it) : std::next(it);
        g_pendingCount.store(uint32(g_pending.size()), std::memory_order_relaxed);
    }
    return true;
}

std::string DungeonLead::FleeGuard::TakeStatsJson()
{
    DungeonLeadKernel::JsonLine line;
    for (uint32 i = 0; i < StatCount; ++i)
        line.Num(kStatNames[i], g_stat[i].exchange(0));
    for (uint32 set = 0; set < 2; ++set)
    {
        DungeonLeadKernel::JsonLine by;
        for (uint32 i = 0; i < kVerdictCount; ++i)
            if (uint32 const n = g_verdict[set][i].exchange(0))
                by.Num(DungeonLeadKernel::ToString(FleeHoldVerdict(i)), n);
        line.Raw(set ? "mage_verdicts" : "verdicts", by.Done());
    }
    return line.Done();
}
