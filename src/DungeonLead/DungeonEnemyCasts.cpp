/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// The hooks run on the map thread of the caster, for every spell of the server: the cheap questions come first
// (the setting, a dungeon map, a creature or a player's interrupt spell), what is kept is a small note under a lock.

#include "DungeonEnemyCasts.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonTelemetryV2.h"
#include "Map.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Playerbots.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "Timer.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace
{
    using namespace DungeonLeadKernel;

    struct MapNote
    {
        uint32 mapId = 0;
        uint32 instanceId = 0;
        CastNote note;
    };

    struct InterruptRecord
    {
        uint32 ts = 0;
        std::string label;
    };

    std::mutex g_mtx;
    std::vector<MapNote> g_notes;
    std::unordered_map<uint64, InterruptRecord> g_interrupts;  // by the unit the interrupt was aimed at
    uint32 g_dropped = 0;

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

    std::string SpellLabel(SpellInfo const* info)
    {
        return info && info->SpellName[0] ? info->SpellName[0] : "";
    }

    void Push(MapNote const& n)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        if (g_notes.size() >= kCastNotesMax)
        {
            g_notes.erase(g_notes.begin());
            ++g_dropped;
        }
        g_notes.push_back(n);
    }

    // The creature that casts is one of the enemies of a dungeon fight: hostile to players, none's pet.
    Creature* EnemyCaster(Unit* caster)
    {
        if (!caster || !sDungeonLeadConfig.dungeonLeadEnemyCastTelemetry)
            return nullptr;
        Creature* c = caster->ToCreature();
        Map* map = c ? c->GetMap() : nullptr;
        if (!c || !map || !map->IsDungeon() || c->IsControlledByPlayer() || !c->IsHostileToPlayers())
            return nullptr;
        return c;
    }

    class DungeonLeadEnemyCastScript : public AllSpellScript
    {
    public:
        DungeonLeadEnemyCastScript()
            : AllSpellScript("DungeonLeadEnemyCastScript", {ALLSPELLHOOK_ON_PREPARE, ALLSPELLHOOK_ON_CAST,
                                                           ALLSPELLHOOK_ON_CAST_CANCEL})
        {
        }

        void OnSpellPrepare(Spell* spell, Unit* caster, SpellInfo const* info) override
        {
            if (!info || !spell || spell->IsTriggered())
                return;
            Creature* c = EnemyCaster(caster);
            if (!c || !CastIsNoted(int32_t(info->CalcCastTime(c)), info->IsChanneled()))
                return;
            MapNote n;
            n.mapId = c->GetMapId();
            n.instanceId = c->GetInstanceId();
            n.note.ts = getMSTime();
            n.note.kind = CastKind::Start;
            n.note.casterEntry = c->GetEntry();
            n.note.casterGuid = c->GetGUID().GetRawValue();
            n.note.spellId = info->Id;
            if (Unit* t = spell->m_targets.GetUnitTarget())
                n.note.targetGuid = t == c ? 0 : t->GetGUID().GetRawValue();
            Push(n);
        }

        void OnSpellCast(Spell* spell, Unit* caster, SpellInfo const* info, bool /*skipCheck*/) override
        {
            if (!info || !spell || spell->IsTriggered())
                return;
            Creature* c = EnemyCaster(caster);
            if (!c || !CastIsNoted(spell->GetCastTime(), info->IsChanneled()))
                return;
            MapNote n;
            n.mapId = c->GetMapId();
            n.instanceId = c->GetInstanceId();
            n.note.ts = getMSTime();
            n.note.kind = CastKind::Done;
            n.note.casterEntry = c->GetEntry();
            n.note.casterGuid = c->GetGUID().GetRawValue();
            n.note.spellId = info->Id;
            if (Unit* t = spell->m_targets.GetUnitTarget())
                n.note.targetGuid = t == c ? 0 : t->GetGUID().GetRawValue();
            Push(n);
        }

        void OnSpellCastCancel(Spell* spell, Unit* caster, SpellInfo const* info, bool bySelf) override
        {
            if (!info || !spell || spell->IsTriggered())
                return;
            Creature* c = EnemyCaster(caster);
            if (!c || !CastIsNoted(spell->GetCastTime(), info->IsChanneled()))
                return;
            MapNote n;
            n.mapId = c->GetMapId();
            n.instanceId = c->GetInstanceId();
            n.note.ts = getMSTime();
            n.note.kind = CastKind::Cancel;
            n.note.casterEntry = c->GetEntry();
            n.note.casterGuid = c->GetGUID().GetRawValue();
            n.note.spellId = info->Id;
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_interrupts.find(n.note.casterGuid);
            if (it != g_interrupts.end() && getMSTimeDiff(it->second.ts, n.note.ts) <= kCastInterruptMatchMs)
            {
                n.note.end = CastEnd::Interrupted;
                n.note.by = it->second.label;
                g_interrupts.erase(it);
            }
            else if (!c->IsAlive())
                n.note.end = CastEnd::CasterDied;
            else
                n.note.end = bySelf ? CastEnd::Self : CastEnd::Other;
            if (g_notes.size() >= kCastNotesMax)
            {
                g_notes.erase(g_notes.begin());
                ++g_dropped;
            }
            g_notes.push_back(n);
        }
    };

    // A member's (or its pet's) interrupt is seen before it is cast: its effects cancel the enemy's cast inside the cast
    // itself, before any later hook runs. The record names the member's class and spell and the unit it was aimed at.
    class DungeonLeadInterruptSeen : public AllSpellScript
    {
    public:
        DungeonLeadInterruptSeen() : AllSpellScript("DungeonLeadInterruptSeen", {ALLSPELLHOOK_CAN_PREPARE}) {}

        bool CanPrepare(Spell* spell, SpellCastTargets const* targets, AuraEffect const* /*triggeredByAura*/) override
        {
            if (!sDungeonLeadConfig.dungeonLeadEnemyCastTelemetry || !spell || !targets)
                return true;
            SpellInfo const* info = spell->GetSpellInfo();
            if (!info || !info->HasEffect(SPELL_EFFECT_INTERRUPT_CAST))
                return true;
            Unit* caster = spell->GetCaster() ? spell->GetCaster()->ToUnit() : nullptr;
            Player* member = caster ? caster->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
            Unit* target = targets->GetUnitTarget();
            if (!member || !target || !target->IsCreature() || !member->GetMap() || !member->GetMap()->IsDungeon())
                return true;
            InterruptRecord r;
            r.ts = getMSTime();
            r.label = std::string(ClassLabel(member)) + ":" + SpellLabel(info);
            std::lock_guard<std::mutex> lock(g_mtx);
            if (g_interrupts.size() > 32)
                g_interrupts.clear();
            g_interrupts[target->GetGUID().GetRawValue()] = r;
            return true;
        }
    };
}

void DungeonLead::AddEnemyCastScripts()
{
    new DungeonLeadEnemyCastScript();
    new DungeonLeadInterruptSeen();
}

void DungeonLead::NoteMemberDeathCasts(uint32_t mapId, uint32_t instanceId, uint64_t memberGuid, uint32_t passTs)
{
    std::lock_guard<std::mutex> lock(g_mtx);
    std::vector<CastNote> mine;
    std::vector<MapNote*> refs;
    for (MapNote& n : g_notes)
        if (n.mapId == mapId && n.instanceId == instanceId)
        {
            mine.push_back(n.note);
            refs.push_back(&n);
        }
    MarkCastsBeforeDeath(mine, memberGuid, passTs);
    for (size_t i = 0; i < mine.size(); ++i)
        refs[i]->note.preDeath = mine[i].preDeath;
}

void DungeonLead::WriteEnemyCasts(PlayerbotAI* botAI, uint32_t fightId, uint32_t fightStartTs)
{
    Player* bot = botAI->GetBot();
    std::vector<CastNote> notes;
    uint32 dropped = 0;
    {
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto it = g_notes.begin(); it != g_notes.end();)
        {
            bool const mine = it->mapId == bot->GetMapId() && it->instanceId == bot->GetInstanceId();
            bool const stale = getMSTimeDiff(it->note.ts, now) > kCastNoteMaxAgeMs;
            if (mine && (!fightStartTs || int32_t(it->note.ts - fightStartTs) >= -3000))
                notes.push_back(it->note);
            if (mine || stale)
                it = g_notes.erase(it);
            else
                ++it;
        }
        dropped = g_dropped;
        g_dropped = 0;
    }
    std::vector<CastRow> const rows = AggregateCasts(notes);
    uint32 started = 0, completed = 0, interrupted = 0, other = 0, self = 0, died = 0, preDeath = 0;
    for (CastNote const& n : notes)
    {
        started += n.kind == CastKind::Start;
        completed += n.kind == CastKind::Done;
        preDeath += n.kind == CastKind::Done && n.preDeath;
        if (n.kind == CastKind::Cancel)
        {
            interrupted += n.end == CastEnd::Interrupted;
            other += n.end == CastEnd::Other;
            self += n.end == CastEnd::Self;
            died += n.end == CastEnd::CasterDied;
        }
    }
    if (!started && !completed)
        return;
    std::string spells;
    for (CastRow const& r : rows)
    {
        CreatureTemplate const* ct = sObjectMgr->GetCreatureTemplate(r.casterEntry);
        SpellInfo const* info = sSpellMgr->GetSpellInfo(r.spellId);
        std::string by;
        for (auto const& b : r.by)
            by += (by.empty() ? "" : ",") + b.first + "x" + std::to_string(b.second);
        DungeonLeadKernel::JsonLine one;
        one.Num("entry", r.casterEntry)
            .Str("unit", ct ? ct->Name : "")
            .Num("spell_id", r.spellId)
            .Str("spell", SpellLabel(info))
            .Num("started", r.started)
            .Num("completed", r.completed)
            .Num("interrupted", r.interrupted)
            .Num("other", r.other)
            .Num("self", r.self)
            .Num("caster_died", r.died)
            .Num("before_death", r.preDeath)
            .Str("interrupted_by", by);
        spells += (spells.empty() ? "" : ",") + one.Done();
    }
    DungeonLead::RecordEventV2(botAI, "enemy_casts",
                               DungeonLeadKernel::JsonLine()
                                   .Num("fight_id", fightId)
                                   .Num("started", started)
                                   .Num("completed", completed)
                                   .Num("interrupted", interrupted)
                                   .Num("cancelled_other", other)
                                   .Num("cancelled_self", self)
                                   .Num("caster_died", died)
                                   .Num("before_death", preDeath)
                                   .Num("dropped", dropped)
                                   .Raw("spells", "[" + spells + "]")
                                   .Done());
}
