/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// The hooks run on the map thread of the victim, for every hit and every aura removal of the server. What an unwatched
// unit pays: one relaxed atomic load while no hold is watched, otherwise a look at at most kMaxWatched guids. The
// lock and the work come only for a watched unit.

#include "DungeonHoldBreak.h"

#include "Creature.h"
#include "DungeonCcHold.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadKernels.h"
#include "Player.h"
#include "Playerbots.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <mutex>

namespace
{
    using DungeonLead::HoldBreak::Cause;

    constexpr uint32 kMaxWatched = 128;  // the holds of every party on the server

    struct Watched
    {
        uint64 victim = 0;
        uint64 caster = 0;
        bool have = false;     // a removal of the hold was seen
        uint32 ms = 0;         // ... when
        Cause cause;
    };

    std::mutex g_mtx;
    std::vector<Watched> g_watched;
    std::atomic<uint32> g_count{0};
    std::atomic<uint64> g_victim[kMaxWatched];  // the victims, for the look without the lock (0 = free)

    bool IsWatched(uint64 victim)
    {
        if (!g_count.load(std::memory_order_acquire))
            return false;
        for (uint32 i = 0; i < kMaxWatched; ++i)
            if (g_victim[i].load(std::memory_order_relaxed) == victim)
                return true;
        return false;
    }

    // The damage of a watched unit that was calculated last in this thread: the spell, for the damage that follows.
    struct Calc
    {
        uint64 victim = 0;
        uint64 attacker = 0;
        int64 spell = -1;
        uint32 ms = 0;
    };
    thread_local Calc t_calc;

    // The last hit of a watched unit in this thread, for the aura's removal inside the same call.
    struct Hit
    {
        uint64 victim = 0;
        uint32 ms = 0;
        Cause cause;
    };
    thread_local Hit t_hit;

    char const* ClassLabel(Player const* p)
    {
        switch (p->getClass())
        {
            case CLASS_WARRIOR:      return "warrior";
            case CLASS_PALADIN:      return "paladin";
            case CLASS_HUNTER:       return "hunter";
            case CLASS_ROGUE:        return "rogue";
            case CLASS_PRIEST:       return "priest";
            case CLASS_DEATH_KNIGHT: return "death_knight";
            case CLASS_SHAMAN:       return "shaman";
            case CLASS_MAGE:         return "mage";
            case CLASS_WARLOCK:      return "warlock";
            case CLASS_DRUID:        return "druid";
            default:                 return "other";
        }
    }

    // Who the attacker is: a member of the party's side (a player, or a bot), a pet or guardian of one, an enemy creature, or
    // nothing the core names. The role is the member's (a pet's owner's).
    Cause WhoIs(Unit* attacker)
    {
        Cause c;
        if (!attacker)
            return c;
        Player* member = attacker->GetCharmerOrOwnerPlayerOrPlayerItself();
        if (member)
        {
            c.who = member == attacker ? (DungeonLead::IsBotActor(member) ? "bot" : "player") : "pet";
            c.name = member->GetName();
            c.cls = ClassLabel(member);
            c.role = PlayerbotAI::IsTank(member) ? "tank" : PlayerbotAI::IsHeal(member) ? "healer" : "dps";
        }
        else if (attacker->IsCreature())
        {
            c.who = "enemy";
            c.name = attacker->GetName();
        }
        return c;
    }
}

namespace DungeonLead::HoldBreak
{
    void Publish(std::vector<std::pair<uint64_t, uint64_t>> const& watched)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        std::vector<Watched> next;
        for (auto const& [victim, caster] : watched)
        {
            if (!victim || next.size() >= kMaxWatched)
                continue;
            auto const kept = std::find_if(g_watched.begin(), g_watched.end(),
                                           [&](Watched const& w) { return w.victim == victim && w.caster == caster; });
            if (kept != g_watched.end())
                next.push_back(*kept);
            else
            {
                Watched w;
                w.victim = victim;
                w.caster = caster;
                next.push_back(w);
            }
        }
        g_watched = std::move(next);
        for (uint32 i = 0; i < kMaxWatched; ++i)
            g_victim[i].store(i < g_watched.size() ? g_watched[i].victim : 0, std::memory_order_relaxed);
        g_count.store(uint32(g_watched.size()), std::memory_order_release);
    }

    bool Take(uint64_t victim, uint64_t caster, uint32_t sinceMs, Cause& out)
    {
        if (!g_count.load(std::memory_order_acquire))
            return false;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (Watched& w : g_watched)
            if (w.victim == victim && w.caster == caster && w.have && int32(w.ms - sinceMs) >= 0)
            {
                out = w.cause;
                w.have = false;
                return true;
            }
        return false;
    }

    void OnSpellDamage(Unit* target, Unit* attacker, uint32_t spellId)
    {
        if (!target || !IsWatched(target->GetGUID().GetRawValue()))
            return;
        t_calc.victim = target->GetGUID().GetRawValue();
        t_calc.attacker = attacker ? attacker->GetGUID().GetRawValue() : 0;
        t_calc.spell = int64(spellId);
        t_calc.ms = getMSTime();
    }

    void OnDamage(Unit* attacker, Unit* victim)
    {
        if (!victim || !IsWatched(victim->GetGUID().GetRawValue()))
            return;
        uint32 const now = getMSTime();
        uint64 const victimRaw = victim->GetGUID().GetRawValue();
        t_hit.victim = victimRaw;
        t_hit.ms = now;
        t_hit.cause = WhoIs(attacker);
        // the spell whose damage was calculated just before, for this attacker and victim; a hit with no calculation
        // before it has no spell known
        if (DungeonLeadKernel::HitSpellKnown(t_calc.victim == victimRaw, attacker && t_calc.attacker == attacker->GetGUID().GetRawValue(),
                                             getMSTimeDiff(t_calc.ms, now)))
            t_hit.cause.spell = t_calc.spell;
        t_calc = Calc();
    }

    void OnAuraRemove(AuraApplication* aurApp, AuraRemoveMode mode)
    {
        if (!aurApp || !aurApp->GetTarget() || !IsWatched(aurApp->GetTarget()->GetGUID().GetRawValue()))
            return;
        Aura const* aura = aurApp->GetBase();
        if (!aura || !DungeonLead::CcHold::IsHoldAura(aura))
            return;
        uint64 const victimRaw = aurApp->GetTarget()->GetGUID().GetRawValue();
        uint64 const casterRaw = aura->GetCasterGUID().GetRawValue();
        uint32 const now = getMSTime();
        bool const named = DungeonLeadKernel::HoldBrokenByDamage(
            mode == AURA_REMOVE_BY_DEFAULT, (aura->GetSpellInfo()->AuraInterruptFlags & AURA_INTERRUPT_FLAG_TAKE_DAMAGE) != 0,
            t_hit.victim == victimRaw, getMSTimeDiff(t_hit.ms, now));
        std::lock_guard<std::mutex> lock(g_mtx);
        for (Watched& w : g_watched)
            if (w.victim == victimRaw && w.caster == casterRaw)
            {
                w.have = true;
                w.ms = now;
                w.cause = named ? t_hit.cause : Cause();
            }
        if (named)
            t_hit = Hit();
    }
}
