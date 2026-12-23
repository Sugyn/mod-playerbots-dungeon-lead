/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// A cast is judged by whichever member's tick (a map thread; the members of a party share their map's thread) sees it
// first: the members' spell checks are read-only, the record is data under a lock, each member casts its own
// interrupt from its own tick. The records are written by the world thread's pass.

#include "DungeonInterrupts.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "DungeonThreatMgr.h"
#include "CellImpl.h"
#include "Group.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "Player.h"
#include "Playerbots.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellHistory.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

using namespace DungeonLeadKernel;


namespace
{
    // What a class stops a cast with, as mod-playerbots names the spells. `pet`: the spell is the warlock pet's.
    struct Option
    {
        char const* spell = "";
        IntMethod method = IntMethod::None;
        bool pet = false;
        uint32 form = 0;           // the shapeshift form the spell needs (0 = none): the stance a warrior's Pummel is cast in
        char const* stance = "";   // the spell that puts the member in it
        bool moves = false;        // the spell takes the member to the unit (a charge): only for a cast that must be stopped
    };

    // Every interrupt and stun of the 3.3.5 classes that stops a cast (the spell data was checked spell by spell; see
    // docs/architecture.md). Earth Shock stops nothing in 3.3.5, a charge, a daze and an incapacitate are no interrupts.
    std::vector<Option> const& OptionsOf(uint8 classId)
    {
        static std::vector<Option> const none;
        static std::vector<Option> const warrior{{"pummel", IntMethod::Effect, false, FORM_BERSERKERSTANCE, "berserker stance"}, {"shield bash", IntMethod::Effect, false},
                                                 {"concussion blow", IntMethod::Stun, false}};
        static std::vector<Option> const paladin{{"hammer of justice", IntMethod::Stun, false}};
        static std::vector<Option> const hunter{{"silencing shot", IntMethod::Silence, false}};
        static std::vector<Option> const rogue{{"kick", IntMethod::Effect, false}, {"kidney shot", IntMethod::Stun, false}};
        static std::vector<Option> const priest{{"silence", IntMethod::Silence, false}};
        static std::vector<Option> const dk{{"mind freeze", IntMethod::Effect, false}, {"strangulate", IntMethod::Silence, false}};
        static std::vector<Option> const shaman{{"wind shear", IntMethod::Effect, false}};
        static std::vector<Option> const mage{{"counterspell", IntMethod::Effect, false}};
        static std::vector<Option> const druid{{"bash", IntMethod::Stun, false}, {"feral charge - bear", IntMethod::Effect, false, 0, "", true}};
        static std::vector<Option> const warlock{{"spell lock", IntMethod::Effect, true}};
        switch (classId)
        {
            case CLASS_WARRIOR:      return warrior;
            case CLASS_PALADIN:      return paladin;
            case CLASS_HUNTER:       return hunter;
            case CLASS_ROGUE:        return rogue;
            case CLASS_PRIEST:       return priest;
            case CLASS_DEATH_KNIGHT: return dk;
            case CLASS_SHAMAN:       return shaman;
            case CLASS_MAGE:         return mage;
            case CLASS_DRUID:        return druid;
            case CLASS_WARLOCK:      return warlock;
            default:                 return none;
        }
    }

    // The felhunter's Spell Lock, best rank first.
    constexpr uint32 kSpellLockRanks[] = {19647, 19244};

    struct Rec
    {
        uint64 leader = 0;
        uint64 group = 0;
        uint64 unit = 0;
        uint32 spellId = 0;
        uint32 entry = 0;
        std::string unitName;
        std::string spellName;
        uint32 firstMs = 0;
        uint32 endMs = 0;           // when the cast is due to end (CastEndMs of the first look): the cast's identity with its spell
        uint32 lastSeenMs = 0;
        uint32 lastRemainingMs = 0;
        uint32 endSeenMs = 0;       // the first look at which the unit no longer cast it (0 = not seen yet)
        uint32 judgedMs = 0;
        uint32 judged = 0;
        uint32 danger = 1;
        bool worthless = false;     // no interrupt, silence or (for a cast that is not dangerous) stun can stop it: not judged
        bool kickable = false;      // an interrupt or a silence can stop it (false: only a stun can)
        bool away = false;
        bool table = false;         // the danger is the threat table's verdict (src=table), else the runtime judgement
        uint8 prio = 0;             // the table's priority class of the casting unit
        bool keepSpare = false;     // an enemy healer fights and the cast is minor: the second interrupt stays ready
        uint8 kick = 0;             // KickVerdict: off, listed (a must-stop) or fallback for a cast that is judged
        uint32 candidates = 0;
        std::vector<std::pair<std::string, IntRefusal>> refused;  // the bots that cannot answer it, and why (the last judgement)
        uint64 primary = 0, backup = 0;
        Option primaryOpt, backupOpt;
        std::string primaryName, backupName, primarySpell, backupSpell;
        uint32 primaryCastMs = 0, backupCastMs = 0;
        uint32 primaryNamedMs = 0, backupNamedMs = 0;
        std::vector<uint64> late;   // named for this cast and passed over (IntMemberLate)
        uint64 cancelBy = 0;        // the member that was asked to cancel its own cast for this one (once per cast)
        bool primarySwap = false;   // the first member has to change its stance before it can cast
        bool swapped = false;       // a member changed its stance for this cast
    };

    std::mutex g_mtx;
    std::atomic<uint32> g_count{0};
    std::unordered_map<uint64, Rec> g_recs;      // by the casting unit
    std::unordered_map<uint64, uint32> g_used;   // by member: when it last used an interrupt of the module's
    std::unordered_map<uint64, uint32> g_tick;   // by member: when its last tick reached the interrupt step
    std::vector<Rec> g_done;                     // judged casts that are over, not written yet

    // A lock-free hint of which units may have a record: one bit per unit (by its guid), set when a record is made and
    // cleared as a whole when none is left. A look at a unit whose bit is not set takes no lock.
    std::atomic<uint64> g_unitBits{0};
    uint64 UnitBit(uint64 guid) { return 1ULL << ((guid * 0x9E3779B97F4A7C15ULL) >> 58); }

    void Sync()
    {
        g_count = uint32(g_recs.size() + g_done.size());
        if (g_recs.empty())
            g_unitBits = 0;
    }

    // The cast a unit is making, as the module reads it.
    struct CastRead
    {
        uint32 spellId = 0;
        uint32 remainingMs = 0;
        uint32 endMs = 0;          // CastEndMs of this look
        uint32 totalMs = 0;        // the cast time (a channel: what is left at the look)
        SpellInfo const* info = nullptr;
        IntCastFacts facts;
    };

    // The spell the unit is casting that has time to be stopped (a cast with its cast bar running, or a channel).
    bool ReadCast(Unit* unit, CastRead& out)
    {
        if (!unit->IsNonMeleeSpellCast(false))
            return false;
        Spell* spell = unit->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        bool channel = false;
        if (!spell || spell->getState() != SPELL_STATE_PREPARING || spell->GetCastTime() <= 0)
        {
            spell = unit->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            channel = true;
            if (!spell || spell->getState() != SPELL_STATE_CASTING)
                return false;
        }
        SpellInfo const* info = spell->GetSpellInfo();
        if (!info)
            return false;
        out.info = info;
        out.spellId = info->Id;
        out.remainingMs = uint32(std::max(0, spell->GetCastTimeRemaining()));
        out.endMs = CastEndMs(getMSTime(), out.remainingMs);
        out.totalMs = channel ? out.remainingMs : uint32(std::max(0, spell->GetCastTime()));
        out.facts.silenceType = info->PreventionType == SPELL_PREVENTION_TYPE_SILENCE;
        out.facts.interruptFlag = channel ? (info->ChannelInterruptFlags & CHANNEL_INTERRUPT_FLAG_INTERRUPT) != 0
                                          : (info->InterruptFlags & SPELL_INTERRUPT_FLAG_INTERRUPT) != 0;
        return true;
    }

    // The interrupts apply in a session of the module, in a dungeon the setting covers (the same rule as the hold of
    // crowd controlled units). A follower has no session of its own: the session is its group leader's. A bot that kept
    // the strategy after its session ended, or is in a dungeon the setting does not cover, does nothing.
    bool Covered(Player* bot, Group* group)
    {
        Map* map = bot->FindMap();
        if (!map || !CcOpenCovers(sDungeonLeadConfig.dungeonLeadInterrupts, map->IsHeroic()))
            return false;
        ObjectGuid const leader = group->GetLeaderGUID();
        return sDungeonRouteMgr.HasState(leader) && IsActive(sDungeonRouteMgr.State(leader).state);
    }

    // An enemy that fights the party and may be interrupted: not held (a held unit cannot cast).
    bool Eligible(Unit* unit)
    {
        return unit->IsAlive() && unit->IsInCombat() && !unit->HasBreakableByDamageCrowdControlAura() &&
               !unit->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING);
    }

    // A hit (all ticks of a periodic one) as % of the party's median health; unknown when the value cannot be told.
    uint32 HitPct(SpellInfo const* info, SpellEffectInfo const& e, Unit* caster, uint32 median)
    {
        int32 const value = e.CalcValue(caster);
        if (value <= 0)
            return kIntPctUnknown;
        uint32 ticks = 1;
        if (e.Effect != SPELL_EFFECT_SCHOOL_DAMAGE)
        {
            int32 const duration = info->GetDuration();
            ticks = e.Amplitude > 0 && duration > 0 ? std::max<uint32>(1, uint32(duration) / e.Amplitude) : 1;
        }
        if (e.Effect == SPELL_EFFECT_APPLY_AURA && e.ApplyAuraName == SPELL_AURA_PERIODIC_DAMAGE_PERCENT)
            return uint32(std::min<uint64>(uint64(value) * ticks, 1000));
        return uint32(std::min<uint64>(uint64(value) * ticks * 100 / median, 100000));
    }

    IntSpellFacts FactsOf(SpellInfo const* info, Unit* caster, Group* group)
    {
        IntSpellFacts f;
        f.area = info->IsTargetingArea();
        bool const positive = info->IsPositive();
        std::vector<uint32> health;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* m = ref->GetSource())
                health.push_back(m->GetMaxHealth());
        std::sort(health.begin(), health.end());
        uint32 const median = health.empty() ? 1 : std::max<uint32>(1, health[health.size() / 2]);
        constexpr uint64 holds = (1ULL << MECHANIC_STUN) | (1ULL << MECHANIC_FEAR) | (1ULL << MECHANIC_SLEEP) |
                                 (1ULL << MECHANIC_POLYMORPH) | (1ULL << MECHANIC_CHARM) | (1ULL << MECHANIC_HORROR) |
                                 (1ULL << MECHANIC_DISORIENTED) | (1ULL << MECHANIC_FREEZE) | (1ULL << MECHANIC_KNOCKOUT) |
                                 (1ULL << MECHANIC_BANISH) | (1ULL << MECHANIC_SHACKLE) | (1ULL << MECHANIC_SILENCE) |
                                 (1ULL << MECHANIC_ROOT);
        if (!positive && (info->GetAllEffectsMechanicMask() & holds))
            f.holdsParty = true;
        // every effect goes through the kernel's one judgement; what it does not know counts as damage
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            SpellEffectInfo const& e = info->Effects[i];
            AddIntEffect(f, e.Effect, e.ApplyAuraName, positive, HitPct(info, e, caster, median));
        }
        return f;
    }

    // How dangerous a cast of the creature entry is, by the one judgement the interrupts and the enemy casts share: the
    // table's letters of the spell first (the row of the entry in the dungeon mode, the override facts of its boss plan),
    // then what the spell's effects say, never lower than that. `useTable` tells whether the table covers the dungeon.
    struct DangerRead
    {
        IntDanger danger = IntDanger::Minor;
        bool fromTable = false;  // the table's verdict is the one that decided
        bool useTable = false;
        uint8 prio = 0;          // the table's priority class of the entry (0 = no row)
    };

    DangerRead ReadDanger(SpellInfo const* info, Unit* caster, uint32 entry, Group* group, bool heroic)
    {
        DangerRead out;
        out.useTable = ThreatTableCovers(sDungeonLeadConfig.dungeonLeadThreatTable, heroic);
        IntDanger tableDanger = IntDanger::Minor;
        bool tableKnown = false;
        if (out.useTable)
        {
            DungeonThreatMgr& mgr = DungeonThreatMgr::instance();
            DungeonThreat::Row const* row = mgr.FindMode(entry, heroic);
            tableKnown = ThreatSpellDanger(row, mgr.Plans().FindBoss(entry), info->Id, tableDanger);
            out.prio = row ? uint8(row->prio) : 0;
        }
        // never lower than what the spell's effects say
        out.danger = CombineDanger(tableKnown, tableDanger, InterruptDanger(FactsOf(info, caster, group)), out.fromTable);
        return out;
    }

    // Whether an order is made for the cast, by the must-kick list (AiPlayerbot.DungeonLead.KickList): the cast's spell on the
    // unit's list (its row's `kick`, or its boss plan's interrupt list) is a must-stop; a unit that has a list gets no order
    // for another cast; a unit with no list falls back to the danger-3 rule (KickVerdict, JudgeKick). With the setting off,
    // or for the dungeon it does not cover, every cast is judged as before. The list is the table's: with the table off
    // (ThreatTable) no unit has one and the fallback alone decides.
    KickVerdict ReadKick(CastRead const& cast, uint32 entry, bool heroic, IntDanger danger)
    {
        KickFacts f;
        if (ThreatTableCovers(sDungeonLeadConfig.dungeonLeadThreatTable, heroic))
        {
            DungeonThreatMgr& mgr = DungeonThreatMgr::instance();
            f = KickFactsOf(mgr.FindMode(entry, heroic), mgr.Plans().FindBoss(entry), cast.spellId);
        }
        f.covered = KickListCovers(sDungeonLeadConfig.dungeonLeadKickList, heroic);
        f.danger = danger;
        f.kickable = CastKickable(cast.facts);
        f.castMs = cast.totalMs;
        return JudgeKick(f);
    }

    bool OnlyHealerNeeded(Player* bot)
    {
        if (!PlayerbotAI::IsHeal(bot))
            return false;
        Group* group = bot->GetGroup();
        if (!group)
            return false;
        uint32 healers = 0;
        bool needy = false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* m = ref->GetSource())
                if (m->IsAlive() && m->FindMap() == bot->FindMap())
                {
                    healers += PlayerbotAI::IsHeal(m);
                    needy = needy || m->GetHealthPct() < kCcHealerBusyHealthPct;
                }
        return healers == 1 && needy;
    }

    // The spell a member would use for the option: its id and who casts it (the member, or its felhunter).
    bool ResolveSpell(Player* member, PlayerbotAI* ai, Option const& o, uint32& id, Unit*& caster)
    {
        caster = member;
        id = 0;
        if (o.pet)
        {
            Pet* pet = member->GetPet();
            if (!pet || !pet->IsAlive())
                return false;
            for (uint32 rank : kSpellLockRanks)
                if (pet->HasSpell(rank))
                {
                    id = rank;
                    break;
                }
            caster = pet;
        }
        else
            id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", o.spell)->Get();
        return id != 0;
    }

    // What stops the core from letting the caster cast the spell at the unit now, as the telemetry's short reason; None
    // when it would. The core's own check, which also holds the range (a melee spell by both combat reaches), the line of
    // sight, the cooldown, the global cooldown, the aura and stance and weapon needs, the combo points, a silence or a
    // stun on the caster; the cost is checked here (read-only, no spell mod is used up). Facing is left out: the cast
    // turns the member.
    IntRefusal CoreRefusal(Unit* caster, SpellInfo const* info, Unit* unit, bool isPet)
    {
        // cheap first: the core looks at the line of sight before the range
        if (!caster->IsWithinDistInMap(unit, 50.0f))
            return IntRefusal::OutOfRange;
        if (info->PowerType < MAX_POWERS && info->PowerType != POWER_RUNE && info->PowerType != POWER_HEALTH)
        {
            int32 const cost = info->CalcPowerCost(caster, info->GetSchoolMask());
            if (cost > 0 && int32(caster->GetPower(Powers(info->PowerType))) < cost)
                return IntRefusal::NoPower;
        }
        Player* player = caster->ToPlayer();
        Unit* oldSel = player ? player->GetSelectedUnit() : nullptr;
        // (runes are the core's to check: the flag would skip them as well)
        Spell* spell = new Spell(caster, info, info->PowerType == POWER_RUNE ? TRIGGERED_NONE : TRIGGERED_IGNORE_POWER_AND_REAGENT_COST);
        spell->m_targets.SetUnitTarget(unit);
        SpellCastResult const result = isPet ? spell->CheckPetCast(unit) : spell->CheckCast(true);
        delete spell;
        if (oldSel)
            player->SetSelection(oldSel->GetGUID());
        switch (result)
        {
            case SPELL_CAST_OK:
            case SPELL_FAILED_NOT_INFRONT:
            case SPELL_FAILED_UNIT_NOT_INFRONT:
                return IntRefusal::None;
            case SPELL_FAILED_NOT_READY:
                // the core answers both with the same result: the spell's own cooldown, else the global one
                return caster->GetSpellHistory()->HasCooldown(info->Id) ? IntRefusal::Cooldown : IntRefusal::Gcd;
            case SPELL_FAILED_OUT_OF_RANGE:
            case SPELL_FAILED_TOO_CLOSE:
                return IntRefusal::OutOfRange;
            case SPELL_FAILED_LINE_OF_SIGHT:
                return IntRefusal::NoLos;
            case SPELL_FAILED_SPELL_IN_PROGRESS:
                return IntRefusal::Casting;
            case SPELL_FAILED_STUNNED:
            case SPELL_FAILED_SILENCED:
            case SPELL_FAILED_CONFUSED:
            case SPELL_FAILED_FLEEING:
            case SPELL_FAILED_PACIFIED:
                return IntRefusal::Cc;
            case SPELL_FAILED_CASTER_DEAD:
                return IntRefusal::Dead;
            case SPELL_FAILED_NOT_KNOWN:
            case SPELL_FAILED_SPELL_UNAVAILABLE:
                return IntRefusal::NoSpell;
            default:
                return IntRefusal::Other;
        }
    }

    // Whether the unit is immune to the effect that stops the cast (a spell with a second effect is not "immuned" as a
    // whole: Wind Shear, Shield Bash, Spell Lock, Silencing Shot).
    bool StopImmune(Unit* unit, SpellInfo const* info, Unit* caster, IntMethod method)
    {
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            SpellEffectInfo const& e = info->Effects[i];
            bool const stops = method == IntMethod::Effect    ? e.Effect == SPELL_EFFECT_INTERRUPT_CAST
                               : method == IntMethod::Silence ? e.ApplyAuraName == SPELL_AURA_MOD_SILENCE
                                                              : e.ApplyAuraName == SPELL_AURA_MOD_STUN;
            if (stops)
                return unit->IsImmunedToSpellEffect(info, i, caster);
        }
        // a spell that triggers the stopping spell (Feral Charge triggers its interrupt): the triggered spell's effect counts
        if (method == IntMethod::Effect)
            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                SpellEffectInfo const& e = info->Effects[i];
                SpellInfo const* trigger = e.Effect == SPELL_EFFECT_TRIGGER_SPELL ? sSpellMgr->GetSpellInfo(e.TriggerSpell) : nullptr;
                if (!trigger)
                    continue;
                for (uint8 j = 0; j < MAX_SPELL_EFFECTS; ++j)
                    if (trigger->Effects[j].Effect == SPELL_EFFECT_INTERRUPT_CAST)
                        return unit->IsImmunedToSpellEffect(trigger, j, caster);
            }
        return false;
    }

    // Nobody the charge of a member would run into: no hostile that is not fighting yet near the unit (the charge ends at
    // the unit, and the pack around it would join).
    bool ChargeIsSafe(Player* member, Unit* unit)
    {
        constexpr float kYd = 15.0f;
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(unit, member, kYd);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(unit, units, check);
        Cell::VisitObjects(unit, searcher, kYd);
        for (Unit* u : units)
            if (Creature* c = u->ToCreature();
                c && c != unit && c->IsAlive() && c->IsHostileTo(member) && !c->IsInCombat() && !c->IsPet() && !c->IsTotem() && !c->IsCritter() &&
                !c->IsTrigger() && !c->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE) && !c->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC))
                return false;
        return true;
    }

    // The cast of a member's own that is running (a cast with its cast bar, or a channel): what the module needs to know
    // to cancel it for an interrupt.
    struct OwnCast
    {
        bool heal = false;
        bool uncancellable = false;   // a crowd control on an enemy, a resurrection or a summon
        uint32 healTargetPct = 100;
        uint32 elapsedMs = 0;
    };

    // The cast of a member's own that may be cancelled for an interrupt: one with a cast bar. A channel is left alone: it
    // keeps its global cooldown after a cancel, and the interrupt could not be cast.
    bool ReadOwnCast(Unit* caster, OwnCast& out)
    {
        Spell* spell = caster->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!spell || spell->getState() != SPELL_STATE_PREPARING || spell->GetCastTime() <= 0)
            return false;
        SpellInfo const* info = spell->GetSpellInfo();
        if (!info || !spell->IsInterruptable())
            return false;
        constexpr uint64 holds = (1ULL << MECHANIC_STUN) | (1ULL << MECHANIC_FEAR) | (1ULL << MECHANIC_SLEEP) |
                                 (1ULL << MECHANIC_POLYMORPH) | (1ULL << MECHANIC_CHARM) | (1ULL << MECHANIC_HORROR) |
                                 (1ULL << MECHANIC_DISORIENTED) | (1ULL << MECHANIC_FREEZE) | (1ULL << MECHANIC_KNOCKOUT) |
                                 (1ULL << MECHANIC_BANISH) | (1ULL << MECHANIC_SHACKLE) | (1ULL << MECHANIC_ROOT) |
                                 (1ULL << MECHANIC_SAPPED) | (1ULL << MECHANIC_TURN) | (1ULL << MECHANIC_INVULNERABILITY);
        if (((info->GetAllEffectsMechanicMask() | (1ULL << info->Mechanic)) & holds) && !info->IsPositive())
            out.uncancellable = true;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            SpellEffectInfo const& e = info->Effects[i];
            if (e.Effect == kFxHeal || e.Effect == kFxHealMaxHealth || e.Effect == kFxHealMechanical || e.Effect == kFxHealPct ||
                (e.Effect == kFxApplyAura && e.ApplyAuraName == kAuraPeriodicHeal))
                out.heal = true;
            if (e.Effect == SPELL_EFFECT_RESURRECT || e.Effect == SPELL_EFFECT_RESURRECT_NEW || e.Effect == SPELL_EFFECT_SELF_RESURRECT ||
                e.Effect == SPELL_EFFECT_SUMMON || e.Effect == SPELL_EFFECT_SUMMON_PET || e.Effect == SPELL_EFFECT_SUMMON_PLAYER ||
                e.Effect == SPELL_EFFECT_SUMMON_OBJECT_WILD)
                out.uncancellable = true;
        }
        int32 const total = spell->GetCastTime();
        int32 const left = std::max(0, spell->GetCastTimeRemaining());
        out.elapsedMs = total > left ? uint32(total - left) : 0;
        if (out.heal)
        {
            // who it heals, else the lowest member
            Unit* target = spell->m_targets.GetUnitTarget();
            if (target && target->IsAlive() && target->IsFriendlyTo(caster))
                out.healTargetPct = uint32(target->GetHealthPct());
            else if (Player* p = caster->ToPlayer())
                if (Group* group = p->GetGroup())
                    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                        if (Player* m = ref->GetSource())
                            if (m->IsAlive() && m->FindMap() == caster->FindMap())
                                out.healTargetPct = std::min<uint32>(out.healTargetPct, uint32(m->GetHealthPct()));
        }
        return true;
    }

    // THE check of whether a member can use the option on the unit's cast now, for the member that is named first, the
    // backup, and the veto of the class AI alike: the cast can be stopped that way, the member is alive, in control,
    // not the only healer with a member to heal, not casting (an Auto Shot or a wand does not count), the unit is not
    // immune, and the core allows the cast. None when it can, else the first check that fails. `cooldownMs` is the
    // spell's cooldown, for the rotation.
    // `cancelOwn`: the member's own cast is to be cancelled for it (see IntMayCancelOwnCast): a member that casts is
    // then judged as one that does not, and a global cooldown that the cast holds does not count.
    IntRefusal ActRefusal(Player* member, Option const& o, Unit* unit, IntCastFacts const& cast, IntDanger danger,
                          uint32* cooldownMs = nullptr, bool cancelOwn = false)
    {
        PlayerbotAI* ai = member ? GET_PLAYERBOT_AI(member) : nullptr;
        if (!member || !member->IsAlive())
            return IntRefusal::Dead;
        if (!ai || !ai->GetAiObjectContext() || !member->IsInWorld() || member->FindMap() != unit->FindMap())
            return IntRefusal::Other;
        if (!CastStoppable(o.method, cast) || !IntOptionAllowed(o.moves, danger))
            return IntRefusal::NoSpell;
        if (member->HasUnitState(UNIT_STATE_LOST_CONTROL))
            return IntRefusal::Cc;
        if (OnlyHealerNeeded(member))
            return IntRefusal::HealerBusy;
        uint32 id = 0;
        Unit* caster = nullptr;
        if (!ResolveSpell(member, ai, o, id, caster))
            return IntRefusal::NoSpell;
        if (!caster->IsAlive())
            return IntRefusal::Dead;
        if (caster->HasUnitState(UNIT_STATE_LOST_CONTROL))
            return IntRefusal::Cc;
        SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
        if (!info)
            return IntRefusal::NoSpell;
        bool const casting = caster->IsNonMeleeSpellCast(false, false, true);
        if (casting && !(cancelOwn && !o.pet))
            return IntRefusal::Casting;
        if (unit->IsImmunedToSpell(info, caster) || StopImmune(unit, info, caster, o.method))
            return IntRefusal::Immune;
        IntRefusal core = CoreRefusal(caster, info, unit, o.pet);
        if (core == IntRefusal::Gcd && casting && cancelOwn)
        {
            OwnCast own;
            if (ReadOwnCast(caster, own) && IntOwnCastHoldsGcd(own.elapsedMs))
                core = IntRefusal::None;
        }
        if (core != IntRefusal::None)
            return core;
        // (the scan of the unit's surroundings last: only a charge that would work is looked at)
        if (o.moves && !ChargeIsSafe(member, unit))
            return IntRefusal::Other;
        if (cooldownMs)
            *cooldownMs = std::max(info->RecoveryTime, info->CategoryRecoveryTime);
        return IntRefusal::None;
    }

    bool CanActNow(Player* member, Option const& o, Unit* unit, IntCastFacts const& cast, IntDanger danger, uint32* cooldownMs = nullptr)
    {
        return ActRefusal(member, o, unit, cast, danger, cooldownMs) == IntRefusal::None;
    }

    bool IsRangedSpell(Player* member, Option const& o)
    {
        PlayerbotAI* ai = GET_PLAYERBOT_AI(member);
        uint32 id = 0;
        Unit* caster = nullptr;
        if (!ai || !ResolveSpell(member, ai, o, id, caster))
            return false;
        SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
        return info && !(info->RangeEntry && (info->RangeEntry->Flags & SPELL_RANGE_MELEE));
    }

    // The member's spell for the option needs nothing before it goes off: no cast time, the member stands, and the
    // unit is in front of it (or the caster is the pet). Only then the order is answered with little time left.
    bool ActsAtOnce(Player* member, Option const& o, Unit* unit)
    {
        PlayerbotAI* ai = GET_PLAYERBOT_AI(member);
        uint32 id = 0;
        Unit* caster = nullptr;
        if (!ai || !ResolveSpell(member, ai, o, id, caster))
            return false;
        SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
        if (!info || o.moves || info->CalcCastTime(caster) > 0)
            return false;
        return o.pet || (member->IsStandState() && member->HasInArc(float(M_PI), unit));
    }

    // What a warrior keeps of its rage through a stance change (the core: AuraEffect::HandleAuraModShapeshift, Stance
    // Mastery and Tactical Mastery, the warrior spells with icon 139).
    uint32 RageKept(Player* warrior)
    {
        uint32 kept = 0;
        for (auto const& [id, spell] : warrior->GetSpellMap())
        {
            if (spell->State == PLAYERSPELL_REMOVED || !spell->IsInSpec(warrior->GetActiveSpec()))
                continue;
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            if (info && info->SpellFamilyName == SPELLFAMILY_WARRIOR && info->SpellIconID == 139)
                kept += warrior->CalculateSpellDamage(warrior, info, 0) * 10;
        }
        for (auto const& [id, talent] : warrior->GetTalentMap())
        {
            if (talent->State == PLAYERSPELL_REMOVED || !talent->IsInSpec(warrior->GetActiveSpec()))
                continue;
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            if (info && info->SpellFamilyName == SPELLFAMILY_WARRIOR && info->SpellIconID == 139)
                kept += warrior->CalculateSpellDamage(warrior, info, 0) * 10;
        }
        return kept;
    }

    // The member would be able to use the option if it changed its stance first (the core refuses it for the stance, and
    // the stance is checked before the range, so the range and the line of sight are looked at here): it is not a tank,
    // the interrupt and the stance spell are off their cooldowns, the rage it keeps pays for the interrupt, the unit is
    // in melee reach. `cooldownMs` is the interrupt's.
    bool StanceSwapReady(Player* member, Option const& o, Unit* unit, IntDanger danger, bool swapped, uint32* cooldownMs = nullptr)
    {
        PlayerbotAI* ai = GET_PLAYERBOT_AI(member);
        if (!o.form || o.pet || !ai || member->GetShapeshiftForm() == o.form)
            return false;
        uint32 const form = member->GetShapeshiftForm();
        uint32 id = 0;
        Unit* caster = nullptr;
        if (!ResolveSpell(member, ai, o, id, caster))
            return false;
        uint32 const stanceId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", o.stance)->Get();
        SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
        if (!stanceId || !info || member->GetSpellHistory()->HasCooldown(id) || member->GetSpellHistory()->HasCooldown(stanceId))
            return false;
        IntStanceFacts f;
        f.danger = danger;
        f.tank = PlayerbotAI::IsTank(member);
        f.fromDefensive = form == FORM_DEFENSIVESTANCE;
        // the refusal is the stance only when the stance it stands in is not one the spell allows
        f.refusedForStance = info->Stances != 0 && !((form ? 1u << (form - 1) : 0u) & info->Stances);
        f.swapped = swapped;
        f.rage = member->GetPower(POWER_RAGE);
        f.rageKept = RageKept(member);
        int32 const cost = info->CalcPowerCost(member, info->GetSchoolMask());
        f.cost = cost > 0 ? uint32(cost) : 0;
        if (!IntMaySwapStance(f))
            return false;
        if (!member->IsWithinMeleeRange(unit) || !member->IsWithinLOSInMap(unit))
            return false;
        if (cooldownMs)
            *cooldownMs = std::max(info->RecoveryTime, info->CategoryRecoveryTime);
        return true;
    }

    // The first of the member's class's spells that can act on the unit's cast now; when none can, `why` is the refusal
    // of the spell that got the farthest (a class with no such spell: no_spell).
    // `swap` (when given): when no option can act, one the core refuses only for the stance may be taken, after a
    // change of stance (StanceSwapReady); `swap` tells it was. Every option is tried as it is first.
    bool MemberOption(Player* member, Unit* unit, IntCastFacts const& cast, IntDanger danger, Option& out, uint32& cooldownMs,
                      IntRefusal& why, bool cancelOwn = false, bool swapped = true, bool* swap = nullptr)
    {
        why = IntRefusal::NoSpell;
        std::vector<Option const*> other;
        for (Option const& o : OptionsOf(member->getClass()))
        {
            IntRefusal const r = ActRefusal(member, o, unit, cast, danger, &cooldownMs, cancelOwn);
            if (r == IntRefusal::None)
            {
                out = o;
                return true;
            }
            if (r == IntRefusal::Other)
                other.push_back(&o);
            why = IntRefusalCloser(why, r);
        }
        if (swap)
            for (Option const* o : other)
                if (StanceSwapReady(member, *o, unit, danger, swapped, &cooldownMs))
                {
                    out = *o;
                    *swap = true;
                    return true;
                }
        return false;
    }

    // The members' answer to a cast: who interrupts it and who stands by, from who can act now.
    void Assign(PlayerbotAI* botAI, Unit* unit, CastRead const& cast, Rec& r, uint32 now)
    {
        Player* bot = botAI->GetBot();
        Group* group = bot->GetGroup();
        // who was named and did not act is passed over for this cast
        auto const passOver = [&](uint64 guid)
        {
            if (std::find(r.late.begin(), r.late.end(), guid) == r.late.end())
                r.late.push_back(guid);
        };
        bool const mustStop = IntMustStop(IntDanger(r.danger));
        if (r.primary)
        {
            // (a member is passed over by the short bound only once it has had a tick since it was named)
            uint32 lastTick = 0;
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                auto const it = g_tick.find(r.primary);
                lastTick = it == g_tick.end() ? 0 : it->second;
            }
            if (IntMemberLate(true, getMSTimeDiff(r.primaryNamedMs, now), r.primaryCastMs != 0, 0, mustStop,
                              IntTickedSince(r.primaryNamedMs, lastTick)))
                passOver(r.primary);
        }
        if (r.backup && !r.backupCastMs && r.primaryCastMs &&
            IntMemberLate(false, getMSTimeDiff(r.backupNamedMs, now), true, getMSTimeDiff(r.primaryCastMs, now)))
            passOver(r.backup);
        uint64 const oldPrimary = r.primary, oldBackup = r.backup;
        std::vector<IntCandidate> cands;
        std::vector<Player*> who;
        std::vector<Option> options;
        r.refused.clear();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            Option o;
            uint32 cooldownMs = 0;
            if (!m || m->FindMap() != bot->FindMap() || !DungeonLead::IsBotActor(m))
                continue;
            IntRefusal why = IntRefusal::None;
            bool busy = false;
            bool swap = false;
            // a warrior in the wrong stance may change it, once, before anyone has cast for this one
            bool const swapOk = !r.primaryCastMs && !r.backupCastMs;
            PlayerbotAI* memberAI = GET_PLAYERBOT_AI(m);
            bool const slowFits = memberAI && IntSlowStepFits(cast.remainingMs, memberAI->GetReactDelay());
            bool ready = MemberOption(m, unit, cast.facts, IntDanger(r.danger), o, cooldownMs, why, false, r.swapped, swapOk ? &swap : nullptr);
            if (ready && swap && !slowFits)
            {
                // the stance change and the interrupt take two ticks: not for a cast that ends before them
                ready = false;
                swap = false;
                why = IntRefusal::Other;
            }
            if (!ready)
            {
                // a member busy with a cast of its own may cancel it for a cast that must be stopped, once, and only
                // before anyone has cast for this one
                if (why == IntRefusal::Casting && !r.primaryCastMs && !r.backupCastMs)
                {
                    OwnCast own;
                    IntCancelFacts cf;
                    cf.danger = IntDanger(r.danger);
                    // the member that was asked to cancel stays a candidate until it has; nobody else is asked for this cast
                    cf.used = r.cancelBy != 0 && r.cancelBy != m->GetGUID().GetRawValue();
                    if (slowFits && ReadOwnCast(m, own))
                    {
                        cf.ownUncancellable = own.uncancellable;
                        cf.ownHeal = own.heal;
                        cf.healTargetPct = own.healTargetPct;
                        busy = IntMayCancelOwnCast(cf) && MemberOption(m, unit, cast.facts, IntDanger(r.danger), o, cooldownMs, why, true);
                    }
                }
                if (!busy)
                {
                    r.refused.emplace_back(m->GetName(), why);
                    continue;
                }
            }
            IntCandidate c;
            c.busy = busy;
            c.swap = swap;
            c.tank = PlayerbotAI::IsTank(m);
            // passed over before: a candidate only when no other is left
            c.late = std::find(r.late.begin(), r.late.end(), m->GetGUID().GetRawValue()) != r.late.end();
            c.cast = (m->GetGUID().GetRawValue() == r.primary && r.primaryCastMs) || (m->GetGUID().GetRawValue() == r.backup && r.backupCastMs);
            c.id = uint32(m->GetGUID().GetCounter());
            c.kind = IntKindOf(o.method);
            c.ranged = IsRangedSpell(m, o);
            c.cooldownMs = cooldownMs;
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                auto const used = g_used.find(m->GetGUID().GetRawValue());
                c.idleMs = used == g_used.end() ? 600000 : getMSTimeDiff(used->second, now);
            }
            cands.push_back(c);
            who.push_back(m);
            options.push_back(o);
        }
        r.candidates = uint32(cands.size());
        IntPick const pick = PickInterrupters(cands, IntDanger(r.danger), r.away, r.keepSpare);
        // the first member is busy with a cast of its own: ask it to cancel it (its engine does not run while it casts; it
        // acts on the request at its next tick, and casts the interrupt at the one after)
        if (pick.primary >= 0 && cands[pick.primary].busy && !r.cancelBy)
            if (PlayerbotAI* busyAI = GET_PLAYERBOT_AI(who[pick.primary]))
            {
                busyAI->RequestSpellInterrupt();
                r.cancelBy = who[pick.primary]->GetGUID().GetRawValue();
            }
        if (r.primaryCastMs)
        {
            // the first member has cast: it stays named, the backup is the best of the others (until it has cast)
            if (r.backupCastMs)
                return;
            int const next = PickBackupAfter(cands, pick, uint32(ObjectGuid(r.primary).GetCounter()));
            r.backup = 0;
            r.backupName.clear();
            r.backupSpell.clear();
            if (next >= 0)
            {
                r.backup = who[next]->GetGUID().GetRawValue();
                r.backupName = who[next]->GetName();
                r.backupSpell = options[next].spell;
                r.backupOpt = options[next];
                if (r.backup != oldBackup)
                    r.backupNamedMs = now;
            }
            return;
        }
        r.primary = r.backup = 0;
        r.primarySwap = false;
        r.primaryName.clear();
        r.backupName.clear();
        r.primarySpell.clear();
        r.backupSpell.clear();
        if (pick.primary >= 0)
        {
            r.primary = who[pick.primary]->GetGUID().GetRawValue();
            r.primaryName = who[pick.primary]->GetName();
            r.primarySpell = options[pick.primary].spell;
            r.primaryOpt = options[pick.primary];
            r.primarySwap = cands[pick.primary].swap;
            if (r.primary != oldPrimary)
                r.primaryNamedMs = now;
        }
        if (pick.backup >= 0)
        {
            r.backup = who[pick.backup]->GetGUID().GetRawValue();
            r.backupName = who[pick.backup]->GetName();
            r.backupSpell = options[pick.backup].spell;
            r.backupOpt = options[pick.backup];
            if (r.backup != oldBackup)
                r.backupNamedMs = now;
        }
    }

    // A cast that is new: its danger, its side of the tank and the first assignment. Not under the lock (it reads the
    // members).
    Rec Judge(PlayerbotAI* botAI, Unit* unit, CastRead const& cast, uint32 now)
    {
        Player* bot = botAI->GetBot();
        Group* group = bot->GetGroup();
        Rec r;
        r.group = group->GetGUID().GetRawValue();
        r.unit = unit->GetGUID().GetRawValue();
        r.spellId = cast.spellId;
        r.entry = unit->GetEntry();
        r.unitName = unit->GetName();
        r.spellName = cast.info->SpellName[0] ? cast.info->SpellName[0] : "";
        r.firstMs = r.lastSeenMs = r.judgedMs = now;
        r.endMs = cast.endMs;
        r.kickable = CastKickable(cast.facts);
        r.lastRemainingMs = cast.remainingMs;
        r.judged = 1;
        // The table's letters of the spell first (the row of the unit's entry in the dungeon mode, the override facts of
        // its boss plan); what the table does not list is judged by the spell's effects as before.
        bool const heroic = unit->FindMap() && unit->FindMap()->IsHeroic();
        DangerRead const read = ReadDanger(cast.info, unit, unit->GetEntry(), group, heroic);
        bool const useTable = read.useTable;
        r.prio = read.prio;
        r.table = read.fromTable;
        // the must-kick list: a cast that is not on it gets no order; one that is is a must-stop
        KickVerdict const kick = ReadKick(cast, unit->GetEntry(), heroic, read.danger);
        IntDanger const danger = KickDanger(kick, read.danger);
        r.danger = uint32(danger);
        r.kick = uint8(kick);
        // an enemy healer in the fight (by its row): a minor cast does not use the second interrupt
        if (useTable && danger == IntDanger::Minor)
            for (ObjectGuid const& g : botAI->GetAiObjectContext()->GetValue<GuidVector>("attackers")->Get())
            {
                Unit* other = botAI->GetUnit(g);
                if (!other || other == unit || !Eligible(other))
                    continue;
                DungeonThreat::Row const* healer = DungeonThreatMgr::instance().FindMode(other->GetEntry(), heroic);
                if (healer && ThreatIsHealer(*healer))
                {
                    r.keepSpare = true;
                    break;
                }
            }
        r.worthless = !KickOrders(kick) || !CastWorthJudging(cast.facts, danger);
        Player* tank = nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref && !tank; ref = ref->next())
            if (Player* m = ref->GetSource())
                if (m->IsAlive() && m->FindMap() == bot->FindMap() && PlayerbotAI::IsTank(m))
                    tank = m;
        r.away = tank && tank->GetVictim() != unit && unit->GetVictim() != tank;
        if (!r.worthless)
            Assign(botAI, unit, cast, r, now);
        return r;
    }

    // The record of the unit's current cast: judged when it is new, and again with every look (at most every
    // kIntRejudgeMs) until the members have cast. False when the unit is not casting something to judge.
    bool RecordFor(PlayerbotAI* botAI, Unit* unit, Rec& out, CastRead& cast)
    {
        if (!Eligible(unit) || !ReadCast(unit, cast))
            return false;
        uint32 const now = getMSTime();
        uint64 const key = unit->GetGUID().GetRawValue();
        Rec again;
        bool rejudge = false;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_recs.find(key);
            if (it != g_recs.end() && IsSameCast(it->second.spellId, cast.spellId, it->second.endMs, cast.endMs))
            {
                it->second.lastSeenMs = now;
                it->second.lastRemainingMs = cast.remainingMs;
                it->second.endSeenMs = 0;
                if (it->second.worthless || !IntRejudge(it->second.backupCastMs != 0, getMSTimeDiff(it->second.judgedMs, now)))
                {
                    out = it->second;
                    return true;
                }
                again = it->second;
                rejudge = true;
            }
        }
        if (rejudge)
        {
            Assign(botAI, unit, cast, again, now);
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_recs.find(key);
            if (it != g_recs.end() && IsSameCast(it->second.spellId, again.spellId, it->second.endMs, again.endMs))
            {
                if (again.cancelBy)
                    it->second.cancelBy = again.cancelBy;
                // a member that has cast meanwhile (from its own tick) keeps the record as it is
                if (it->second.primaryCastMs == again.primaryCastMs && it->second.backupCastMs == again.backupCastMs)
                {
                    it->second.primary = again.primary;
                    it->second.backup = again.backup;
                    it->second.primaryName = again.primaryName;
                    it->second.backupName = again.backupName;
                    it->second.primarySpell = again.primarySpell;
                    it->second.backupSpell = again.backupSpell;
                    it->second.primaryOpt = again.primaryOpt;
                    it->second.primarySwap = again.primarySwap;
                    it->second.backupOpt = again.backupOpt;
                    it->second.candidates = again.candidates;
                    it->second.refused = again.refused;
                    it->second.primaryNamedMs = again.primaryNamedMs;
                    it->second.backupNamedMs = again.backupNamedMs;
                    it->second.late = again.late;
                }
                it->second.judgedMs = now;
                ++it->second.judged;
                out = it->second;
                return true;
            }
            // the record is gone meanwhile (a pass): judged anew below
        }
        Rec fresh = Judge(botAI, unit, cast, now);
        fresh.leader = 0;
        if (Group* group = botAI->GetBot()->GetGroup())
            fresh.leader = group->GetLeaderGUID().GetRawValue();
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_recs.find(fresh.unit);
        if (it != g_recs.end())
        {
            if (IsSameCast(it->second.spellId, cast.spellId, it->second.endMs, cast.endMs))
            {
                out = it->second;  // judged meanwhile
                return true;
            }
            // the unit casts something else now: the old cast has ended at the latest at this look
            if (!it->second.endSeenMs)
                it->second.endSeenMs = now ? now : 1;
            if (!it->second.worthless)
                g_done.push_back(it->second);
            g_recs.erase(it);
        }
        g_recs[fresh.unit] = fresh;
        g_unitBits |= UnitBit(fresh.unit);
        if (g_done.size() > 128)
            g_done.erase(g_done.begin(), g_done.begin() + (g_done.size() - 128));
        Sync();
        out = fresh;
        return true;
    }

    // A look at a unit that has a record and no longer casts what it recorded: the cast has ended, at the latest now. Noted
    // once; the record keeps open for kIntRecordGapMs (a look that fails for a moment is not an end) and then reports how
    // it ended (what was left of the cast at this look decides between stopped and run out).
    void NoteNotCasting(Unit* unit)
    {
        uint64 const key = unit->GetGUID().GetRawValue();
        if (!(g_unitBits.load() & UnitBit(key)) || !Eligible(unit))
            return;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_recs.find(key);
            if (it == g_recs.end() || it->second.endSeenMs)
                return;
        }
        CastRead other;
        if (ReadCast(unit, other))
            return;  // it casts again: RecordFor's to judge
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_recs.find(key);
        if (it != g_recs.end() && !it->second.endSeenMs)
            it->second.endSeenMs = now ? now : 1;
    }

    // The named member (not one that has cast already) that can act on the cast now.
    bool NamedCanAct(Rec const& rec, Player* any, Unit* unit, IntCastFacts const& cast)
    {
        auto const can = [&](uint64 guid, Option const& o, uint32 castMs)
        {
            if (!guid || castMs)
                return false;
            Player* m = ObjectAccessor::GetPlayer(*any, ObjectGuid(guid));
            bool const late = std::find(rec.late.begin(), rec.late.end(), guid) != rec.late.end();
            return m && IntNamedBlocksStock(CanActNow(m, o, unit, cast, IntDanger(rec.danger)), late);
        };
        return can(rec.primary, rec.primaryOpt, rec.primaryCastMs) || can(rec.backup, rec.backupOpt, rec.backupCastMs);
    }
}

namespace DungeonLead::Interrupts
{
    bool SpellDanger(uint32_t entry, uint32_t spellId, Unit* caster, Group* group, bool heroic, uint32_t& danger, bool& fromTable)
    {
        // worked out once per spell of an entry (the first look with a caster decides it); a look without a caster is
        // judged from the spell alone and not kept
        static std::mutex mtx;
        static std::unordered_map<uint64, DangerRead> book;
        uint64 const key = (uint64(entry) << 33) | (uint64(spellId) << 1) | (heroic ? 1ULL : 0ULL);
        {
            std::lock_guard<std::mutex> lock(mtx);
            auto const it = book.find(key);
            if (it != book.end())
            {
                danger = uint32(it->second.danger);
                fromTable = it->second.fromTable;
                return true;
            }
        }
        SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
        if (!info || !group)
            return false;
        DangerRead const read = ReadDanger(info, caster, entry, group, heroic);
        if (caster)
        {
            std::lock_guard<std::mutex> lock(mtx);
            book.emplace(key, read);
        }
        danger = uint32(read.danger);
        fromTable = read.fromTable;
        return true;
    }

    bool Useful(Player* bot)
    {
        Group* group = bot->GetGroup();
        return bot->IsInCombat() && group && Covered(bot, group);
    }

    bool Step(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        if (!bot->IsAlive())
            return false;
        uint64 const me = bot->GetGUID().GetRawValue();
        uint32 const now = getMSTime();
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            g_tick[me] = now ? now : 1;
        }
        GuidVector const attackers = botAI->GetAiObjectContext()->GetValue<GuidVector>("attackers")->Get();
        for (ObjectGuid const& guid : attackers)
        {
            Unit* unit = botAI->GetUnit(guid);
            if (!unit)
                continue;
            Rec rec;
            CastRead cast;
            if (!RecordFor(botAI, unit, rec, cast))
            {
                NoteNotCasting(unit);
                continue;
            }
            if (rec.worthless)
                continue;
            bool const primary = rec.primary == me;
            if (!primary && rec.backup != me)
                continue;
            Option const opt = primary ? rec.primaryOpt : rec.backupOpt;
            IntStepFacts f;
            f.primary = primary;
            f.remainingMs = cast.remainingMs;
            f.alreadyCast = primary ? rec.primaryCastMs != 0 : rec.backupCastMs != 0;
            f.primaryCast = rec.primaryCastMs != 0;
            f.msSincePrimaryCast = rec.primaryCastMs ? getMSTimeDiff(rec.primaryCastMs, now) : 0;
            // a charge is in flight for a while: the backup waits that much longer
            if (rec.primaryOpt.moves)
                f.msSincePrimaryCast = f.msSincePrimaryCast > kIntChargeFlightMs ? f.msSincePrimaryCast - kIntChargeFlightMs : 0;
            f.msSinceAssigned = getMSTimeDiff(rec.firstMs, now);
            f.msSincePrimaryNamed = rec.primary ? getMSTimeDiff(rec.primaryNamedMs, now) : 0;
            f.backupCast = rec.backupCastMs != 0;
            f.msSinceBackupCast = rec.backupCastMs ? getMSTimeDiff(rec.backupCastMs, now) : 0;
            // the one check of who can act (the heal that comes first is part of it)
            f.danger = IntDanger(rec.danger);
            // the first member of a warrior in the wrong stance: this step changes the stance (not instant: the interrupt
            // follows at a later tick, so the usual guard of time left applies)
            bool const swap = primary && rec.primarySwap && opt.form && bot->GetShapeshiftForm() != opt.form;
            if (swap)
                f.canCast = StanceSwapReady(bot, opt, unit, f.danger, rec.swapped) &&
                            IntSlowStepFits(cast.remainingMs, botAI->GetReactDelay());
            else
            {
                f.canCast = CanActNow(bot, opt, unit, cast.facts, f.danger);
                f.instant = f.canCast && IntMustStop(f.danger) && ActsAtOnce(bot, opt, unit);
            }
            if (!primary)
            {
                Player* first = rec.primary ? ObjectAccessor::GetPlayer(*bot, ObjectGuid(rec.primary)) : nullptr;
                f.primaryCannot = !first || !CanActNow(first, rec.primaryOpt, unit, cast.facts, f.danger);
            }
            if (DecideIntStep(f) != IntStep::Cast)
                continue;
            if (swap)
            {
                if (!botAI->CastSpell(opt.stance, bot))
                    continue;
                std::lock_guard<std::mutex> lock(g_mtx);
                auto const it = g_recs.find(rec.unit);
                if (it != g_recs.end() && IsSameCast(it->second.spellId, rec.spellId, it->second.endMs, rec.endMs))
                    it->second.swapped = true;
                return true;
            }
            bool started = false;
            if (opt.pet)
            {
                uint32 id = 0;
                Unit* caster = nullptr;
                started = ResolveSpell(bot, botAI, opt, id, caster) && caster != bot && caster->CastSpell(unit, id, false) == SPELL_CAST_OK;
                // a creature's cast is to be on its cooldown afterwards (started here unless the cast already did)
                if (started)
                    if (Creature* pet = caster->ToCreature())
                        if (SpellInfo const* info = sSpellMgr->GetSpellInfo(id); info && !pet->GetSpellHistory()->HasCooldown(id))
                            pet->GetSpellHistory()->StartCooldown(info, 0);
            }
            else
                started = botAI->CastSpell(opt.spell, unit);
            if (!started)
                continue;
            std::lock_guard<std::mutex> lock(g_mtx);
            g_used[me] = now;
            auto const it = g_recs.find(rec.unit);
            if (it != g_recs.end() && IsSameCast(it->second.spellId, rec.spellId, it->second.endMs, rec.endMs))
                (primary ? it->second.primaryCastMs : it->second.backupCastMs) = now;
            return true;
        }
        return false;
    }

    bool StockVetoed(PlayerbotAI* botAI, Action* action)
    {
        if (!action)
            return false;
        IntVetoFacts v;
        v.method = StockInterruptMethod(action->getName());
        if (v.method == IntMethod::None)
            return false;
        Group* group = botAI->GetBot()->GetGroup();
        if (!group || !Covered(botAI->GetBot(), group))
            return false;
        Unit* target = action->GetTarget();
        if (!target || !Eligible(target))
            return false;
        CastRead cast;
        if (!ReadCast(target, cast))
            // the unit casts something that has left its cast bar (a missile on its way): no interrupt takes it back
            return target->IsNonMeleeSpellCast(true);
        v.cast = cast.facts;
        if (CastStoppable(v.method, cast.facts))
        {
            Rec rec;
            if (!RecordFor(botAI, target, rec, cast))
                return false;
            v.danger = IntDanger(rec.danger);
            v.namedCanAct = !rec.worthless && NamedCanAct(rec, botAI->GetBot(), target, cast.facts);
        }
        return StockInterruptVetoed(v);
    }

    void Pass(PlayerbotAI* leaderAI)
    {
        if (!g_count.load())
            return;
        Player* leader = leaderAI->GetBot();
        uint64 const leaderKey = leader->GetGUID().GetRawValue();
        uint32 const now = getMSTime();
        std::vector<Rec> done;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (auto it = g_recs.begin(); it != g_recs.end();)
                if (it->second.leader == leaderKey &&
                    IntRecordOver(it->second.endSeenMs != 0, it->second.endSeenMs ? getMSTimeDiff(it->second.endSeenMs, now) : 0,
                                  getMSTimeDiff(it->second.lastSeenMs, now), it->second.lastRemainingMs))
                {
                    if (!it->second.worthless)
                        g_done.push_back(it->second);
                    it = g_recs.erase(it);
                }
                else
                    ++it;
            for (auto it = g_done.begin(); it != g_done.end();)
                if (it->leader == leaderKey)
                {
                    done.push_back(*it);
                    it = g_done.erase(it);
                }
                else
                    ++it;
            Sync();
        }
        for (Rec const& r : done)
        {
            bool const cast = r.primaryCastMs || r.backupCastMs;
            uint32 const castMs = r.primaryCastMs && r.backupCastMs ? std::min(r.primaryCastMs, r.backupCastMs)
                                                                    : (r.primaryCastMs ? r.primaryCastMs : r.backupCastMs);
            // how it ended: the unit is dead or out of sight, or held; else its cast was stopped by somebody else
            Unit* unit = leaderAI->GetUnit(ObjectGuid(r.unit));
            bool const gone = !unit || !unit->IsAlive();
            bool const held = unit && !gone && !Eligible(unit);
            // what was left of the cast when its end was seen (else at the last look)
            bool const endSeen = r.endSeenMs != 0;
            uint32 const leftMs = endSeen ? IntRemainingAtEnd(r.lastRemainingMs, getMSTimeDiff(r.lastSeenMs, r.endSeenMs)) : r.lastRemainingMs;
            std::string refused = "[";
            for (auto const& who : r.refused)
            {
                if (refused.size() > 1)
                    refused += ',';
                refused += "{\"name\":\"" + JsonEscape(who.first) + "\",\"reason\":\"" + ToString(who.second) + "\"}";
            }
            refused += ']';
            RecordEventV2(leaderAI, "interrupt",
                          JsonLine()
                              .Str("unit", r.unitName)
                              .Num("entry", r.entry)
                              .Str("spell", r.spellName)
                              .Num("spell_id", r.spellId)
                              .Num("danger", r.danger)
                              .Str("src", r.table ? "table" : "rule")
                              .Str("prio", DungeonThreat::PrioName(DungeonThreat::Prio(r.prio)))
                              .Bool("kept_spare", r.keepSpare)
                              .Str("kick", ToString(KickVerdict(r.kick)))
                              .Bool("away_from_tank", r.away)
                              .Bool("kickable", r.kickable)
                              .Num("candidates", r.candidates)
                              .Raw("refused", refused)
                              .Num("judged", r.judged)
                              .Str("primary", r.primaryName)
                              .Str("primary_spell", r.primarySpell)
                              .Str("backup", r.backupName)
                              .Str("backup_spell", r.backupSpell)
                              .Bool("primary_cast", r.primaryCastMs != 0)
                              .Bool("backup_cast", r.backupCastMs != 0)
                              .Bool("own_cast_cancelled", r.cancelBy != 0)
                              .Bool("stance_changed", r.swapped)
                              .Num("cast_ms", cast ? int64_t(getMSTimeDiff(r.firstMs, castMs)) : int64_t(-1))
                              .Num("seen_ms", getMSTimeDiff(r.firstMs, r.lastSeenMs))
                              .Num("last_remaining_ms", r.lastRemainingMs)
                              .Bool("end_seen", endSeen)
                              .Str("result", InterruptResult(cast, leftMs, r.primary != 0, gone, held, endSeen))
                              .Done());
        }
    }

    void Forget(uint64_t leaderKey)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto it = g_recs.begin(); it != g_recs.end();)
            it = it->second.leader == leaderKey ? g_recs.erase(it) : std::next(it);
        g_done.erase(std::remove_if(g_done.begin(), g_done.end(), [&](Rec const& r) { return r.leader == leaderKey; }), g_done.end());
        Sync();
    }
}

std::vector<NextAction> DungeonLeadInterruptStrategy::getDefaultActions()
{
    // above the class AI's own interrupts (40 and 42) and the critical heal, below the emergency actions
    return {NextAction("dungeon lead interrupt cast", 44.0f)};
}

void DungeonLeadInterruptStrategy::InitMultipliers(std::vector<Multiplier*>& multipliers)
{
    multipliers.push_back(new DungeonLeadInterruptMultiplier(botAI));
}

bool DungeonLeadInterruptAction::isUseful()
{
    return DungeonLead::Interrupts::Useful(bot);
}

bool DungeonLeadInterruptAction::Execute(Event /*event*/)
{
    return DungeonLead::Interrupts::Step(botAI);
}

float DungeonLeadInterruptMultiplier::GetValue(Action* action)
{
    return DungeonLead::Interrupts::StockVetoed(botAI, action) ? 0.0f : 1.0f;
}
