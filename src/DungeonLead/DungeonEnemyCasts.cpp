/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// The hooks run on the map thread of the caster, for every spell of the server. What a spell outside a dungeon
// session pays: the setting, whether the caster is a creature, and one atomic counter (zero while no session is
// registered). Only in a dungeon instance that has a session does a spell go on to a lock-free look at a small array
// of instance keys and, for a creature in combat, the lock around that instance's book.

#include "DungeonEnemyCasts.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonInterrupts.h"
#include "DungeonLeadKernels.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Playerbots.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace
{
    using namespace DungeonLeadKernel;

    struct Session
    {
        uint64 instanceKey = 0;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 seenMs = 0;
    };

    constexpr uint32 kSessionLapseMs = 120000;  // a session that has not been seen for this long is forgotten

    std::mutex g_mtx;
    std::unordered_map<uint64, Session> g_sessions;  // by the session's leader
    std::unordered_map<uint64, CastBook> g_books;    // by instance key; only for instances with a session
    // The instances with a session, readable without the lock: instance key and the leader's guid, 0 = free.
    std::atomic<uint64> g_slotKey[kCastSlots];
    std::atomic<uint64> g_slotLeader[kCastSlots];
    std::atomic<uint32> g_active{0};

    // Rebuilds the slots from the sessions (caller holds the lock).
    void PublishSlotsLocked()
    {
        uint32 n = 0;
        for (auto const& [leader, s] : g_sessions)
        {
            bool dup = false;
            for (uint32 i = 0; i < n; ++i)
                dup = dup || g_slotKey[i].load(std::memory_order_relaxed) == s.instanceKey;
            if (dup || n >= kCastSlots)
                continue;
            g_slotKey[n].store(s.instanceKey, std::memory_order_relaxed);
            g_slotLeader[n].store(leader, std::memory_order_relaxed);
            ++n;
        }
        for (uint32 i = n; i < kCastSlots; ++i)
        {
            g_slotKey[i].store(0, std::memory_order_relaxed);
            g_slotLeader[i].store(0, std::memory_order_relaxed);
        }
        g_active.store(n, std::memory_order_release);
        for (auto it = g_books.begin(); it != g_books.end();)
        {
            bool live = false;
            for (auto const& [leader, s] : g_sessions)
                live = live || s.instanceKey == it->first;
            it = live ? std::next(it) : g_books.erase(it);
        }
    }

    // The leader of the session in this instance, 0 when there is none (no lock).
    uint64 SessionLeader(uint64 key)
    {
        if (!g_active.load(std::memory_order_acquire))
            return 0;
        for (uint32 i = 0; i < kCastSlots; ++i)
            if (g_slotKey[i].load(std::memory_order_relaxed) == key)
                return g_slotLeader[i].load(std::memory_order_relaxed);
        return 0;
    }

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

    CastBy MemberBy(Player* member, SpellInfo const* info, char const* how)
    {
        CastBy by;
        by.name = member->GetName();
        by.role = PlayerbotAI::IsTank(member) ? "tank" : PlayerbotAI::IsHeal(member) ? "healer" : "dps";
        by.cls = ClassLabel(member);
        by.spell = SpellLabel(info);
        by.how = how;
        return by;
    }

    constexpr uint64 kStopMechanics = (1ULL << MECHANIC_STUN) | (1ULL << MECHANIC_SILENCE) | (1ULL << MECHANIC_INTERRUPT) |
                                      (1ULL << MECHANIC_FEAR) | (1ULL << MECHANIC_HORROR) | (1ULL << MECHANIC_SLEEP) |
                                      (1ULL << MECHANIC_POLYMORPH) | (1ULL << MECHANIC_DISORIENTED) | (1ULL << MECHANIC_FREEZE) |
                                      (1ULL << MECHANIC_KNOCKOUT) | (1ULL << MECHANIC_BANISH) | (1ULL << MECHANIC_SHACKLE) |
                                      (1ULL << MECHANIC_SAPPED);

    // A member's stun, silence, fear, sleep and the like that is on the creature. A creature that is held cannot begin
    // a cast, so a hold that is on it when a cast is cancelled is what cancelled it, or came with the cancel.
    bool HeldByMember(Creature* c, CastBy& by)
    {
        for (auto const& entry : c->GetAppliedAuras())
        {
            Aura const* aura = entry.second ? entry.second->GetBase() : nullptr;
            if (!aura)
                continue;
            SpellInfo const* info = aura->GetSpellInfo();
            if (!(info->GetAllEffectsMechanicMask() & kStopMechanics) && !info->HasAura(SPELL_AURA_MOD_STUN) &&
                !info->HasAura(SPELL_AURA_MOD_SILENCE) && !info->HasAura(SPELL_AURA_MOD_FEAR))
                continue;
            Unit* caster = aura->GetCaster();
            Player* member = caster ? caster->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
            if (!member)
                continue;
            by = MemberBy(member, info, "control");
            return true;
        }
        return false;
    }

    // The creature that casts is an enemy of a dungeon session's party: in an instance that has a session, in
    // combat and not friendly to the session's leader (a neutral creature that fights counts), controlled by no player.
    // The leader has to be on the creature's map. `anyState`: the caller judges a caster that is dead or not in combat.
    Creature* EnemyCaster(Unit* caster, uint64& key, bool anyState)
    {
        if (!caster || !sDungeonLeadConfig.dungeonLeadEnemyCastTelemetry || !g_active.load(std::memory_order_acquire))
            return nullptr;
        Creature* c = caster->ToCreature();
        Map* map = c ? c->FindMap() : nullptr;
        if (!map || !map->IsDungeon())
            return nullptr;
        key = CastInstanceKey(map->GetId(), map->GetInstanceId());
        uint64 const leaderGuid = SessionLeader(key);
        if (!leaderGuid || c->IsControlledByPlayer() || !(anyState || c->IsInCombat()))
            return nullptr;
        Player* leader = ObjectAccessor::GetPlayer(*c, ObjectGuid(leaderGuid));
        return leader && !c->IsFriendlyTo(leader) ? c : nullptr;
    }

    CastNote MakeNote(Creature* c, Spell* spell, SpellInfo const* info, CastKind kind)
    {
        CastNote n;
        n.ts = getMSTime();
        n.kind = kind;
        n.casterEntry = c->GetEntry();
        n.casterGuid = c->GetGUID().GetRawValue();
        n.spellId = info->Id;
        n.timed = CastIsTimed(spell->GetCastTime(), info->IsChanneled());
        n.harmful = !info->IsPositive();
        // by guid: the spell's target pointer is refreshed only in its own update, a cancel can find it dangling
        ObjectGuid const target = spell->m_targets.GetUnitTargetGUID();
        bool chain = false;  // jumps from its target to others near it
        for (SpellEffectInfo const& effect : info->Effects)
            chain = chain || effect.ChainTarget > 1;
        if (info->IsTargetingArea() || chain || !target)
            n.aim = CastAim::Area;
        else if (target == c->GetGUID())
            n.aim = CastAim::Self;
        else
        {
            n.aim = CastAim::Unit;
            n.targetGuid = target.GetRawValue();
        }
        return n;
    }

    class DungeonLeadEnemyCastScript : public AllSpellScript
    {
    public:
        DungeonLeadEnemyCastScript()
            : AllSpellScript("DungeonLeadEnemyCastScript",
                             {ALLSPELLHOOK_CAN_PREPARE, ALLSPELLHOOK_ON_PREPARE, ALLSPELLHOOK_ON_CAST, ALLSPELLHOOK_ON_CAST_CANCEL})
        {
        }

        // A member's interrupt is seen before it is cast: its effect cancels the enemy's cast inside the cast itself,
        // before any later hook of the spell runs. The record names the member and the spell and the unit it is aimed at.
        bool CanPrepare(Spell* spell, SpellCastTargets const* targets, AuraEffect const* /*triggeredByAura*/) override
        {
            if (!sDungeonLeadConfig.dungeonLeadEnemyCastTelemetry || !spell || !targets || !g_active.load(std::memory_order_acquire))
                return true;
            SpellInfo const* info = spell->GetSpellInfo();
            if (!info || !info->HasEffect(SPELL_EFFECT_INTERRUPT_CAST))
                return true;
            Unit* caster = spell->GetCaster() ? spell->GetCaster()->ToUnit() : nullptr;
            Player* member = caster ? caster->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
            Unit* target = targets->GetUnitTarget();
            Map* map = member ? member->FindMap() : nullptr;
            if (!target || !target->IsCreature() || !map || !map->IsDungeon())
                return true;
            uint64 const key = CastInstanceKey(map->GetId(), map->GetInstanceId());
            if (!SessionLeader(key))
                return true;
            CastBy const by = MemberBy(member, info, "interrupt");
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const book = g_books.find(key);
            if (book != g_books.end())
                CastNoteKick(book->second, getMSTime(), target->GetGUID().GetRawValue(), by);
            return true;
        }

        void OnSpellPrepare(Spell* spell, Unit* caster, SpellInfo const* info) override
        {
            if (!info || !spell || spell->IsTriggered())
                return;
            uint64 key = 0;
            Creature* c = EnemyCaster(caster, key, false);
            if (!c || !CastIsTimed(spell->GetCastTime(), info->IsChanneled()))
                return;
            CastNote const n = MakeNote(c, spell, info, CastKind::Start);
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const book = g_books.find(key);
            if (book != g_books.end())
                CastPush(book->second, n);
        }

        void OnSpellCast(Spell* spell, Unit* caster, SpellInfo const* info, bool /*skipCheck*/) override
        {
            if (!info || !spell || spell->IsTriggered())
                return;
            if (!g_active.load(std::memory_order_acquire))
                return;
            uint64 key = 0;
            Creature* c = EnemyCaster(caster, key, true);
            if (!c)
            {
                SpendKick(spell, caster, info);
                return;
            }
            CastNote n = MakeNote(c, spell, info, CastKind::Done);
            if (info->IsChanneled())
            {
                int32 const duration = info->GetDuration();
                n.spanMs = duration > 0 ? std::min<uint32>(uint32(duration), kCastChannelSpanMaxMs) : kCastChannelSpanMaxMs;
            }
            // this hook runs after the effects: the cast may have killed the last member, or its own caster
            bool const fighting = c->IsInCombat() || !c->IsAlive();
            bool const atPlayer = spell->m_targets.GetUnitTargetGUID().IsPlayer();
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const book = g_books.find(key);
            if (book != g_books.end() && (fighting || CastEndsFight(book->second, n, atPlayer)))
                CastPush(book->second, n);
        }

        void OnSpellCastCancel(Spell* spell, Unit* caster, SpellInfo const* info, bool bySelf) override
        {
            if (!info || !spell || spell->IsTriggered())
                return;
            uint64 key = 0;
            Creature* c = EnemyCaster(caster, key, true);
            if (!c || !(c->IsInCombat() || !c->IsAlive()) || !CastIsTimed(spell->GetCastTime(), info->IsChanneled()))
                return;
            // the core restores the state the spell was in before it calls this hook
            CastCancelRole const role = CastCancelRoleFor(info->IsChanneled(), spell->getState());
            if (role == CastCancelRole::Ignore)
                return;
            CastNote n = MakeNote(c, spell, info, role == CastCancelRole::Cut ? CastKind::Cut : CastKind::Cancel);
            CastCancelFacts f;
            f.casterDead = !c->IsAlive();
            f.bySelf = bySelf;
            CastBy held;
            if (!f.casterDead)
                f.controlled = HeldByMember(c, held);
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const book = g_books.find(key);
            if (book == g_books.end())
                return;
            CastBy kicker;
            if (!f.casterDead)
                f.kicked = CastClaimKick(book->second, n.ts, n.casterGuid, kicker);
            n.end = ClassifyCastCancel(f);
            if (n.end == CastEnd::Interrupted)
                n.by = kicker;
            else if (n.end == CastEnd::Controlled)
                n.by = held;
            if (role == CastCancelRole::Cut)
                CastPushCut(book->second, n);
            else
                CastPush(book->second, n);
        }

    private:
        // The member's interrupt has been cast: its record is spent.
        static void SpendKick(Spell* spell, Unit* caster, SpellInfo const* info)
        {
            if (!info->HasEffect(SPELL_EFFECT_INTERRUPT_CAST))
                return;
            Player* member = caster ? caster->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
            Unit* target = spell->m_targets.GetUnitTarget();
            Map* map = member ? member->FindMap() : nullptr;
            if (!target || !map || !map->IsDungeon())
                return;
            uint64 const key = CastInstanceKey(map->GetId(), map->GetInstanceId());
            if (!SessionLeader(key))
                return;
            CastBy const by = MemberBy(member, info, "interrupt");
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const book = g_books.find(key);
            if (book != g_books.end())
                CastSpendKick(book->second, target->GetGUID().GetRawValue(), by);
        }
    };
}

void DungeonLead::AddEnemyCastScripts()
{
    new DungeonLeadEnemyCastScript();
}

void DungeonLead::EnemyCastsOpen(PlayerbotAI* botAI)
{
    if (!sDungeonLeadConfig.dungeonLeadEnemyCastTelemetry)
        return;
    Player* leader = botAI->GetBot();
    Map* map = leader->FindMap();
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> lock(g_mtx);
    bool changed = false;
    for (auto it = g_sessions.begin(); it != g_sessions.end();)
        if (getMSTimeDiff(it->second.seenMs, now) > kSessionLapseMs)
        {
            it = g_sessions.erase(it);
            changed = true;
        }
        else
            ++it;
    uint64 const guid = leader->GetGUID().GetRawValue();
    auto const known = g_sessions.find(guid);
    // A leader outside (released after a wipe) keeps its book until the lapse: the fight is still to be written.
    if (map && map->IsDungeon())
    {
        uint64 const key = CastInstanceKey(map->GetId(), map->GetInstanceId());
        if (known == g_sessions.end() || known->second.instanceKey != key)
        {
            g_sessions[guid] = {key, map->GetId(), map->GetInstanceId(), now};
            g_books.emplace(key, CastBook());
            changed = true;
        }
        else
            known->second.seenMs = now;
    }
    if (changed)
        PublishSlotsLocked();
}

void DungeonLead::EnemyCastsClose(uint64_t leaderGuid)
{
    std::lock_guard<std::mutex> lock(g_mtx);
    if (g_sessions.erase(leaderGuid))
        PublishSlotsLocked();
}

void DungeonLead::NoteMemberDeathCasts(uint32_t mapId, uint32_t instanceId, uint64_t memberGuid, uint32_t passTs)
{
    if (!g_active.load(std::memory_order_acquire))
        return;
    std::lock_guard<std::mutex> lock(g_mtx);
    auto const book = g_books.find(CastInstanceKey(mapId, instanceId));
    if (book != g_books.end())
        MarkCastsBeforeDeath(book->second.notes, memberGuid, passTs);
}

void DungeonLead::WriteEnemyCasts(PlayerbotAI* botAI, uint32_t fightId, uint32_t fightStartTs)
{
    if (!g_active.load(std::memory_order_acquire))
        return;
    Player* bot = botAI->GetBot();
    std::vector<CastNote> notes;
    uint32 dropped = 0, droppedKicks = 0, mapId = 0, instanceId = 0;
    {
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const session = g_sessions.find(bot->GetGUID().GetRawValue());
        if (session == g_sessions.end())
            return;
        mapId = session->second.mapId;
        instanceId = session->second.instanceId;
        auto const book = g_books.find(session->second.instanceKey);
        if (book == g_books.end())
            return;
        notes = CastTakeFight(book->second, now, fightStartTs);
        dropped = book->second.dropped;
        droppedKicks = book->second.droppedKicks;
        book->second.dropped = book->second.droppedKicks = 0;
    }
    CastSummary const summary = AggregateCasts(notes);
    CastRow const& t = summary.total;
    if (!t.started && !t.completed && !t.instant)
        return;
    // how dangerous each spell is, by the judgement the interrupts make (worked out once per spell of an entry); the caster
    // is one of the fight's units that cast it, while it can still be found
    Group* const group = bot->GetGroup();
    Map* const fightMap = bot->FindMap();
    bool const heroic = fightMap && fightMap->IsHeroic();
    std::string spells;
    for (CastRow const& r : summary.rows)
    {
        CreatureTemplate const* ct = sObjectMgr->GetCreatureTemplate(r.casterEntry);
        SpellInfo const* info = sSpellMgr->GetSpellInfo(r.spellId);
        Creature* caster = nullptr;
        for (CastNote const& n : notes)
            if (n.casterEntry == r.casterEntry && n.spellId == r.spellId && n.casterGuid)
            {
                caster = ObjectAccessor::GetCreature(*bot, ObjectGuid(n.casterGuid));
                if (caster)
                    break;
            }
        uint32 danger = 0;
        bool fromTable = false;
        bool const judged = DungeonLead::Interrupts::SpellDanger(r.casterEntry, r.spellId, caster, group, heroic, danger, fromTable);
        std::string by;
        for (CastByCount const& b : r.by)
            by += (by.empty() ? "" : ",") + DungeonLeadKernel::JsonLine()
                                                .Str("name", b.by.name)
                                                .Str("role", b.by.role)
                                                .Str("class", b.by.cls)
                                                .Str("spell", b.by.spell)
                                                .Str("how", b.by.how)
                                                .Num("n", b.n)
                                                .Done();
        DungeonLeadKernel::JsonLine one;
        one.Num("entry", r.casterEntry)
            .Str("unit", ct ? ct->Name : "")
            .Num("spell_id", r.spellId)
            .Str("spell", SpellLabel(info))
            .Num("started", r.started)
            .Num("completed", r.completed)
            .Num("instant", r.instant)
            .Num("interrupted", r.interrupted)
            .Num("controlled", r.controlled)
            .Num("other", r.other)
            .Num("self", r.self)
            .Num("caster_died", r.died)
            .Num("cut", r.cut)
            .Num("cut_interrupted", r.cutInterrupted)
            .Num("cut_controlled", r.cutControlled)
            .Num("no_outcome", r.noOutcome)
            .Num("before_death", r.preDeath)
            .Raw("interrupted_by", "[" + by + "]");
        if (judged)
            one.Num("danger", danger).Str("danger_src", fromTable ? "table" : "rule");
        spells += (spells.empty() ? "" : ",") + one.Done();
    }
    DungeonLead::RecordEventV2(botAI, "enemy_casts",
                               DungeonLeadKernel::JsonLine()
                                   .Num("fight_id", fightId)
                                   .Num("map_id", mapId)
                                   .Num("instance_id", instanceId)
                                   .Num("started", t.started)
                                   .Num("completed", t.completed)
                                   .Num("instant", t.instant)
                                   .Num("interrupted", t.interrupted)
                                   .Num("controlled", t.controlled)
                                   .Num("cancelled_other", t.other)
                                   .Num("cancelled_self", t.self)
                                   .Num("caster_died", t.died)
                                   .Num("cut", t.cut)
                                   .Num("cut_interrupted", t.cutInterrupted)
                                   .Num("cut_controlled", t.cutControlled)
                                   .Num("no_outcome", t.noOutcome)
                                   .Num("before_death", t.preDeath)
                                   .Num("dropped", dropped)
                                   .Num("dropped_kicks", droppedKicks)
                                   .Num("rows_omitted", summary.omitted)
                                   .Raw("spells", "[" + spells + "]")
                                   .Done());
}
