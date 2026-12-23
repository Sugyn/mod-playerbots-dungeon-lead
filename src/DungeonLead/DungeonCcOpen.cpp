/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// Crowd control that goes with the pull. The plan is made on the thread that orders the pull and is read-only on the
// members (the spell checks the guard pass makes as well); an order is data under a lock; the cast is made by the
// caster's own AI tick (a map thread); the markers, the records and the putting back of "rti cc" are the world
// thread's pass (the plan of an own pull, made on the leader's tick, leaves its markers to the next pass). A bot's
// "rti cc" is only read by its own tick and written between ticks of the map (the pass, the leader's tick of the
// same map), as the module's other writes to bots are.

#include "DungeonCcOpen.h"
#include "DungeonConeDodge.h"
#include "DungeonHoldBreak.h"

#include "CellImpl.h"
#include "Creature.h"
#include "DungeonCcHold.h"
#include "DungeonFleeGuard.h"
#include "DungeonLeadActions.h"
#include "DungeonRunBack.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonPack.h"
#include "DungeonRouteMgr.h"
#include "DungeonSpotCheck.h"
#include "DungeonTelemetryV2.h"
#include "DungeonThreatMgr.h"
#include "GameObject.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Map.h"
#include "ObjectMgr.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellHistory.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <list>
#include <mutex>
#include <unordered_map>

using namespace DungeonLeadKernel;

namespace
{
    struct Order
    {
        uint64 group = 0;
        uint64 leader = 0;
        uint64 caster = 0;
        uint64 target = 0;
        uint32 kind = 0;              // CcKind
        int icon = -1;
        std::string casterName;
        std::string casterClass;
        std::string targetName;
        uint32 targetEntry = 0;
        std::string rowKind;          // "row" or "own"
        std::string rowName;
        uint32 packSize = 0;
        std::vector<uint64> pack;     // the pack's guids, for what the pack does when the hold lands
        bool backup = false;
        bool playerSlot = false;      // a backup for a real player's marker
        uint64 primary = 0;           // the caster a backup stands by for
        bool standby = false;
        uint32 issuedMs = 0;
        uint32 calledMs = 0;
        uint32 stepStartMs = 0;       // the order, the call, or the moment the hold broke
        uint32 castMs = 0;
        uint32 firstCastMs = 0;
        bool everCast = false;
        bool castTargetFighting = false;
        uint32 tries = 0;
        uint32 casts = 0;
        uint32 reapplies = 0;
        bool landed = false;
        uint32 landedMs = 0;          // the current hold began
        uint32 firstLandedMs = 0;
        uint32 heldTotalMs = 0;
        uint32 nominalMs = 0;
        float healthAtLand = 100.0f;
        uint32 lostCount = 0;
        std::string lostWhy;
        DungeonLead::HoldBreak::Cause lostBy;  // who broke the hold the last time it was lost (`unknown` when the core shows none)
        std::string victimsLand;      // what the pack attacks when the hold lands: t = the tank, c = the caster, m = another member, n = nobody
        std::string victimsLater;
        uint32 aoeVetoes = 0;
        bool done = false;
        bool written = false;
        bool table = false;           // chosen by the threat table's verdict (src=table), else by the rules
        uint8 prio = 0;               // the table's priority class of the unit
        bool pullSeen = false;        // the tank's pull took effect (the hold's grace is begun again then)
        bool inFight = false;         // planned in a fight that no pull plan covered (CcInFight): there is no pull to wait for
        bool extra = false;           // for the units that joined a fight (CcExtras): the caster walks into reach
        uint32 blockedSinceMs = 0;    // the free caster has been out of reach or unable to cast since then (0 = not blocked)
        uint32 blockedMsEnd = 0;      // the longest that lasted
        uint32 approaches = 0;        // walks the order sent its caster on
        uint32 approachRejected = 0;  // walks the order did not send because of what lies on the way or at the spot
        float lastDist = -1.f;        // the caster's distance from the unit, and whether it saw it, at the last tick
        bool lastLos = true;
        bool lastMoving = false;
        CcStep end = CcStep::Wait;
        // the trap: the places, the walk and what became of it (only a hunter's order of kind trap)
        bool trapSpotTried = false;
        bool trapSpotOk = false;
        float layX = 0.f, layY = 0.f, layZ = 0.f;
        float standX = 0.f, standY = 0.f, standZ = 0.f;
        float trapX = 0.f, trapY = 0.f, trapZ = 0.f;
        bool arrow = false;           // Freezing Arrow shot at the place instead of a trap laid by walking there
        uint32 arrowId = 0;
        uint32 spotCandidates = 0, spotNotClear = 0, spotNoSight = 0, spotNoPath = 0;
        bool wantPlace = false;       // the follow action walks the hunter here (Place)
        float wantX = 0.f, wantY = 0.f, wantZ = 0.f;
        uint32 lays = 0;
        uint32 layMs = 0;             // from the order to the first lay
        bool laidLate = false;        // laid where the hunter stood, after the pull
        bool everDown = false;        // a trap of the hunter's was seen on the ground
        float distAtLay = -1.f;       // the unit's distance from the hunter when laid
        float distAtShot = -1.f;
        float trapOffWay = -1.f;      // the laid trap's distance from the unit's way to the hunter
        uint32 shotMs = 0;            // from the order to the first shot
        uint32 retargets = 0;
        std::string tripped;          // the unit that the trap caught instead of the ordered one
        std::string trapEnd;          // why the trap's own part ended the order
        uint32 moveMs = 0;            // the last time the step itself sent the bot to a place
        uint32 stillSinceMs = 0;      // the bot has stood still since then
        uint32 shootSinceMs = 0;      // the shot has been due since then
        uint32 shotCheckMs = 0;
        bool atHunter = false;        // the unit is within kTrapReachedYd of the hunter
        uint32 atHunterSinceMs = 0;   // ... since then
        // the trap ordered at the pull's marking: the pull waits for the trap to lie and the hunter to stand behind it
        bool pre = false;
        bool preReady = false;
        uint32 preReadyMs = 0;        // from the order to the trap lying with the hunter behind it
        uint32 preReadyStampMs = 0;   // the time it was ready
        // Sap as the opening of the pull (an order of the rogue that the pull controller waits for)
        bool opener = false;
        float openX = 0.f, openY = 0.f;   // where the unit stood when ordered
        float startDist = -1.f;           // the rogue's distance from the unit when ordered
        bool everStealthed = false;
        uint32 stealthMs = 0;             // from the order to the stealth
        uint32 castApproachMs = 0;        // from the order to the Sap cast
        float discoveredYd = -1.f;        // the unit's distance from the rogue when it was discovered
        std::string sapEnd;               // why the opening ended without a hold (discovered, unit_moved, no_stealth ...)
        std::string discoveredBy;         // rogue_combat, pack_combat, on_rogue, stealth_lost
        std::string pullAfter;            // the pull controller's state when the order was written
    };

    struct Marker
    {
        uint64 group = 0;
        uint64 leader = 0;
        int icon = -1;
        uint64 target = 0;
        uint32 placedMs = 0;
        bool placed = false;
        bool playerSlot = false;
        bool hasBackup = false;
    };

    struct RtiSaved
    {
        uint64 leader = 0;
        std::string previous;
    };

    // What became of the druids' Entangling Roots in the plans for the units that joined a fight (counters, read by the heartbeat).
    struct RootStat
    {
        enum Kind : uint32 { Pairs, SkipSetting, SkipMana, Offered, Refused, PlansWithDruid, Ordered, Count };
        static void Add(Kind k, uint32 reason = 0)
        {
            ++Counters()[k];
            if (k == Refused)
                ++Reasons()[reason < kReasons ? reason : kReasons - 1];
        }
        static constexpr uint32 kReasons = 12;  // CcRefusal
        static std::atomic<uint32>* Counters()
        {
            static std::atomic<uint32> c[Count];
            return c;
        }
        static std::atomic<uint32>* Reasons()
        {
            static std::atomic<uint32> r[kReasons];
            return r;
        }
    };

    std::mutex g_mtx;
    std::atomic<uint32> g_count{0};  // orders + markers + finished, for the cheap look of the AI ticks
    std::unordered_map<uint64, Order> g_orders;   // by caster
    std::vector<Marker> g_markers;
    std::unordered_map<uint64, RtiSaved> g_rti;   // by bot: the "rti cc" it had before the module set it
    std::vector<Order> g_finished;                // orders that ended and are not written yet (replaced by a new plan)
    std::vector<std::pair<uint64, std::string>> g_plans;  // plan records not written yet: leader, JSON
    std::unordered_map<uint64, uint32> g_lastPlanMs;   // by leader: when the last pull plan of a pack of three or more was made
    std::unordered_map<uint64, uint32> g_inFightTried; // by leader: the start (ms) of the fight that was planned for in the fight
    struct ExtraTrack
    {
        uint32 fightStart = 0;
        std::vector<uint64> seen;                      // the extras that were planned for (a unit is planned for once)
    };
    std::unordered_map<uint64, ExtraTrack> g_extraTrack;  // by leader (CcExtras)

    void Sync()
    {
        g_count = uint32(g_orders.size() + g_markers.size() + g_finished.size() + g_plans.size());
        // the units whose hold is watched for who breaks it (DungeonHoldBreak); caller holds the lock
        std::vector<std::pair<uint64_t, uint64_t>> watched;
        for (auto const& [caster, o] : g_orders)
            if (!o.done && o.target)
                watched.emplace_back(o.target, caster);
        DungeonLead::HoldBreak::Publish(watched);
    }

    // `kind`: the kind of the order that looks (CcKind::Count: none in particular) - a root order also counts its root.
    Aura const* HoldOn(Unit const* target, ObjectGuid caster, uint32 kind = uint32(CcKind::Count))
    {
        for (auto const& entry : target->GetAppliedAuras())
        {
            Aura const* aura = entry.second ? entry.second->GetBase() : nullptr;
            if (!aura || aura->GetCasterGUID() != caster)
                continue;
            if (CcOrderAuraCounts(kind, DungeonLead::CcHold::IsHoldAura(aura), aura->GetSpellInfo()->HasAura(SPELL_AURA_MOD_ROOT)))
                return aura;
        }
        return nullptr;
    }

    bool HeldByParty(Unit const* target, Group* group)
    {
        for (auto const& entry : target->GetAppliedAuras())
        {
            Aura const* aura = entry.second ? entry.second->GetBase() : nullptr;
            if (aura && DungeonLead::CcHold::IsHoldAura(aura) && group->IsMember(aura->GetCasterGUID()))
                return true;
        }
        return false;
    }

    // The spell's range from where the caster stands, and whether the unit is in it with a margin.
    bool InSpellRange(PlayerbotAI* ai, Player* caster, Unit const* target, char const* name, float margin)
    {
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        SpellInfo const* info = id ? sSpellMgr->GetSpellInfo(id) : nullptr;
        return info && caster->GetExactDist(target) <= info->GetMaxRange(false, caster) - margin;
    }

    char const* ClassName(Player const* p)
    {
        switch (p->getClass())
        {
            case CLASS_MAGE:    return "mage";
            case CLASS_PRIEST:  return "priest";
            case CLASS_DRUID:   return "druid";
            case CLASS_WARLOCK: return "warlock";
            case CLASS_ROGUE:   return "rogue";
            case CLASS_HUNTER:  return "hunter";
            case CLASS_PALADIN: return "paladin";
            default:            return "other";
        }
    }

    constexpr uint32 kSapFirstRank = 6770;  // the first spell of the Sap chain: the rogue's, whatever the client's language

    // The facts of what the Sap of a rogue could do to a unit: the highest rank it knows (by the spell's own rank) and the
    // core's data of that rank.
    DungeonLeadKernel::SapFacts SapFactsOf(Player* rogue, Unit* unit)
    {
        DungeonLeadKernel::SapFacts f;
        f.rogueLevel = rogue->GetLevel();
        f.unitLevel = unit->GetLevel();
        f.unitType = unit->GetCreatureType();
        for (auto const& [spellId, spell] : rogue->GetSpellMap())
        {
            if (!spell || !spell->Active || spell->State == PLAYERSPELL_REMOVED)
                continue;
            SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
            if (!info || sSpellMgr->GetFirstSpellInChain(spellId) != kSapFirstRank)
                continue;
            uint32 const rank = sSpellMgr->GetSpellRank(spellId);
            if (rank > f.rank)
            {
                f.rank = rank;
                f.spellTypeMask = info->TargetCreatureType;
                f.spellMaxLevel = info->MaxLevel;
            }
        }
        return f;
    }

    // A real player's class marker is given only when the player knows the spell (an active rank) and the unit is not
    // immune to it.
    bool PlayerCanHold(Player* p, Unit* unit, uint32 kind)
    {
        char const* want = CcKindSpell(kind);
        for (auto const& [spellId, spell] : p->GetSpellMap())
        {
            if (!spell || !spell->Active || spell->State == PLAYERSPELL_REMOVED)
                continue;
            SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
            if (!info || !info->SpellName[0])
                continue;
            std::string name = info->SpellName[0];
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
            if (name == want)
                return !unit->IsImmunedToSpell(info);
        }
        return false;
    }

    // What a pack's units attack, as counts: the leader (t), the caster (c), another member (m), nobody (n).
    std::string VictimsOf(PlayerbotAI* ai, Order const& o)
    {
        Player* bot = ai->GetBot();
        Player* leader = ObjectAccessor::GetPlayer(*bot, ObjectGuid(o.leader));
        uint32 t = 0, c = 0, m = 0, n = 0;
        for (uint64 guid : o.pack)
        {
            if (guid == o.target)
                continue;
            Unit* u = ai->GetUnit(ObjectGuid(guid));
            if (!u || !u->IsAlive())
                continue;
            Unit* v = u->GetVictim();
            Player* p = v ? v->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
            if (!p)
                ++n;
            else if (p == leader)
                ++t;
            else if (p == bot)
                ++c;
            else
                ++m;
        }
        return "t" + std::to_string(t) + "c" + std::to_string(c) + "m" + std::to_string(m) + "n" + std::to_string(n);
    }

    // Puts a bot's own "rti cc" on `icon`, remembering what it was (once: the first value is the one that goes back).
    void SetRti(PlayerbotAI* ai, Player* bot, uint64 leader, int icon)
    {
        Value<std::string>* v = ai->GetAiObjectContext()->GetValue<std::string>("rti cc");
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_rti.find(bot->GetGUID().GetRawValue());
            if (it == g_rti.end())
                g_rti[bot->GetGUID().GetRawValue()] = {leader, v->Get()};
        }
        v->Set(IconName(icon));
    }

    // True when the value is back, or there is nobody to put it back on (the bot is not connected any more). A bot that
    // changed map with its leader is connected and not in the world: it is found by its connection, not by its map.
    bool RestoreRti(uint64 botKey, std::string const& previous)
    {
        Player* bot = ObjectAccessor::FindConnectedPlayer(ObjectGuid(botKey));
        if (!bot)
            return true;
        PlayerbotAI* ai = GET_PLAYERBOT_AI(bot);
        if (!ai || !ai->GetAiObjectContext())
            return false;
        ai->GetAiObjectContext()->GetValue<std::string>("rti cc")->Set(previous);
        return true;
    }

    // The saved value goes from the registry only once it is back on its bot.
    void RestoreRtis(std::vector<std::pair<uint64, std::string>> const& values)
    {
        std::vector<uint64> restored;
        for (auto const& [botKey, previous] : values)
            if (RestoreRti(botKey, previous))
                restored.push_back(botKey);
        if (restored.empty())
            return;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (uint64 key : restored)
            g_rti.erase(key);
    }

    void Finish(Order& o, CcStep why, uint32 now)
    {
        if (o.done)
            return;
        o.done = true;
        o.end = why;
        if (o.landed)
            o.heldTotalMs += getMSTimeDiff(o.landedMs, now);
    }

    // What is taken from the registry to be undone outside the lock: markers down, "rti cc" values back.
    struct Undo
    {
        std::vector<Marker> markers;
        std::vector<std::pair<uint64, std::string>> rti;
    };

    // A leader's orders, markers and saved values (of one group, or all): the orders that were not written are
    // finished into `finished` when `record` is set. Caller holds g_mtx.
    // `keepOpener`: the opening of the pull that is ordered now (the Sap's and the trap's orders and markers) stays.
    // `keepStanding`: what stands for the pull that is being prepared still (a Sap that has landed, a trap order that lives) stays.
    void DropLocked(uint64 leaderKey, uint64 groupKey, bool all, uint32 now, bool record, std::vector<Order>& finished, Undo& undo,
                    bool keepOpener = false, bool keepStanding = false, std::string const& keepRow = std::string())
    {
        std::vector<uint64> kept;
        for (auto it = g_orders.begin(); it != g_orders.end();)
        {
            Order& o = it->second;
            if (o.leader != leaderKey || (!all && o.group != groupKey))
            {
                ++it;
                continue;
            }
            // the opening of this row only: an order of a row that was skipped is dropped at the next one
            bool const thisRow = keepRow.empty() || o.rowName == keepRow;
            if (thisRow && ((keepOpener && (o.opener || o.pre) && getMSTimeDiff(o.issuedMs, now) < 30000) ||
                            (keepStanding && !o.done && ((o.opener && o.landed) || o.pre))))
            {
                kept.push_back(o.target);
                ++it;
                continue;
            }
            if (!o.written && record)
            {
                Finish(o, CcStep::EndFightOver, now);
                o.written = true;
                finished.push_back(o);
            }
            auto const saved = g_rti.find(it->first);
            if (saved != g_rti.end() && saved->second.leader == leaderKey)
            {
                undo.rti.push_back({it->first, saved->second.previous});
            }
            it = g_orders.erase(it);
        }
        for (auto it = g_markers.begin(); it != g_markers.end();)
            if (it->leader == leaderKey && (all || it->group == groupKey) &&
                std::find(kept.begin(), kept.end(), it->target) == kept.end())
            {
                undo.markers.push_back(*it);
                it = g_markers.erase(it);
            }
            else
                ++it;
        if (all)
            for (auto it = g_rti.begin(); it != g_rti.end();)
                if (it->second.leader == leaderKey)
                {
                    undo.rti.push_back({it->first, it->second.previous});
                    ++it;
                }
                else
                    ++it;
    }

    void ApplyUndo(Player* leader, Group* group, Undo const& undo)
    {
        for (Marker const& m : undo.markers)
            if (group && m.placed && group->GetTargetIcon(m.icon) == ObjectGuid(m.target))
                group->SetTargetIcon(m.icon, leader->GetGUID(), ObjectGuid::Empty);
        RestoreRtis(undo.rti);
    }

    // Puts the group's markers that are not up yet on their units (the world thread). An icon that a living unit holds
    // stays with it, except our own kill mark (the square of the kill order, or a stale skull or cross): that one is taken,
    // as a hold is worth more than the third kill target. The marker stays not placed until its icon is free.
    void PlaceMarkers(PlayerbotAI* leaderAI, Player* leader, Group* group, uint64 groupKey, DungeonLeadState const& st)
    {
        std::vector<Marker> todo;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (Marker const& m : g_markers)
                if (m.group == groupKey && !m.placed)
                    todo.push_back(m);
        }
        for (Marker const& m : todo)
        {
            ObjectGuid const holder = group->GetTargetIcon(m.icon);
            Unit* current = leaderAI->GetUnit(holder);
            bool const ours = holder && (holder == st.squareGuid || holder == st.skullGuid || holder == st.crossGuid);
            if (!CcMarkerMayTake(current && current->IsAlive(), holder == ObjectGuid(m.target), ours))
                continue;
            group->SetTargetIcon(m.icon, leader->GetGUID(), ObjectGuid(m.target));
            std::lock_guard<std::mutex> lock(g_mtx);
            for (Marker& w : g_markers)
                if (w.group == groupKey && w.icon == m.icon && w.target == m.target && !w.placed)
                {
                    w.placed = true;
                    w.placedMs = getMSTime();
                }
        }
    }

    // "table,healer" or "rule": where the choice of the unit came from and the table's priority class
    std::string SourceTag(bool table, uint8 prio)
    {
        return table ? std::string("table,") + DungeonThreat::PrioName(DungeonThreat::Prio(prio)) : std::string("rule");
    }

    // The trap of this hunter that lies on the ground (any rank).
    GameObject* TrapOf(Player* bot)
    {
        for (uint32 id : {1499u, 14310u, 14311u, 60202u})
            if (GameObject* go = bot->GetGameObject(id))
                return go;
        return nullptr;
    }

    // The effect a trap's object casts, by the object's own data (the trap spell's summon names it).
    SpellInfo const* TrapEffectInfo(uint32 trapSpellId)
    {
        SpellInfo const* info = sSpellMgr->GetSpellInfo(trapSpellId);
        if (!info)
            return nullptr;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (uint32 const entry = uint32(info->Effects[i].MiscValue))
                if (GameObjectTemplate const* tpl = sObjectMgr->GetGameObjectTemplate(entry))
                    if (tpl->type == GAMEOBJECT_TYPE_TRAP)
                        return sSpellMgr->GetSpellInfo(tpl->trap.spellId);
        return nullptr;
    }

    // The freeze of this hunter's trap on the unit (the trap's own effect, by the trap spells' data), not another hold of the
    // hunter's (Scatter Shot, Wyvern Sting). Where no trap spell names an effect, any hold of the hunter's is taken.
    Aura const* TrapAuraOn(Unit const* unit, ObjectGuid hunter)
    {
        bool named = false;
        for (uint32 id : {1499u, 14310u, 14311u, 60202u})
            if (SpellInfo const* effect = TrapEffectInfo(id))
            {
                named = true;
                if (Aura const* aura = unit->GetAura(effect->Id, hunter))
                    return aura;
            }
        return named ? nullptr : HoldOn(unit, hunter);
    }

    // The aura an order looks for: a trap order's own freeze, any hold of the caster's for the others.
    Aura const* OrderAuraOn(uint32 kind, Unit const* unit, ObjectGuid caster)
    {
        return CcKindIsTrap(kind) ? TrapAuraOn(unit, caster) : HoldOn(unit, caster, kind);
    }

    // What a hunter has against bringing this unit to a trap: both spells are known and the trap is ready, and the unit is not
    // immune to what the trap casts. `kindFits` is the trap's own rules (it is on, the unit is not a caster).
    CcOfferFacts TrapOfferFacts(PlayerbotAI* ai, Player* hunter, Unit* unit, bool kindFits)
    {
        CcOfferFacts f;
        uint32 const trapId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "freezing trap")->Get();
        uint32 const shotId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "distracting shot")->Get();
        f.spellKnown = trapId && shotId;
        if (!f.spellKnown)
            return f;
        f.onCooldown = hunter->GetSpellHistory()->HasCooldown(trapId);
        SpellInfo const* effect = TrapEffectInfo(trapId);
        f.immune = !effect || unit->IsImmunedToSpell(effect);
        f.kindFits = kindFits;
        return f;
    }

    bool PointBeforeEnd(Movement::PointsArray const& way, float back, float& x, float& y, float& z)
    {
        std::vector<WayPoint> points;
        for (auto const& p : way)
            points.push_back({p.x, p.y, p.z});
        WayPoint out;
        if (!DungeonLeadKernel::PointBeforeEnd(points, back, out))
            return false;
        x = out.x;
        y = out.y;
        z = out.z;
        return true;
    }

    // The enemies that do not fight yet and would notice the hunter, with the range at which each does (the core's own number,
    // the server's aggro rate included): the unengaged units of the pack and the ones that are not of it.
    std::vector<TrapWatcher> WatchersOf(PlayerbotAI* ai, Player* bot, std::vector<uint64> const& pack, std::vector<Unit*>& strangers)
    {
        std::vector<TrapWatcher> out;
        for (uint64 guid : pack)
            if (Creature* c = ai->GetCreature(ObjectGuid(guid)); c && c->IsAlive() && !c->IsInCombat())
                out.push_back({c->GetPositionX(), c->GetPositionY(), c->GetAttackDistance(bot)});
        for (ObjectGuid const& guid : ai->GetAiObjectContext()->GetValue<GuidVector>("possible targets no los")->Get())
        {
            Unit* u = ai->GetUnit(guid);
            if (!u || !u->IsAlive() || u->IsPlayer() || u->IsInCombat() ||
                std::find(pack.begin(), pack.end(), guid.GetRawValue()) != pack.end())
                continue;
            strangers.push_back(u);
            if (Creature* c = u->ToCreature())
                out.push_back({c->GetPositionX(), c->GetPositionY(), c->GetAttackDistance(bot)});
        }
        return out;
    }

    // The follow action stops about three yards short of its place (its distance plus the hunter's combat reach) and runs only
    // out of combat: the step itself sends the bot to the exact place, not more often than every two seconds while it moves.
    void MoveExact(Player* bot, float x, float y, float z, uint32& lastMs, uint32 now)
    {
        if (bot->GetExactDist(x, y, z) < 0.8f)
            return;
        if (bot->isMoving() && lastMs && getMSTimeDiff(lastMs, now) < 2000)
            return;
        if (bot->IsNonMeleeSpellCast(false, false, true))
            return;
        if (DungeonLead::InJumpFlight(bot))
            return;  // in the air on the authored jump: an order's walk never cuts a flight short
        bot->GetMotionMaster()->MovePoint(0, x, y, z, FORCED_MOVEMENT_NONE, 0.0f, 0.0f, true, false);
        lastMs = now;
    }

    // An order that ends takes back the walk it sent its caster on (a walk of its own sent in the last few seconds, not one of the
    // class AI's or of an area avoidance).
    constexpr uint32 kApproachWalkLiveMs = 4000;
    void CancelApproachWalk(Player* bot)
    {
        if (!bot || !bot->IsAlive() || !bot->isMoving() || DungeonLead::InJumpFlight(bot) || DungeonLead::AvoidingArea(bot))
            return;
        if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == POINT_MOTION_TYPE)
            bot->StopMoving();
    }

    // The hunter faces an angle for the cast that follows in the same call: the orientation is set at once, as the playerbots
    // facing does it (Unit::SetFacingTo only starts a spline that turns the unit at a later movement update, and a running
    // spline would turn it back). A hunter that still moves is stopped and the cast is left for the next tick.
    bool FaceForCast(Player* bot, float angle)
    {
        if (DungeonLead::InJumpFlight(bot))
            return false;  // in the air on the authored jump: no stop, no cast
        if (bot->isMoving())
        {
            bot->StopMoving();
            return false;
        }
        bot->SetOrientation(angle);
        if (!bot->IsRooted())
            bot->SendMovementFlagUpdate(true);
        return true;
    }

    // Freezing Arrow (level 80, 40 yards, a trap at the place it lands): when the hunter stands where the unit's way to it
    // has a clear place 8 yards before it, the arrow goes there and the hunter does not walk.
    bool PickArrowSpot(PlayerbotAI* ai, Player* bot, Unit* target, Player* leader, Order& o,
                       std::vector<std::pair<float, float>> const& others, std::vector<Unit*> const& strangers)
    {
        uint32 const arrowId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "freezing arrow")->Get();
        Map* map = bot->GetMap();
        if (!arrowId || !bot->HasSpell(arrowId) || bot->GetSpellHistory()->HasCooldown(arrowId) || !map)
            return false;
        constexpr float kArrowBackYd = 8.0f;
        float const dist = bot->GetExactDist2d(target);
        if (dist < kTrapLateMinYd || dist > 33.0f ||
            !map->isInLineOfSight(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() + 2.0f, target->GetPositionX(),
                                  target->GetPositionY(), target->GetPositionZ() + 1.5f, bot->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS,
                                  VMAP::ModelIgnoreFlags::Nothing))
            return false;
        PathGenerator its(target);
        its.CalculatePath(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        constexpr uint32 bad = PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY | PATHFIND_INCOMPLETE;
        float x = 0.f, y = 0.f, z = 0.f;
        if ((its.GetPathType() & bad) || its.getPathLength() > dist * 1.5f + 6.0f || !PointBeforeEnd(its.GetPath(), kArrowBackYd, x, y, z))
            return false;
        TrapSpot spot;
        spot.ok = true;
        spot.layX = spot.standX = bot->GetPositionX();
        spot.layY = spot.standY = bot->GetPositionY();
        spot.trapX = x;
        spot.trapY = y;
        bool clear = TrapSpotClear(spot, others, leader->GetPositionX(), leader->GetPositionY());
        for (Unit* u : strangers)
            clear = clear && std::hypot(u->GetPositionX() - x, u->GetPositionY() - y) >= kTrapClearUnitYd;
        if (!clear || !map->isInLineOfSight(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() + 2.0f, x, y, z + 1.0f,
                                           bot->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing))
            return false;
        o.layX = o.standX = spot.standX;
        o.layY = o.standY = spot.standY;
        o.layZ = o.standZ = bot->GetPositionZ();
        o.trapX = x;
        o.trapY = y;
        o.trapZ = z;
        o.arrow = true;
        o.arrowId = arrowId;
        o.trapSpotOk = true;
        return true;
    }

    // The place where the hunter lays the trap and the place where it waits, found where the walk and the sight allow:
    // the trap lies on the unit's own way to the waiting place, clear of the way of the rest of the pack to the tank, and
    // no enemy that is not of the pack is near. The counts of what turned the places down are kept for the record.
    void PickTrapSpot(PlayerbotAI* ai, Player* bot, Unit* target, Player* leader, Order& o)
    {
        o.trapSpotTried = true;
        Map* map = bot->GetMap();
        if (!map || !target || !leader)
            return;
        std::vector<std::pair<float, float>> others;
        for (uint64 guid : o.pack)
            if (guid != o.target)
                if (Unit* u = ai->GetUnit(ObjectGuid(guid)); u && u->IsAlive())
                    others.push_back({u->GetPositionX(), u->GetPositionY()});
        std::vector<Unit*> strangers;
        std::vector<TrapWatcher> const watchers = WatchersOf(ai, bot, o.pack, strangers);
        constexpr float kOnWayYd = kTrapOnWayYd;
        ++o.spotCandidates;
        if (PickArrowSpot(ai, bot, target, leader, o, others, strangers))
            return;
        --o.spotCandidates;
        // the lay place is outside the unit's own aggro range and the slack (the hunter walks there and stands there), and
        // the waiting place, farther off still, is within the shot's reach
        float const front = std::max(kTrapFrontYd, bot->GetCombatReach());
        float const layYd = std::max(kTrapLayFromUnitYd, target->ToCreature() ? target->ToCreature()->GetAttackDistance(bot) + kTrapAggroSlackYd : 0.0f);
        if (layYd + kTrapBackYd - front > kTrapShotMaxYd)
        {
            ++o.spotNotClear;  // the unit is noticed from so far off that the shot cannot reach from outside it
            return;
        }
        for (TrapSpot const& c : TrapCandidates(target->GetPositionX(), target->GetPositionY(), bot->GetPositionX(),
                                                bot->GetPositionY(), leader->GetPositionX(), leader->GetPositionY(), layYd, front))
        {
            ++o.spotCandidates;
            bool clear = TrapSpotClear(c, others, leader->GetPositionX(), leader->GetPositionY()) &&
                         TrapPointClear(c.layX, c.layY, watchers) && TrapPointClear(c.standX, c.standY, watchers);
            for (Unit* u : strangers)  // a stranger near the trap would trip it
                clear = clear && std::hypot(u->GetPositionX() - c.trapX, u->GetPositionY() - c.trapY) >= kTrapClearUnitYd;
            if (!clear)
            {
                ++o.spotNotClear;
                continue;
            }
            float const tz = target->GetPositionZ();
            auto const height = [&](float x, float y) { return map->GetHeight(bot->GetPhaseMask(), x, y, tz + 3.0f, true); };
            float const lz = height(c.layX, c.layY), sz = height(c.standX, c.standY);
            if (lz <= INVALID_HEIGHT || sz <= INVALID_HEIGHT || std::fabs(lz - tz) > 6.0f || std::fabs(sz - tz) > 6.0f ||
                !DungeonLead::SpotCheck::Ok(bot, c.layX, c.layY, lz, leader->GetPositionZ()) ||  // not on a rail's top
                !map->isInLineOfSight(c.standX, c.standY, sz + 2.0f, target->GetPositionX(), target->GetPositionY(), tz + 1.5f,
                                      bot->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing))
            {
                ++o.spotNoSight;
                continue;
            }
            // the hunter's own way to the lay place, and the unit's way to the waiting place with the trap on it
            PathGenerator mine(bot);
            mine.CalculatePath(c.layX, c.layY, lz);
            PathGenerator its(target);
            its.CalculatePath(c.standX, c.standY, sz);
            constexpr uint32 bad = PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY | PATHFIND_INCOMPLETE;
            if ((mine.GetPathType() & bad) || (its.GetPathType() & bad))
            {
                ++o.spotNoPath;
                continue;
            }
            std::vector<std::pair<float, float>> walk;
            for (auto const& pt : mine.GetPath())
                walk.push_back({pt.x, pt.y});
            if (!TrapWayClear(walk, watchers))
            {
                ++o.spotNotClear;
                continue;
            }
            float const straight = std::hypot(c.layX - bot->GetPositionX(), c.layY - bot->GetPositionY());
            float const itsStraight = std::hypot(c.standX - target->GetPositionX(), c.standY - target->GetPositionY());
            float nearest = 1000.0f;
            Movement::PointsArray const& way = its.GetPath();
            for (size_t i = 0; i + 1 < way.size(); ++i)
                nearest = std::min(nearest, DistanceToSegment2D(c.trapX, c.trapY, way[i].x, way[i].y, way[i + 1].x, way[i + 1].y));
            if (mine.getPathLength() > straight * 2.0f + 4.0f || mine.getPathLength() > 80.0f ||
                its.getPathLength() > itsStraight * 1.5f + 6.0f || nearest > kOnWayYd)
            {
                ++o.spotNoPath;
                continue;
            }
            o.layX = c.layX;
            o.layY = c.layY;
            o.layZ = lz;
            o.standX = c.standX;
            o.standY = c.standY;
            o.standZ = sz;
            o.trapX = c.trapX;
            o.trapY = c.trapY;
            o.trapSpotOk = true;
            return;
        }
    }

    // The pack as candidates for a hold: the units that live, by the id that is their place in `byId`.
    struct PackView
    {
        std::vector<CcCandidate> candidates;
        std::vector<Creature*> byId;
        std::vector<uint64> guids;
        bool useTable = false;                       // the threat table decides here
        DungeonThreat::Plan const* plan = nullptr;   // the table's pack plan that fits the group
    };

    // A member of the group is casting a hold at the unit now (the class AI placed it a moment ago and it has not landed).
    bool HoldBeingCast(Player* leader, Unit const* unit)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || m->FindMap() != leader->FindMap())
                continue;
            for (uint32 slot : {uint32(CURRENT_GENERIC_SPELL), uint32(CURRENT_CHANNELED_SPELL)})
            {
                Spell const* cast = m->GetCurrentSpell(slot);
                if (!cast || cast->m_targets.GetUnitTargetGUID() != unit->GetGUID() || !cast->GetSpellInfo() ||
                    !cast->GetSpellInfo()->SpellName[0])
                    continue;
                std::string name = cast->GetSpellInfo()->SpellName[0];
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
                for (uint32 k = 0; k < kCcKinds; ++k)
                    if (!CcKindIsOpening(k) && !CcKindIsTrap(k) && name == CcKindSpell(k) &&
                        (k != uint32(CcKind::Roots) || sDungeonLeadConfig.dungeonLeadCcExtrasRoots))
                        return true;
            }
        }
        return false;
    }

    // `inFight`: the plan is made in a fight (CcInFight). The units the party kills are the tank's victim (`pullTarget`), the
    // skull and the cross, whatever the threat table says of the cross (the next target of the tank is not held); a unit the
    // party has hit counts as fighting, and one a member is casting a hold at is held already.
    PackView ViewPack(Player* leader, DungeonLeadState const& st, std::vector<Creature*> const& units, Creature* pullTarget,
                      bool inFight = false)
    {
        PackView v;
        std::vector<CcCandidate>& candidates = v.candidates;
        std::vector<Creature*>& byId = v.byId;
        std::vector<uint64>& packGuids = v.guids;
        uint32 packMax = 0;
        for (Creature* c : units)
            if (c && c->IsAlive())
                packMax = std::max(packMax, c->GetMaxHealth());
        // the threat table: the pack plan that fits the group, and the row of each unit (the heroic row in a heroic
        // dungeon); a unit without a row is judged by the rules alone
        bool const heroic = leader->FindMap() && leader->FindMap()->IsHeroic();
        bool const useTable = ThreatTableCovers(sDungeonLeadConfig.dungeonLeadThreatTable, heroic);
        v.useTable = useTable;
        if (useTable)
        {
            std::vector<uint32_t> present;
            for (Creature* c : units)
                if (c && c->IsAlive())
                    present.push_back(c->GetEntry());
            v.plan = ThreatPlanFor(DungeonThreatMgr::instance().Plans(), leader->GetMapId(), present, uint32_t(present.size()));
        }
        for (Creature* c : units)
        {
            if (!c || !c->IsAlive())
                continue;
            CcCandidate cand;
            cand.id = uint32(byId.size() + 1);
            CreatureTemplate const* ct = c->GetCreatureTemplate();
            cand.facts.elite = ct && (ct->rank == CREATURE_ELITE_ELITE || ct->rank == CREATURE_ELITE_RAREELITE ||
                                      ct->rank == CREATURE_ELITE_WORLDBOSS);
            cand.facts.boss = c->IsDungeonBoss() || (ct && ct->rank == CREATURE_ELITE_WORLDBOSS);
            cand.facts.caster = c->getPowerType() == POWER_MANA;
            cand.facts.hasMana = c->GetMaxPower(POWER_MANA) > 0;
            cand.facts.maxHealth = c->GetMaxHealth();
            cand.facts.packMaxHealth = packMax;
            // the units the party kills first are never held: the one the tank pulls and the skull and, by the module's own
            // rule, the cross. With the threat table the cross may be held (the order takes its marker and the cross moves
            // on to the next unit): two kill targets and a hold are too much for a pack of four.
            cand.pullTarget = c == pullTarget || c->GetGUID() == st.targetPrimary ||
                              ((!useTable || inFight) && c->GetGUID() == st.targetSecondary);
            cand.controlled = c->HasBreakableByDamageCrowdControlAura() || (inFight && HoldBeingCast(leader, c));
            cand.evading = DungeonLead::EvadeVerdictFor(leader, st, c) == EvadeVerdict::Evading;
            cand.fighting = inFight ? CcUnitHit(c->GetHealth(), c->GetMaxHealth()) : c->IsInCombat();
            if (useTable)
                if (DungeonThreat::Row const* row = DungeonThreatMgr::instance().FindMode(c->GetEntry(), heroic))
                    cand.threat = ThreatInfoOf(*row, v.plan, c->GetEntry());
            candidates.push_back(cand);
            byId.push_back(c);
            packGuids.push_back(c->GetGUID().GetRawValue());
        }

        return v;
    }

    // Whether the spell's mana is there now.
    bool ManaEnough(Player* m, SpellInfo const* info)
    {
        return !info || info->PowerType != POWER_MANA || int32(m->GetPower(POWER_MANA)) >= info->CalcPowerCost(m, info->GetSchoolMask());
    }

    // What the member has for holding a unit with a kind of crowd control: it knows the spell, the spell is off cooldown, the
    // mana is there and the unit is of a type the kind hits and not immune to it. Where the member stands or walks now does not
    // count (it is in place by the time the pull has taken effect, or the order's range wait ends and the backup is called).
    CcOfferFacts HoldFacts(PlayerbotAI* ai, Player* m, Creature* unit, uint32 kind)
    {
        CcOfferFacts f;
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", CcKindSpell(kind))->Get();
        f.spellKnown = id && m->HasSpell(id);
        if (!f.spellKnown)
            return f;
        SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
        CreatureTemplate const* ct = unit->GetCreatureTemplate();
        f.onCooldown = m->GetSpellHistory()->HasCooldown(id);
        f.typeHit = CcKindHitsType(kind, ct ? ct->type : 0);
        f.immune = !info || unit->IsImmunedToSpell(info);
        f.manaEnough = ManaEnough(m, info);
        return f;
    }

    // What each bot can hold, by what it has (HoldFacts, TrapOfferFacts) and not by where it stands; the real players present.
    // `skipUnit` is a unit that is held by another order already (0 = none). `inFight`: a plan made in a fight, where the
    // trap (an opening of a pull) is not offered. A bot that makes no offer is named in `refused` with the reason of its
    // nearest try (CcRefusal).
    void BuildOffers(Player* leader, Group* group, PackView const& view, bool heroic, bool tableFallback,
                     std::vector<uint32> const& holdable, uint32 skipUnit, bool inFight, std::vector<Player*>& members,
                     std::vector<CcOffer>& offers, std::vector<Player*>& players,
                     std::vector<std::pair<std::string, CcRefusal>>& refused, bool skipBusy = false)
    {
        std::vector<CcCandidate> const& candidates = view.candidates;
        std::vector<Creature*> const& byId = view.byId;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || m == leader || !m->IsAlive() || m->FindMap() != leader->FindMap())
                continue;
            if (!DungeonLead::IsBotActor(m))
            {
                players.push_back(m);
                continue;
            }
            if (PlayerbotAI::IsTank(m))
            {
                refused.emplace_back(m->GetName(), CcRefusal::Tank);
                continue;
            }
            if (skipBusy)
            {
                // one order per member: a member that holds a unit (or stands by for one) is not asked again
                bool busy = false;
                {
                    std::lock_guard<std::mutex> lock(g_mtx);
                    auto const it = g_orders.find(m->GetGUID().GetRawValue());
                    busy = it != g_orders.end() && !it->second.done;
                }
                if (busy)
                {
                    refused.emplace_back(m->GetName(), CcRefusal::Busy);
                    continue;
                }
            }
            PlayerbotAI* ai = GET_PLAYERBOT_AI(m);
            if (!ai || !ai->GetAiObjectContext())
                continue;
            if (m->getPowerType() == POWER_MANA && m->GetPowerPct(POWER_MANA) < 25.0f)
            {
                refused.emplace_back(m->GetName(), CcRefusal::LowMana);
                continue;
            }
            uint32 const caster = uint32(members.size());
            CcRefusal nearest = CcRefusal::NoUnit;
            bool offered = false;
            for (CcCandidate const& cand : candidates)
            {
                if (cand.id == skipUnit || std::find(holdable.begin(), holdable.end(), cand.id) == holdable.end())
                    continue;
                Creature* unit = byId[cand.id - 1];
                // Sap is the opening of a pull that needs the member next to the unit and unseen: not planned here, only the
                // holds that are cast from where the member stands. The trap is laid by the hunter wherever it stands, and
                // holds a unit that runs to it: not a unit that fights from range.
                for (uint32 k = 0; k < kCcKinds; ++k)
                {
                    if (CcKindIsOpening(k) || (inFight && CcKindIsTrap(k)))
                        continue;
                    // a root holds a unit that has no mana pool (a caster keeps casting while rooted), for the units that joined a fight
                    // (it breaks by damage). The power type says nothing here: the core gives every creature mana as its power type.
                    if (k == uint32(CcKind::Roots))
                    {
                        bool const druid = m->getClass() == CLASS_DRUID;
                        bool const allowed = skipBusy && sDungeonLeadConfig.dungeonLeadCcExtrasRoots;
                        if (druid)
                            RootStat::Add(RootStat::Pairs);
                        if (!allowed || cand.facts.hasMana)
                        {
                            if (druid)
                                RootStat::Add(!allowed ? RootStat::SkipSetting : RootStat::SkipMana);
                            continue;
                        }
                    }
                    CcOfferFacts facts;
                    if (CcKindIsTrap(k))
                    {
                        if (m->getClass() != CLASS_HUNTER)
                            facts.spellKnown = false;
                        else
                            facts = TrapOfferFacts(ai, m, unit,
                                              CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcTrap, heroic) && CcTrapMayHold(cand, tableFallback));
                    }
                    else
                        facts = HoldFacts(ai, m, unit, k);
                    facts.tableAllows = ThreatKindAllowed(cand.threat, k);
                    CcRefusal const verdict = JudgeCcOffer(facts);
                    if (k == uint32(CcKind::Roots) && m->getClass() == CLASS_DRUID)
                        RootStat::Add(verdict == CcRefusal::None ? RootStat::Offered : RootStat::Refused, uint32(verdict));
                    if (verdict == CcRefusal::None)
                    {
                        // where the member stands is no part of the offer, only of who is the primary: a member that can cast at
                        // once goes before one that must come into range (the trap is laid wherever the hunter stands)
                        bool const reach = CcKindIsTrap(k) || (InSpellRange(ai, m, unit, CcKindSpell(k), kCcRangeMarginYd) &&
                                                               m->IsWithinLOSInMap(unit));
                        offers.push_back({caster, cand.id, k, reach});
                        offered = true;
                    }
                    else
                        nearest = CcNearerRefusal(nearest, verdict);
                }
            }
            if (!offered)
                refused.emplace_back(m->GetName(), nearest);
            members.push_back(m);
        }
    }

    // The refused bots as the plan record's list: [{"name":..., "reason":...}].
    std::string RefusedJson(std::vector<std::pair<std::string, CcRefusal>> const& refused)
    {
        std::string out = "[";
        for (auto const& who : refused)
        {
            if (out.size() > 1)
                out += ',';
            out += "{\"name\":\"" + JsonEscape(who.first) + "\",\"reason\":\"" + ToString(who.second) + "\"}";
        }
        return out + "]";
    }

    void WriteOrder(PlayerbotAI* leaderAI, DungeonLeadState const& st, Order const& o)
    {
        bool const fight = st.fightStartTs && int32(o.issuedMs - st.fightStartTs) <= 2000;
        DungeonLeadKernel::JsonLine j;
        j.Str("kind", o.rowKind)
            .Str("name", o.rowName)
            .Str("role", o.playerSlot ? "player_backup" : o.backup ? "backup" : "primary")
            .Str("caster", o.casterName)
            .Str("class", o.casterClass)
            .Str("spell", CcKindSpell(o.kind))
            .Str("marker", IconName(o.icon))
            .Str("target", o.targetName)
            .Str("src", o.table ? "table" : "rule")
            .Str("prio", DungeonThreat::PrioName(DungeonThreat::Prio(o.prio)))
            .Num("entry", o.targetEntry)
            .Num("pack", o.packSize)
            .Bool("called", !o.backup || o.calledMs != 0)
            .Bool("landed", o.firstLandedMs != 0)
            .Bool("target_fighting_at_cast", o.castTargetFighting)
            .Num("cast_ms", o.everCast ? int64_t(getMSTimeDiff(o.issuedMs, o.firstCastMs)) : int64_t(-1))
            .Num("land_ms", o.firstLandedMs ? int64_t(getMSTimeDiff(o.issuedMs, o.firstLandedMs)) : int64_t(-1))
            .Num("land_vs_first_hit_ms",
                 o.firstLandedMs && fight ? int64_t(int32(o.firstLandedMs - st.fightStartTs)) : int64_t(-1000000))
            .Num("held_ms", o.heldTotalMs)
            .Num("casts", o.casts)
            .Num("lost", o.lostCount)
            .Str("lost_why", o.lostWhy)
            .Str("pack_victims_at_land", o.victimsLand)
            .Str("pack_victims_later", o.victimsLater)
            .Num("aoe_vetoes", o.aoeVetoes)
            .Str("end", ToString(o.end));
        // an order for the units that joined a fight: what kept the caster from casting
        if (o.extra)
            j.Num("approaches", o.approaches)
                .Num("approach_rejected", o.approachRejected)
                .Num("blocked_ms", o.blockedMsEnd)
                .Num("end_dist", o.lastDist)
                .Bool("end_los", o.lastLos)
                .Bool("end_moving", o.lastMoving);
        // who broke the hold the last time it was lost: only where it was lost (`unknown` when the core shows no attacker)
        if (o.lostCount)
            j.Str("lost_by", o.lostBy.who)
                .Str("lost_by_name", o.lostBy.name)
                .Str("lost_by_class", o.lostBy.cls)
                .Str("lost_by_role", o.lostBy.role)
                .Num("lost_by_spell", o.lostBy.spell);
        if (CcKindIsTrap(o.kind))
            j.Str("trap_end", o.trapEnd)
                .Bool("trap_spot", o.trapSpotOk)
                .Num("trap_spot_tried", o.spotCandidates)
                .Num("trap_not_clear", o.spotNotClear)
                .Num("trap_no_sight", o.spotNoSight)
                .Num("trap_no_path", o.spotNoPath)
                .Num("trap_lays", o.lays)
                .Num("trap_lay_ms", o.layMs ? int64_t(o.layMs) : int64_t(-1))
                .Bool("trap_late", o.laidLate)
                .Bool("trap_arrow", o.arrow)
                .Bool("trap_pre", o.pre)
                .Num("trap_ready_ms", o.preReadyMs ? int64_t(o.preReadyMs) : int64_t(-1))
                .Num("trap_dist_at_lay", o.distAtLay)
                .Num("trap_off_way", o.trapOffWay)
                .Num("shot_ms", o.shotMs ? int64_t(o.shotMs) : int64_t(-1))
                .Num("shot_dist", o.distAtShot)
                .Num("retargets", o.retargets)
                .Str("tripped_by", o.tripped);
        if (o.opener)
            j.Str("sap_end", o.sapEnd)
                .Num("sap_start_dist", o.startDist)
                .Num("sap_stealth_ms", o.stealthMs ? int64_t(o.stealthMs) : int64_t(-1))
                .Num("sap_cast_ms", o.castApproachMs ? int64_t(o.castApproachMs) : int64_t(-1))
                .Num("sap_discovered_yd", o.discoveredYd)
                .Str("sap_discovered_by", o.discoveredBy)
                .Str("sap_pull", ToString(st.pullState));
        DungeonLead::RecordEventV2(leaderAI, "cc_open", j.Done());
    }
}

namespace DungeonLead::CcOpen
{
    void Plan(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& units, Creature* pullTarget,
              char const* kind, std::string const& name, bool worldThread, bool inFight, std::vector<uint64> const* extraUnits)
    {
        Player* leader = leaderAI->GetBot();
        Group* group = leader->GetGroup();
        bool const heroic = leader->FindMap() && leader->FindMap()->IsHeroic();
        // a plan for the units that joined a fight (extraUnits) is made where CcExtras says so, whatever CcOpen covers; it adds to
        // what the party holds already and closes nothing
        bool const extraMode = extraUnits != nullptr && inFight;
        if (!group || !(CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcOpen, heroic) || (extraMode && sDungeonLeadConfig.dungeonLeadCcExtras)))
            return;
        bool const tooSmall = units.size() < kCcOpenMinPack;  // nothing to plan, but what the last pull left is closed
        uint64 const groupKey = group->GetGUID().GetRawValue();
        uint64 const leaderKey = leader->GetGUID().GetRawValue();
        uint32 const now = getMSTime();

        auto const queue = [&](DungeonLeadKernel::JsonLine line)
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            g_plans.push_back({leaderKey, line.Str("kind", kind).Str("name", name).Done()});
            if (g_plans.size() > 32)
                g_plans.erase(g_plans.begin());
            Sync();
        };

        // Nobody may be fighting: a marker that a druid's or a warlock's own trigger acts on must not go up while a
        // member still fights the last pack. (A plan made in a fight is made for the fight that is on.)
        for (GroupReference* ref = group->GetFirstMember(); !inFight && ref; ref = ref->next())
            if (Player* m = ref->GetSource())
                if (m->IsAlive() && m->FindMap() == leader->FindMap() && m->IsInCombat())
                {
                    if (!tooSmall)
                        queue(DungeonLeadKernel::JsonLine().Str("why", "busy"));
                    return;
                }

        // what the last pull left (it ended or lapsed) is closed with its record, its markers come down (a plan for the units that
        // joined a fight leaves the orders and markers that live)
        if (!extraMode)
        {
            std::vector<Order> finished;
            Undo undo;
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                if (!inFight && !tooSmall)
                    g_lastPlanMs[leaderKey] = now;  // a pull plan was made for a pack of three or more: the fight it leads to has one
                DropLocked(leaderKey, groupKey, false, now, true, finished, undo, /*keepOpener*/ true, false, name);
                for (Order const& o : finished)
                    g_finished.push_back(o);
                if (g_finished.size() > 64)
                    g_finished.erase(g_finished.begin(), g_finished.begin() + (g_finished.size() - 64));
                Sync();
            }
            if (!undo.markers.empty() || !undo.rti.empty())
                ApplyUndo(leader, group, undo);
        }
        if (tooSmall)
            return;

        PackView view = ViewPack(leader, st, units, pullTarget, inFight);
        std::vector<CcCandidate>& candidates = view.candidates;
        std::vector<Creature*>& byId = view.byId;
        std::vector<uint64>& packGuids = view.guids;
        bool const useTable = view.useTable;
        DungeonThreat::Plan const* packPlan = view.plan;
        uint32 reservedHolds = 0;
        if (extraMode)
        {
            // only the units that joined may be held, the summoners among them first (the threat table's flag, read whether the
            // table is used for the plan or not); what is held already counts toward the holds the party can spare
            for (size_t i = 0; i < candidates.size(); ++i)
            {
                bool const joined = std::find(extraUnits->begin(), extraUnits->end(), byId[i]->GetGUID().GetRawValue()) != extraUnits->end();
                candidates[i].excluded = !joined;
                if (joined)
                    if (DungeonThreat::Row const* row = DungeonThreatMgr::instance().FindMode(byId[i]->GetEntry(), heroic))
                        candidates[i].summoner = DungeonThreat::HasFlag(*row, DungeonThreat::Summons);
                if (candidates[i].controlled)
                    ++reservedHolds;
            }
        }

        // what the group needs (AiPlayerbot.DungeonLead.CcNeed): a group that needs no hold gets no plan, no player's marker and
        // no opening; the record says so
        // (the units that join a fight are no part of the pull's need: the plan for them holds what the members that are free can)
        uint32 const need = extraMode ? kCcNoCap
                                      : CcNeedHolds(CcNeedOf(candidates, packPlan, CcNeedCovers(sDungeonLeadConfig.dungeonLeadCcNeed, heroic)));
        if (need == 0)
        {
            queue(DungeonLeadKernel::JsonLine()
                      .Str("src", packPlan ? "table" : "rule")
                      .Str("pack_plan", packPlan ? "yes" : "no")
                      .Str("why", ToString(CcPlanWhy::NoNeed))
                      .Num("pack", uint32(candidates.size()))
                      .Num("need", need));
            return;
        }

        // the units that may be held, the one that matters most first
        std::vector<CcCandidate const*> const byPriority = CcOrdered(candidates);
        bool const tableFallback = CcTableFallback(candidates);
        std::vector<uint32> holdable;
        for (CcCandidate const* h : byPriority)
            holdable.push_back(h->id);

        std::vector<Player*> members;
        std::vector<CcOffer> offers;
        std::vector<Player*> players;
        std::vector<std::pair<std::string, CcRefusal>> refused;
        BuildOffers(leader, group, view, heroic, tableFallback, holdable, 0, inFight, members, offers, players, refused, extraMode);

        // markers up on a living unit that is not ours stay: their icons are not used
        std::vector<int> usedIcons;
        for (int i = 0; i < 8; ++i)
        {
            Unit* current = leaderAI->GetUnit(group->GetTargetIcon(i));
            if (current && current->IsAlive())
                usedIcons.push_back(i);
        }

        // A real player of a class that holds gets that kind's marker on the unit that matters most to hold, with a
        // bot of the same class as its backup when there is one.
        struct PlayerSlot
        {
            Player* player = nullptr;
            Player* backup = nullptr;
            uint32 unit = 0;
            uint32 kind = 0;
            int icon = -1;
        };
        std::vector<PlayerSlot> slots;
        for (Player* p : players)
        {
            uint32 pk;
            if (extraMode)
                break;  // a real player's marker is made with the pull's plan
            if (!CcOpenKindForClass(p->getClass(), pk) || CcKindIsOpening(pk) || CcKindIsTrap(pk))
                continue;
            PlayerSlot best;
            for (CcCandidate const* cand : byPriority)
            {
                bool taken = false;
                for (PlayerSlot const& s : slots)
                    taken = taken || s.unit == cand->id;
                Creature* unit = byId[cand->id - 1];
                if (taken || !ThreatKindAllowed(cand->threat, pk) || !CcKindHitsType(pk, unit->GetCreatureTemplate() ? unit->GetCreatureTemplate()->type : 0) ||
                    !PlayerCanHold(p, unit, pk))
                    continue;
                Player* backup = nullptr;
                for (CcOffer const& o : offers)
                    if (o.unit == cand->id && o.kind == pk && members[o.caster]->getClass() == p->getClass())
                    {
                        backup = members[o.caster];
                        break;
                    }
                if (!best.unit || (backup && !best.backup))
                    best = {p, backup, cand->id, pk, -1};
                if (backup)
                    break;
            }
            if (!best.unit)
                continue;
            best.icon = CcIconFor(sDungeonLeadConfig.dungeonLeadCcMarkers, pk, usedIcons);
            if (best.icon < 0)
                continue;
            usedIcons.push_back(best.icon);
            slots.push_back(best);
        }
        // the bots that stand by for a player, and the units that player holds, are out of the plan
        // what is ordered before the pull already (a trap) holds its unit and keeps its hunter
        std::vector<uint64> preTargets, preCasters;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (auto const& [casterKey, o] : g_orders)
                if (o.group == groupKey && o.pre && !o.done)
                {
                    preTargets.push_back(o.target);
                    preCasters.push_back(o.caster);
                }
        }
        std::vector<CcOffer> pool;
        for (CcOffer const& o : offers)
        {
            bool out = std::find(preTargets.begin(), preTargets.end(), byId[o.unit - 1]->GetGUID().GetRawValue()) != preTargets.end() ||
                       std::find(preCasters.begin(), preCasters.end(), members[o.caster]->GetGUID().GetRawValue()) != preCasters.end();
            for (PlayerSlot const& s : slots)
                out = out || o.unit == s.unit || members[o.caster] == s.backup;
            if (!out)
                pool.push_back(o);
        }

        // a unit that the opening Sap holds is one of the held already
        uint32 openerHeld = 0;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (auto const& [casterKey, o] : g_orders)
                if (o.group == groupKey && o.opener)
                    for (size_t i = 0; i < byId.size(); ++i)
                        openerHeld += byId[i]->GetGUID().GetRawValue() == o.target && candidates[i].controlled;
        }
        CcPlan const plan = PlanCcOrders(candidates, pool, uint32(candidates.size()), sDungeonLeadConfig.dungeonLeadCcMarkers,
                                         uint32(slots.size()) + openerHeld + uint32(preTargets.size()) + reservedHolds, usedIcons, need);

        if (extraMode)
        {
            for (Player* m : members)
                if (m->getClass() == CLASS_DRUID)
                {
                    RootStat::Add(RootStat::PlansWithDruid);
                    break;
                }
            for (CcAssignment const& a : plan.orders)
                if (a.kind == uint32(CcKind::Roots) && !a.backup)
                    RootStat::Add(RootStat::Ordered);
        }

        std::string planned;
        std::vector<Order> built;
        auto const base = [&](Player* caster, Creature* unit, uint32 kindOf, int icon)
        {
            Order o;
            o.group = groupKey;
            o.leader = leaderKey;
            o.caster = caster->GetGUID().GetRawValue();
            o.target = unit->GetGUID().GetRawValue();
            o.kind = kindOf;
            o.icon = icon;
            o.casterName = caster->GetName();
            o.casterClass = ClassName(caster);
            o.targetName = unit->GetName();
            o.targetEntry = unit->GetEntry();
            o.rowKind = kind;
            o.rowName = name;
            o.table = false;
            o.packSize = uint32(candidates.size());
            o.pack = packGuids;
            o.issuedMs = o.stepStartMs = now;
            o.inFight = inFight;
            o.extra = extraMode;
            o.pullSeen = inFight;
            return o;
        };
        for (CcAssignment const& a : plan.orders)
        {
            Order o = base(members[a.caster], byId[a.unit - 1], a.kind, a.icon);
            o.table = a.table;
            o.prio = a.prio;
            o.backup = o.standby = a.backup;
            if (a.backup)
                for (Order const& first : built)
                    if (first.target == o.target && !first.backup)
                        o.primary = first.caster;
            planned += (planned.empty() ? "" : ";") + std::string(a.backup ? "backup:" : "") + o.casterClass + ":" + o.casterName +
                       ":" + CcKindSpell(a.kind) + ">" + o.targetName + "@" + IconName(a.icon) + "[" + SourceTag(o.table, o.prio) + "]";
            built.push_back(o);
        }
        // a trap that is ordered before the pull has a backup too: a free member that can hold its unit with another kind
        std::vector<Order> preBackups;
        {
            std::vector<Order> pres;
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                for (auto const& [casterKey, o] : g_orders)
                    if (o.group == groupKey && o.pre && !o.done && !o.standby)
                        pres.push_back(o);
            }
            std::vector<uint64> usedCasters = preCasters;
            for (Order const& b : built)
                usedCasters.push_back(b.caster);
            for (Order const& pre : pres)
            {
                uint32 unitId = 0;
                for (size_t i = 0; i < byId.size(); ++i)
                    if (byId[i]->GetGUID().GetRawValue() == pre.target)
                        unitId = uint32(i + 1);
                if (!unitId)
                    continue;
                for (CcOffer const& of : offers)
                    if (of.unit == unitId && !CcKindIsTrap(of.kind) && ThreatKindAllowed(candidates[unitId - 1].threat, of.kind) &&
                        std::find(usedCasters.begin(), usedCasters.end(), members[of.caster]->GetGUID().GetRawValue()) == usedCasters.end())
                    {
                        Order b = base(members[of.caster], byId[unitId - 1], of.kind, pre.icon);
                        b.table = pre.table;
                        b.prio = pre.prio;
                        b.backup = b.standby = true;
                        b.primary = pre.caster;
                        planned += (planned.empty() ? "" : ";") + std::string("backup:") + b.casterClass + ":" + b.casterName + ":" +
                                   CcKindSpell(of.kind) + ">" + b.targetName + "@" + IconName(b.icon) + "[" + SourceTag(b.table, b.prio) + "]";
                        usedCasters.push_back(b.caster);
                        preBackups.push_back(b);
                        break;
                    }
            }
        }
        std::vector<Marker> markers;
        for (Order const& o : built)
        {
            bool have = false;
            for (Marker const& m : markers)
                have = have || m.target == o.target;
            if (!have)
                markers.push_back({groupKey, leaderKey, o.icon, o.target, now, false, false, false});
        }
        for (PlayerSlot const& s : slots)
        {
            Creature* unit = byId[s.unit - 1];
            CcCandidate const& slotUnit = candidates[s.unit - 1];
            planned += (planned.empty() ? "" : ";") + std::string("player:") + s.player->GetName() + ":" + CcKindSpell(s.kind) + ">" +
                       unit->GetName() + "@" + IconName(s.icon) + "[" + SourceTag(slotUnit.threat.known, slotUnit.threat.prio) + "]";
            markers.push_back({groupKey, leaderKey, s.icon, unit->GetGUID().GetRawValue(), now, false, true, s.backup != nullptr});
            if (s.backup)
            {
                Order o = base(s.backup, unit, s.kind, s.icon);
                o.table = slotUnit.threat.known;
                o.prio = slotUnit.threat.prio;
                o.backup = o.standby = o.playerSlot = true;
                planned += ",backup:" + o.casterName;
                built.push_back(o);
            }
        }

        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (Order const& o : built)
                g_orders[o.caster] = o;
            for (Order const& o : preBackups)
                g_orders[o.caster] = o;
            for (Marker const& m : markers)
                g_markers.push_back(m);
            Sync();
        }
        DungeonLead::CcHold::Arm(groupKey);
        // the casters' own markers (primaries only: a backup's is set when it is called)
        for (Order const& o : built)
            if (!o.standby)
                if (Player* caster = ObjectAccessor::GetPlayer(*leader, ObjectGuid(o.caster)))
                    if (PlayerbotAI* ai = GET_PLAYERBOT_AI(caster))
                        if (!CcKindIsTrap(o.kind))  // the stock trap action would lay a second trap at the hunter's feet
                            SetRti(ai, caster, leaderKey, o.icon);
        if (worldThread)
            PlaceMarkers(leaderAI, leader, group, groupKey, st);

        // Whether the Sap of a rogue of the party could open this pack (the best unit that is worth holding, and why not):
        // judged and recorded, nothing is cast
        std::string sap;
        if (!inFight && CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcSap, heroic))
            for (Player* m : members)
            {
                if (m->getClass() != CLASS_ROGUE)
                    continue;
                std::string why = "no_unit";
                std::string unitName;
                for (CcCandidate const* cand : byPriority)
                {
                    if (!ThreatKindAllowed(cand->threat, uint32_t(CcKind::Sap)))
                        continue;
                    Creature* unit = byId[cand->id - 1];
                    SapVerdict const v = JudgeSap(SapFactsOf(m, unit));
                    if (v == SapVerdict::Possible)
                    {
                        why = ToString(v);
                        unitName = unit->GetName();
                        break;
                    }
                    if (why == "no_unit")
                        why = ToString(v);
                }
                sap += (sap.empty() ? "" : ";") + m->GetName() + ":" + why + (unitName.empty() ? "" : ">" + unitName);
            }
        bool const anyTable = std::any_of(built.begin(), built.end(), [](Order const& o) { return o.table; }) ||
                              std::any_of(slots.begin(), slots.end(), [&](PlayerSlot const& s) { return candidates[s.unit - 1].threat.known; });
        queue(DungeonLeadKernel::JsonLine()
                  .Str("sap", sap)
                  .Str("src", anyTable ? "table" : "rule")
                  .Num("table_units", uint32(std::count_if(candidates.begin(), candidates.end(),
                                                           [](CcCandidate const& c) { return c.threat.known; })))
                  .Str("pack_plan", packPlan ? "yes" : "no")
                  .Str("why", ToString(plan.why))
                  .Num("pack", uint32(candidates.size()))
                  .Num("need", need == kCcNoCap ? int64_t(-1) : int64_t(need))
                  .Num("eligible", uint32(holdable.size()))
                  .Num("bots", uint32(members.size()))
                  .Num("players", uint32(players.size()))
                  .Raw("refused", RefusedJson(refused))
                  .Num("orders", uint32(built.size()))
                  .Num("markers", uint32(markers.size()))
                  .Str("planned", planned));
    }

    // The facts of the fight that need none of its units. `covered` is false where CcInFight (with CcOpen) does not cover the
    // dungeon or no fight has been seen.
    static CcInFightFacts InFightFactsOf(Player* leader, DungeonLeadState const& st)
    {
        CcInFightFacts f;
        Group* group = leader->GetGroup();
        bool const heroic = leader->FindMap() && leader->FindMap()->IsHeroic();
        f.covered = group && st.fightStartTs && CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcInFight, heroic) &&
                    CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcOpen, heroic);
        if (!f.covered)
            return f;
        uint64 const leaderKey = leader->GetGUID().GetRawValue();
        f.fightAgeMs = getMSTimeDiff(st.fightStartTs, getMSTime());
        uint32 planMs = 0;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const tried = g_inFightTried.find(leaderKey);
            f.tried = tried != g_inFightTried.end() && tried->second == st.fightStartTs;
            auto const last = g_lastPlanMs.find(leaderKey);
            planMs = last != g_lastPlanMs.end() ? last->second : 0;
        }
        f.planExists = CcPlanCoversFight(planMs, st.fightStartTs) || GroupActive(group->GetGUID().GetRawValue());
        return f;
    }

    bool InFightPending(PlayerbotAI* leaderAI, DungeonLeadState const& st)
    {
        CcInFightFacts f = InFightFactsOf(leaderAI->GetBot(), st);
        f.bossAmong = !st.fightBosses.empty();
        return f.covered && CcInFightPending(f);
    }

    void PlanInFight(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& attackers)
    {
        Player* leader = leaderAI->GetBot();
        Group* group = leader->GetGroup();
        CcInFightFacts f = InFightFactsOf(leader, st);
        if (!f.covered || attackers.empty())
            return;  // cheap: nothing is looked at where the setting is off
        if (f.tried || f.fightAgeMs > kCcInFightWindowMs)
            return;  // cheap: the fight was planned for, or the window is over (DecideCcInFight says the same)
        uint64 const leaderKey = leader->GetGUID().GetRawValue();

        // the fight's units: the creatures that attack the party and, around the one nearest the leader, the creatures that
        // fight too (the ones that run in; a unit that is not in combat is no part of a fight and is never held)
        std::vector<Creature*> units;
        auto const add = [&units](Creature* c)
        {
            if (c && c->IsAlive() && !c->IsPet() && !c->IsTotem() && !c->IsTrigger() && std::find(units.begin(), units.end(), c) == units.end())
                units.push_back(c);
        };
        Creature* nearestUnit = nullptr;
        for (Creature* c : attackers)
        {
            add(c);
            f.bossAmong = f.bossAmong || c->IsDungeonBoss();
            if (c->IsAlive() && (!nearestUnit || leader->GetExactDist(c) < leader->GetExactDist(nearestUnit)))
                nearestUnit = c;
        }
        f.units = uint32(units.size());
        CcInFightVerdict verdict = DecideCcInFight(f);
        if (verdict == CcInFightVerdict::SmallPack && nearestUnit)
        {
            std::list<Unit*> around;
            Acore::AnyUnfriendlyUnitInObjectRangeCheck check(nearestUnit, leader, DungeonPacks::kMemberRadius);
            Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(nearestUnit, around, check);
            Cell::VisitObjects(nearestUnit, searcher, DungeonPacks::kMemberRadius);
            for (Unit* u : around)
                if (Creature* c = u->ToCreature(); c && c->IsInCombat() && units.size() < 16)
                {
                    add(c);
                    f.bossAmong = f.bossAmong || c->IsDungeonBoss();
                }
            f.units = uint32(units.size());
            verdict = DecideCcInFight(f);
        }
        if (verdict != CcInFightVerdict::Plan)
            return;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            g_inFightTried[leaderKey] = st.fightStartTs;
        }
        Unit* victim = leader->GetVictim();
        Plan(leaderAI, st, units, victim ? victim->ToCreature() : nullptr, "fight", nearestUnit ? nearestUnit->GetName() : std::string("?"),
             /*worldThread*/ true, /*inFight*/ true);
    }

    void PlanExtras(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& attackers)
    {
        if (!sDungeonLeadConfig.dungeonLeadCcExtras || attackers.empty() || !st.fightStartTs)
            return;  // cheap: nothing is looked at where the setting is off
        Player* leader = leaderAI->GetBot();
        Group* group = leader->GetGroup();
        if (!group)
            return;
        uint64 const leaderKey = leader->GetGUID().GetRawValue();

        // the fight's units now; what was looked at of the fight before is kept, so that a unit is judged once
        std::vector<Creature*> units;
        for (Creature* c : attackers)
            if (c && c->IsAlive() && !c->IsPet() && !c->IsTotem() && !c->IsTrigger() && std::find(units.begin(), units.end(), c) == units.end())
                units.push_back(c);
        std::vector<uint64> seenBefore;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            ExtraTrack& track = g_extraTrack[leaderKey];
            if (track.fightStart != st.fightStartTs)
            {
                track = ExtraTrack();
                track.fightStart = st.fightStartTs;
            }
            seenBefore = track.seen;
            if (g_extraTrack.size() > 64)
                g_extraTrack.clear();
        }

        // Whether a unit belongs to the pulled pack is the extra pack tracker's verdict (the chain of home positions that starts at
        // the unit that opened the fight): a pack whose units begin to attack a second or two apart is one pack, whether or not a
        // plan was made for the pull. A unit the tracker has no verdict on is not an extra.
        CcExtrasFacts f;
        f.covered = true;
        f.units = uint32(units.size());
        std::vector<uint64> extras;
        for (Creature* c : units)
        {
            CreatureTemplate const* ct = c->GetCreatureTemplate();
            bool const boss = c->IsDungeonBoss() || (ct && ct->rank == CREATURE_ELITE_WORLDBOSS);
            f.bossAmong = f.bossAmong || boss;
            uint64 const guid = c->GetGUID().GetRawValue();
            CcExtraFacts e;
            e.alive = c->IsAlive();
            e.inCombat = c->IsInCombat();
            e.summoned = c->IsSummon();
            e.boss = boss;
            e.hit = CcUnitHit(c->GetHealth(), c->GetMaxHealth());
            e.seenBefore = std::find(seenBefore.begin(), seenBefore.end(), guid) != seenBefore.end();
            DungeonExtraPack::Role role = DungeonExtraPack::Role::OwnPack;
            e.ownPack = !st.extraPack.IsOpen() || !st.extraPack.RoleOf(guid, role) || role != DungeonExtraPack::Role::Extra;
            if (CcExtraEligible(e))
                extras.push_back(guid);
        }
        f.extras = uint32(extras.size());
        if (DecideCcExtras(f) != CcExtrasVerdict::Plan)
            return;  // (a unit that was not planned for is looked at again at the next pass)
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            ExtraTrack& track = g_extraTrack[leaderKey];
            for (uint64 g : extras)
                track.seen.push_back(g);
            if (track.seen.size() > 64)
                track.seen.erase(track.seen.begin(), track.seen.begin() + (track.seen.size() - 64));
        }
        Creature* nearestExtra = nullptr;
        for (Creature* c : units)
            if (std::find(extras.begin(), extras.end(), c->GetGUID().GetRawValue()) != extras.end() &&
                (!nearestExtra || leader->GetExactDist(c) < leader->GetExactDist(nearestExtra)))
                nearestExtra = c;
        Unit* victim = leader->GetVictim();
        Plan(leaderAI, st, units, victim ? victim->ToCreature() : nullptr, "extra", nearestExtra ? nearestExtra->GetName() : std::string("?"),
             /*worldThread*/ true, /*inFight*/ true, &extras);
    }

    void TryOpener(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& units, Creature* pullTarget,
                   char const* kind, std::string const& name, bool patrolNear)
    {
        Player* leader = leaderAI->GetBot();
        Group* group = leader->GetGroup();
        bool const heroic = leader->FindMap() && leader->FindMap()->IsHeroic();
        bool const sapOn = group && CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcSapOpen, heroic);
        // the trap of a hunter is ordered before the pull too (the plan's own trap is the late exception)
        bool const trapOn = group && CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcTrap, heroic) &&
                            CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcOpen, heroic);
        if (!sapOn && !trapOn)
            return;
        uint64 const groupKey = group->GetGUID().GetRawValue();
        uint64 const leaderKey = leader->GetGUID().GetRawValue();
        uint32 const now = getMSTime();

        // the rogues of the party that could (a bot that is not the tank, with Sap and Stealth), and its hunters
        std::vector<Player*> rogues;
        std::vector<Player*> hunters;
        bool anyFight = false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsAlive() || m->FindMap() != leader->FindMap())
                continue;
            anyFight = anyFight || m->IsInCombat();
            if (trapOn && m != leader && m->getClass() == CLASS_HUNTER && DungeonLead::IsBotActor(m) && !PlayerbotAI::IsTank(m))
                hunters.push_back(m);
            if (sapOn && m != leader && m->getClass() == CLASS_ROGUE && DungeonLead::IsBotActor(m) && !PlayerbotAI::IsTank(m))
                if (PlayerbotAI* ai = GET_PLAYERBOT_AI(m); ai && ai->GetAiObjectContext() &&
                                                           ai->GetAiObjectContext()->GetValue<uint32>("spell id", "stealth")->Get())
                    rogues.push_back(m);
        }
        // the leftovers of the last pull (and of an earlier stay in Marking) are closed first, as the plan does, also when no rogue
        // is left to open again: the pull's wait then has no order of an earlier stay to hold it
        // A Sap that has landed and a trap order that lives stand for this pull: they stay, and no other is ordered in
        // their place (a second Sap would end the first one).
        bool sapStands = false;
        bool trapStands = false;
        {
            std::vector<Order> finished;
            Undo undo;
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                for (auto const& [casterKey, o] : g_orders)
                    if (o.group == groupKey && !o.done && o.rowName == name)
                    {
                        sapStands = sapStands || (o.opener && o.landed);
                        trapStands = trapStands || o.pre;
                    }
                DropLocked(leaderKey, groupKey, false, now, true, finished, undo, false, /*keepStanding*/ true, name);
                for (Order const& o : finished)
                    g_finished.push_back(o);
                if (g_finished.size() > 64)
                    g_finished.erase(g_finished.begin(), g_finished.begin() + (g_finished.size() - 64));
                Sync();
            }
            if (!undo.markers.empty() || !undo.rti.empty())
                ApplyUndo(leader, group, undo);
        }

        if (sapStands)
            rogues.clear();
        if (trapStands)
            hunters.clear();
        if (rogues.empty() && hunters.empty())
            return;  // nothing to say: no rogue, no hunter, no opening (the plan record judges the Sap of a rogue of the party)

        PackView view = ViewPack(leader, st, units, pullTarget);
        for (CcCandidate const& c : view.candidates)
            anyFight = anyFight || c.fighting;
        // a group that needs no hold gets no opening either (AiPlayerbot.DungeonLead.CcNeed); the plan's record says why
        uint32 const need = CcNeedHolds(CcNeedOf(view.candidates, view.plan, CcNeedCovers(sDungeonLeadConfig.dungeonLeadCcNeed, heroic)));
        if (need == 0)
            return;
        // the units that may be held, the one that matters most first (the table's order when it decides), and for a Sap only
        // those the table allows that kind for
        std::vector<uint32> byPriority;
        for (CcCandidate const* c : CcOrdered(view.candidates))
            if (ThreatKindAllowed(c->threat, uint32_t(CcKind::Sap)))
                byPriority.push_back(c->id);
        std::vector<Unit*> strangers;
        for (ObjectGuid const& guid : leaderAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets no los")->Get())
        {
            Unit* u = leaderAI->GetUnit(guid);
            if (u && u->IsAlive() && !u->IsPlayer() && !u->IsInCombat() &&
                std::find(view.guids.begin(), view.guids.end(), guid.GetRawValue()) == view.guids.end())
                strangers.push_back(u);
        }
        std::vector<std::pair<float, float>> strangerPoints;
        for (Unit* u : strangers)
            strangerPoints.push_back({u->GetPositionX(), u->GetPositionY()});

        // Sap: the unit it is ordered for (the id in the pack view), or 0
        auto const trySap = [&]() -> uint32
        {
            SapOpen best = SapOpen::Go;  // the furthest check that turned a rogue and unit down (they are in the order of the checks)
            Player* pickedRogue = nullptr;
            Creature* pickedUnit = nullptr;
            ThreatInfo pickedThreat;
            float pickedDist = -1.0f;
            for (Player* rogue : rogues)
            {
                for (uint32 id : byPriority)
                {
                    Creature* unit = view.byId[id - 1];
                    SapOpenFacts f;
                    f.covered = !!pullTarget && std::string(kind) == "row";
                    f.packSize = uint32(view.candidates.size());
                    f.anyFight = anyFight;
                    f.patrolNear = patrolNear;
                    f.rogue = true;
                    f.unit = true;
                    f.verdict = JudgeSap(SapFactsOf(rogue, unit));
                    std::vector<std::pair<float, float>> others;
                    for (Creature* o : view.byId)
                        if (o != unit)
                            others.push_back({o->GetPositionX(), o->GetPositionY()});
                    SapSpot const back = SapBackSpot(unit->GetPositionX(), unit->GetPositionY(), unit->GetOrientation());
                    f.way = JudgeSapWay(rogue->GetPositionX(), rogue->GetPositionY(), back, others, strangerPoints);
                    f.unitMoves = unit->isMoving() || unit->GetMotionMaster()->GetCurrentMovementGeneratorType() == WAYPOINT_MOTION_TYPE;
                    SapOpen const v = DecideSapOpen(f);
                    if (v == SapOpen::Go)
                    {
                        pickedRogue = rogue;
                        pickedUnit = unit;
                        pickedThreat = view.candidates[id - 1].threat;
                        pickedDist = rogue->GetExactDist2d(unit);
                        break;
                    }
                    best = std::max(best, v);
                }
                if (pickedRogue)
                    break;
            }
            if (!pickedRogue && best == SapOpen::Go)
            {
                // no unit that may be held: the checks that do not name a unit tell first (a small pack, a fight, a patrol)
                SapOpenFacts f;
                f.covered = !!pullTarget && std::string(kind) == "row";
                f.packSize = uint32(view.candidates.size());
                f.anyFight = anyFight;
                f.patrolNear = patrolNear;
                f.rogue = true;
                f.unit = false;
                best = DecideSapOpen(f);
            }

            DungeonLeadKernel::JsonLine line;
            line.Str("kind", kind).Str("name", name).Num("pack", uint32(view.candidates.size())).Bool("tried", pickedRogue != nullptr)
                .Str("why", pickedRogue ? "go" : ToString(best));
            if (!pickedRogue)
            {
                DungeonLead::RecordEventV2(leaderAI, "sap_open", line.Done());
                return 0;
            }

            // the order, and the star on the unit (the rogue's own "rti cc" is not set: the stock Sap action would walk it in)
            std::vector<int> usedIcons;
            for (int i = 0; i < 8; ++i)
            {
                Unit* current = leaderAI->GetUnit(group->GetTargetIcon(i));
                if (current && current->IsAlive())
                    usedIcons.push_back(i);
            }
            int const icon = CcIconFor(sDungeonLeadConfig.dungeonLeadCcMarkers, uint32_t(CcKind::Sap), usedIcons);
            if (icon < 0)
            {
                DungeonLead::RecordEventV2(leaderAI, "sap_open", line.Str("note", "no_icon").Done());
                return 0;
            }
            Order o;
            o.group = groupKey;
            o.leader = leaderKey;
            o.caster = pickedRogue->GetGUID().GetRawValue();
            o.target = pickedUnit->GetGUID().GetRawValue();
            o.kind = uint32_t(CcKind::Sap);
            o.icon = icon;
            o.casterName = pickedRogue->GetName();
            o.casterClass = ClassName(pickedRogue);
            o.targetName = pickedUnit->GetName();
            o.targetEntry = pickedUnit->GetEntry();
            o.rowKind = kind;
            o.rowName = name;
            o.packSize = uint32(view.candidates.size());
            o.pack = view.guids;
            o.issuedMs = o.stepStartMs = now;
            o.opener = true;
            o.table = pickedThreat.known;
            o.prio = pickedThreat.prio;
            o.openX = pickedUnit->GetPositionX();
            o.openY = pickedUnit->GetPositionY();
            o.startDist = pickedDist;
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                g_orders[o.caster] = o;
                g_markers.push_back({groupKey, leaderKey, icon, o.target, now, false, false, false});
                Sync();
            }
            PlaceMarkers(leaderAI, leader, group, groupKey, st);
            DungeonLead::RecordEventV2(leaderAI, "sap_open",
                                       line.Str("rogue", o.casterName).Str("unit", o.targetName).Num("entry", o.targetEntry)
                                           .Num("dist", pickedDist).Done());
    
            for (size_t i = 0; i < view.byId.size(); ++i)
                if (view.byId[i] == pickedUnit)
                    return uint32(i + 1);
            return 0;
        };

        uint32 const sapUnit = rogues.empty() ? 0 : trySap();

        // The trap: the plan's own choice of offers, with the unit of the Sap left out; what the plan gives the trap (a unit
        // no other kind is offered for, or a second unit) is ordered now, and the pull waits for it.
        if (!hunters.empty() && !anyFight && !patrolNear && pullTarget && std::string(kind) == "row" &&
            view.candidates.size() >= kCcOpenMinPack)
        {
            std::vector<uint32> holdable;
            for (CcCandidate const* h : CcOrdered(view.candidates))
                holdable.push_back(h->id);
            std::vector<Player*> members;
            std::vector<CcOffer> offers;
            std::vector<Player*> players;
            std::vector<std::pair<std::string, CcRefusal>> refused;  // only the pull plan's record tells why
            BuildOffers(leader, group, view, heroic, CcTableFallback(view.candidates), holdable, sapUnit, false, members, offers, players,
                        refused);
            std::vector<int> usedIcons;
            for (int i = 0; i < 8; ++i)
            {
                Unit* current = leaderAI->GetUnit(group->GetTargetIcon(i));
                if (current && current->IsAlive())
                    usedIcons.push_back(i);
            }
            {
                std::lock_guard<std::mutex> lock(g_mtx);  // the icon of an order that is not placed yet is taken as well
                for (auto const& [casterKey, o] : g_orders)
                    if (o.group == groupKey && !o.done && o.icon >= 0 &&
                        std::find(usedIcons.begin(), usedIcons.end(), o.icon) == usedIcons.end())
                        usedIcons.push_back(o.icon);
            }
            CcPlan const plan = PlanCcOrders(view.candidates, offers, uint32(view.candidates.size()), sDungeonLeadConfig.dungeonLeadCcMarkers,
                                             sapUnit ? 1u : 0u, usedIcons, need);
            for (CcAssignment const& a : plan.orders)
            {
                if (a.backup || !CcKindIsTrap(a.kind) || a.caster >= members.size() || members[a.caster]->getClass() != CLASS_HUNTER)
                    continue;
                Player* hunter = members[a.caster];
                Creature* unit = view.byId[a.unit - 1];
                Order o;
                o.group = groupKey;
                o.leader = leaderKey;
                o.caster = hunter->GetGUID().GetRawValue();
                o.target = unit->GetGUID().GetRawValue();
                o.kind = a.kind;
                o.icon = a.icon;
                o.casterName = hunter->GetName();
                o.casterClass = ClassName(hunter);
                o.targetName = unit->GetName();
                o.targetEntry = unit->GetEntry();
                o.rowKind = kind;
                o.rowName = name;
                o.table = a.table;
                o.prio = a.prio;
                o.packSize = uint32(view.candidates.size());
                o.pack = view.guids;
                o.issuedMs = o.stepStartMs = now;
                o.pre = true;
                {
                    std::lock_guard<std::mutex> lock(g_mtx);
                    g_orders[o.caster] = o;
                    g_markers.push_back({groupKey, leaderKey, a.icon, o.target, now, false, false, false});
                    Sync();
                }
                PlaceMarkers(leaderAI, leader, group, groupKey, st);
                DungeonLead::RecordEventV2(leaderAI, "trap_open",
                                           DungeonLeadKernel::JsonLine().Str("kind", kind).Str("name", name)
                                               .Num("pack", uint32(view.candidates.size())).Str("hunter", o.casterName)
                                               .Str("unit", o.targetName).Num("entry", o.targetEntry).Done());
            }
        }
    }

    bool OpenerLive(uint64_t groupKey)
    {
        if (!g_count.load())
            return false;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [casterKey, o] : g_orders)
        {
            // a Sap that is on its way, or a trap that is not down yet with its hunter behind it
            if (o.group == groupKey && o.opener && !o.done && !o.landed && !o.firstLandedMs)
                return true;
            if (o.group == groupKey && o.pre && !o.done && !o.preReady)
                return true;
        }
        return false;
    }

    void OpenerCasters(uint64_t groupKey, std::vector<uint64_t>& out)
    {
        if (!g_count.load())
            return;
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [casterKey, o] : g_orders)
        {
            if (o.group != groupKey)
                continue;
            if (o.opener && (!o.done || (o.firstLandedMs && getMSTimeDiff(o.landedMs, now) < kSapHeldWindowMs)) && (!o.done || o.landed))
                out.push_back(o.caster);
            else if (o.pre && !o.done)
                out.push_back(o.caster);  // the hunter stands far off the party by design until the pull is taken
        }
    }

    void Pass(PlayerbotAI* leaderAI)
    {
        if (!g_count.load())
            return;
        Player* leader = leaderAI->GetBot();
        Group* group = leader->GetGroup();
        uint64 const leaderKey = leader->GetGUID().GetRawValue();
        uint64 const groupKey = group ? group->GetGUID().GetRawValue() : 0;
        DungeonLeadState const& st = sDungeonRouteMgr.State(leader->GetGUID());
        uint32 const now = getMSTime();
        bool const heroic = leader->FindMap() && leader->FindMap()->IsHeroic();
        if (!group || !(CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcOpen, heroic) || sDungeonLeadConfig.dungeonLeadCcExtras))
        {
            // the setting does not cover this map (any more) or the group is gone: nothing of ours stays
            DungeonLead::CcOpen::Forget(leaderKey);
            return;
        }
        PlaceMarkers(leaderAI, leader, group, groupKey, st);

        // The marker of a trap's order follows the unit that the trap caught.
        {
            std::vector<Marker> moved;
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                for (auto const& [casterKey, o] : g_orders)
                    if (o.leader == leaderKey && !o.done && CcKindIsTrap(o.kind) && o.retargets)
                        for (Marker& m : g_markers)
                            if (m.group == o.group && m.icon == o.icon && m.placed && !m.playerSlot && m.target != o.target)
                            {
                                m.target = o.target;
                                moved.push_back(m);
                            }
            }
            for (Marker const& m : moved)
                group->SetTargetIcon(m.icon, leader->GetGUID(), ObjectGuid(m.target));
        }

        std::vector<Order> finished;
        std::vector<std::string> plans;
        Undo undo;
        bool const fightOn = leader->IsInCombat();
        // only held units are left: a player's marker comes down (looked at before the lock: the hold registry asks for it)
        bool const onlyHeld = fightOn && DungeonLead::CcHold::OnlyHeldLeft(leaderAI);
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (auto it = g_plans.begin(); it != g_plans.end();)
                if (it->first == leaderKey)
                {
                    plans.push_back(it->second);
                    it = g_plans.erase(it);
                }
                else
                    ++it;
            for (auto it = g_finished.begin(); it != g_finished.end();)
                if (it->leader == leaderKey)
                {
                    finished.push_back(*it);
                    it = g_finished.erase(it);
                }
                else
                    ++it;
            for (auto& [casterKey, o] : g_orders)
            {
                if (o.leader != leaderKey)
                    continue;
                if (!o.done)
                {
                    uint32 const age = getMSTimeDiff(o.issuedMs, now);
                    Player* caster = ObjectAccessor::GetPlayer(*leader, ObjectGuid(casterKey));
                    if (age >= kCcOrderLifeMs)
                        Finish(o, CcStep::EndTimeout, now);
                    else if (CcIdleOrderEnds(fightOn, age,
                                             o.opener && o.firstLandedMs ? std::max<uint32>(1, getMSTimeDiff(o.firstLandedMs, now))
                                             : o.pre && o.preReady      ? std::max<uint32>(1, getMSTimeDiff(o.preReadyStampMs, now))
                                                                        : 0,
                                             o.opener ? (o.nominalMs ? o.nominalMs : kSapStandMaxMs) : kTrapStandMaxMs))
                        Finish(o, CcStep::EndFightOver, now);
                    else if (!caster || !group->IsMember(caster->GetGUID()) || !caster->IsAlive())
                        Finish(o, CcStep::EndCannotCast, now);
                }
                if (o.done && !o.written)
                {
                    o.written = true;
                    finished.push_back(o);
                }
                // an order that is over gives the caster's "rti cc" back
                if (o.done)
                {
                    auto const saved = g_rti.find(casterKey);
                    if (saved != g_rti.end() && saved->second.leader == leaderKey)
                    {
                        undo.rti.push_back({casterKey, saved->second.previous});
                    }
                }
            }
            // a bot that left the group has its "rti cc" back at once
            for (auto it = g_rti.begin(); it != g_rti.end();)
            {
                Player* bot = ObjectAccessor::GetPlayer(*leader, ObjectGuid(it->first));
                if (it->second.leader == leaderKey && (!bot || !group->IsMember(bot->GetGUID())))
                {
                    undo.rti.push_back({it->first, it->second.previous});
                }
                ++it;
            }
            // A marker stays while an order for its unit lives and the unit is alive (a player's marker: while the unit
            // lives, the fight is on or the plan is young, and somebody holds it or a backup stands by or it is young).
            for (auto it = g_markers.begin(); it != g_markers.end();)
            {
                if (it->leader != leaderKey || !it->placed)
                {
                    ++it;
                    continue;
                }
                Unit* unit = leaderAI->GetUnit(ObjectGuid(it->target));
                bool const alive = unit && unit->IsAlive();
                uint32 const age = getMSTimeDiff(it->placedMs, now);
                bool keep;
                if (it->playerSlot)
                {
                    // the backup counts while its order lives (not for as long as the marker has had one once)
                    bool backupLive = false;
                    for (auto const& [casterKey, o] : g_orders)
                        if (o.group == it->group && o.target == it->target && o.playerSlot && !o.done)
                            backupLive = true;
                    keep = CcPlayerMarkerStays(alive, age, fightOn, backupLive,
                                               alive && (HeldByParty(unit, group) || unit->HasBreakableByDamageCrowdControlAura()), onlyHeld);
                }
                else
                {
                    uint32 live = 0;
                    for (auto const& [casterKey, o] : g_orders)
                        if (o.group == it->group && o.target == it->target && !o.done && !o.playerSlot)
                            ++live;
                    keep = CcMarkerStays(live, alive);
                }
                if (keep)
                    ++it;
                else
                {
                    undo.markers.push_back(*it);
                    it = g_markers.erase(it);
                }
            }
            // orders are dropped together once all of the leader's are over and written
            bool allDone = true;
            for (auto const& [casterKey, o] : g_orders)
                if (o.leader == leaderKey && !o.written)
                    allDone = false;
            if (allDone)
                for (auto it = g_orders.begin(); it != g_orders.end();)
                    it = it->second.leader == leaderKey ? g_orders.erase(it) : std::next(it);
            Sync();
        }
        ApplyUndo(leader, group, undo);
        for (std::string const& line : plans)
            DungeonLead::RecordEventV2(leaderAI, "cc_open_plan", line);
        for (Order const& o : finished)
        {
            // an order that ended where its own step did not see it (its time, its caster gone): its caster's walk is taken back
            if (o.extra && o.approaches && getMSTimeDiff(o.moveMs, now) < kApproachWalkLiveMs)
                if (Player* caster = ObjectAccessor::GetPlayer(*leader, ObjectGuid(o.caster)))
                    CancelApproachWalk(caster);
            WriteOrder(leaderAI, st, o);
        }
    }

    std::string TakeRootStatsJson()
    {
        std::atomic<uint32>* c = RootStat::Counters();
        std::atomic<uint32>* r = RootStat::Reasons();
        DungeonLeadKernel::JsonLine why;
        for (uint32 i = 0; i < RootStat::kReasons; ++i)
            if (uint32 const n = r[i].exchange(0))
                why.Num(ToString(CcRefusal(i)), n);
        return DungeonLeadKernel::JsonLine()
            .Num("plans_with_druid", c[RootStat::PlansWithDruid].exchange(0))
            .Num("pairs", c[RootStat::Pairs].exchange(0))
            .Num("skip_setting", c[RootStat::SkipSetting].exchange(0))
            .Num("skip_mana_pool", c[RootStat::SkipMana].exchange(0))
            .Num("offered", c[RootStat::Offered].exchange(0))
            .Num("refused", c[RootStat::Refused].exchange(0))
            .Raw("refused_by", why.Done())
            .Num("ordered", c[RootStat::Ordered].exchange(0))
            .Done();
    }

    bool HasOrder(Player* bot)
    {
        if (!g_count.load())
            return false;
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_orders.find(bot->GetGUID().GetRawValue());
        return it != g_orders.end() && !it->second.done;
    }

    bool Step(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        Order o;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_orders.find(bot->GetGUID().GetRawValue());
            if (it == g_orders.end() || it->second.done)
                return false;
            o = it->second;
        }
        uint32 const now = getMSTime();
        char const* spell = CcKindCastSpell(o.kind);
        Unit* target = botAI->GetUnit(ObjectGuid(o.target));
        Player* leader = ObjectAccessor::GetPlayer(*bot, ObjectGuid(o.leader));

        // The trap catches the nearest enemy in its radius, which is not always the one that was ordered: the unit that
        // has this hunter's hold on it is the held one, and the order and the marker follow it.
        if (CcKindIsTrap(o.kind) && !o.standby && !(target && TrapAuraOn(target, bot->GetGUID())))
            for (uint64 guid : o.pack)
            {
                Unit* u = botAI->GetUnit(ObjectGuid(guid));
                if (!u || !u->IsAlive() || guid == o.target || !TrapAuraOn(u, bot->GetGUID()))
                    continue;
                std::lock_guard<std::mutex> lock(g_mtx);
                auto const it = g_orders.find(bot->GetGUID().GetRawValue());
                if (it == g_orders.end() || it->second.done)
                    return false;
                Order& w = it->second;
                w.target = guid;
                w.targetName = u->GetName();
                w.targetEntry = u->GetEntry();
                w.tripped = w.tripped.empty() ? w.targetName : w.tripped;
                ++w.retargets;
                o = w;
                target = u;
                break;
            }

        CcStepFacts f;
        f.targetAlive = target && target->IsAlive();
        f.partyFighting = leader && leader->IsInCombat();
        f.opening = CcKindIsOpening(o.kind);
        f.holdWaitMs = CcKindIsTrap(o.kind) ? kTrapRunMs : 0;  // the shot is out: the freeze comes from the trap, no second shot
        // the pull has taken effect: a unit of the order's pack is in combat with the leader (not any fight of the
        // leader's: a patrol on the tank is not the pack that was to be pulled), or it has been seen to and the order's unit still fights
        {
            std::vector<CcPackUnitFacts> units;
            if (leader)
            {
                std::vector<uint64> guids = o.pack;
                guids.push_back(o.target);
                for (uint64 guid : guids)
                {
                    Unit* u = botAI->GetUnit(ObjectGuid(guid));
                    if (!u)
                        continue;
                    CcPackUnitFacts uf;
                    uf.alive = u->IsAlive();
                    uf.inCombatWithLeader = u->IsInCombatWith(leader);
                    units.push_back(uf);
                }
            }
            f.pullTaken = CcPullTaken(units, o.pullSeen, target && target->IsInCombat());
        }
        f.pullTaken = f.pullTaken || o.inFight;  // planned in the fight: no pull to wait for
        f.casting = bot->IsNonMeleeSpellCast(false, false, true);
        f.wasLanded = o.landed;
        f.everCast = o.everCast;
        f.msSinceIssue = getMSTimeDiff(o.stepStartMs, now);
        f.msSinceCast = o.everCast ? getMSTimeDiff(o.castMs, now) : 0;
        f.tries = o.tries;
        f.reapplies = o.reapplies;
        f.standby = o.standby;
        Aura const* aura = nullptr;
        if (f.targetAlive)
        {
            aura = OrderAuraOn(o.kind, target, bot->GetGUID());
            f.auraOn = aura != nullptr;
            f.heldByOther = !f.auraOn && target->HasBreakableByDamageCrowdControlAura();
            if (o.reapplies > 0 && CcHoldBreaksOnDamage(o.kind))
                for (AuraEffect const* eff : target->GetAuraEffectsByType(SPELL_AURA_PERIODIC_DAMAGE))
                    if (Unit* dotCaster = eff->GetCaster())
                        if (Player* dc = dotCaster->ToPlayer())
                            if (Group* g = bot->GetGroup(); g && g->IsMember(dc->GetGUID()))
                            {
                                f.dotsTicking = true;
                                break;
                            }
            if (!o.standby)
            {
                f.inRange = InSpellRange(botAI, bot, target, spell, 1.0f);
                f.canCast = botAI->CanCastSpell(spell, target);
            }
        }
        if (o.standby)
        {
            // called when the first caster failed, or (a player's marker) when the delay is over and nobody holds it
            bool primaryEnded = false, primaryLanded = false, primaryGone = false;
            if (o.primary)
            {
                {
                    std::lock_guard<std::mutex> lock(g_mtx);
                    auto const first = g_orders.find(o.primary);
                    if (first != g_orders.end())
                    {
                        primaryEnded = first->second.done;
                        primaryLanded = first->second.firstLandedMs != 0;
                    }
                }
                Player* first = ObjectAccessor::GetPlayer(*bot, ObjectGuid(o.primary));
                primaryGone = !first || !first->IsAlive();
            }
            f.called = CcBackupCalled(primaryEnded, primaryLanded, primaryGone, o.playerSlot, getMSTimeDiff(o.issuedMs, now),
                                      sDungeonLeadConfig.dungeonLeadCcPlayerBackupSeconds * IN_MILLISECONDS,
                                      f.targetAlive && target->HasBreakableByDamageCrowdControlAura());
            if (o.playerSlot)
                f.called = f.called && f.partyFighting;
        }
        else if (PlayerbotAI::IsHeal(bot))
        {
            // the only healer heals first: a hold must not outrank a critical heal
            uint32 healers = 0;
            bool needy = false;
            if (Group* group = bot->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    if (Player* m = ref->GetSource())
                        if (m->IsAlive() && m->FindMap() == bot->FindMap())
                        {
                            healers += PlayerbotAI::IsHeal(m);
                            needy = needy || m->GetHealthPct() < kCcHealerBusyHealthPct;
                        }
            f.healFirst = healers == 1 && needy;
        }
        f.othersGone = f.partyFighting && DungeonLead::CcHold::OnlyHeldLeft(botAI);
        // the target is the last enemy of the fight (the pack's others are dead, held ones are enemies too): no hold is
        // cast or renewed on it, the party kills it
        if (f.targetAlive && f.partyFighting && f.pullTaken && !DungeonLead::CcHold::EnemyBesides(botAI, o.target))
        {
            f.targetOnly = true;
            for (uint64 guid : o.pack)
                if (guid != o.target)
                    if (Unit* u = botAI->GetUnit(ObjectGuid(guid)); u && u->IsAlive())
                        f.targetOnly = false;
        }

        // The Sap opening: stealth, the walk to the back of the unit and the first sign of a discovery come before the hold
        // machine casts the Sap.
        if (o.opener && !o.standby && f.targetAlive && !f.othersGone)
        {
            SapTickFacts t;
            t.stealthOn = bot->HasStealthAura();
            t.everStealthed = o.everStealthed || t.stealthOn;
            t.canStealth = botAI->CanCastSpell("stealth", bot);
            std::string why;
            if (bot->IsInCombat())
                why = "rogue_combat";
            else
                for (uint64 guid : o.pack)
                {
                    Unit* u = botAI->GetUnit(ObjectGuid(guid));
                    if (!u || !u->IsAlive() || guid == o.target)
                        continue;
                    if (u->GetVictim() == bot)
                        why = "on_rogue";
                    else if (u->IsInCombat())
                        why = "pack_combat";
                    if (!why.empty())
                        break;
                }
            if (why.empty() && o.everStealthed && !t.stealthOn)
                why = "stealth_lost";
            t.rogueFights = !why.empty();
            t.landed = o.landed || f.auraOn;
            t.distToUnit = bot->GetExactDist2d(target);
            t.unitMovedYd = std::hypot(target->GetPositionX() - o.openX, target->GetPositionY() - o.openY);
            SapPhase const phase = DecideSapPhase(t);
            bool acted = false;
            if (phase == SapPhase::Stealth)
                acted = botAI->CastSpell("stealth", bot);
            uint32 sapMoveMs = o.moveMs;
            if (!t.landed && (phase == SapPhase::Approach || phase == SapPhase::Cast))
            {
                // the follow action stops short of the place (it takes the combat reach off) and only out of combat:
                // the last part of the way is the step's own
                SapSpot const back = SapBackSpot(target->GetPositionX(), target->GetPositionY(), target->GetOrientation());
                MoveExact(bot, back.x, back.y, target->GetPositionZ(), sapMoveMs, now);
            }
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                auto const it = g_orders.find(bot->GetGUID().GetRawValue());
                if (it == g_orders.end() || it->second.done)
                    return acted;
                Order& e = it->second;
                if (t.stealthOn && !e.everStealthed)
                {
                    e.everStealthed = true;
                    e.stealthMs = std::max<uint32>(1, getMSTimeDiff(e.issuedMs, now));
                }
                e.moveMs = sapMoveMs;
                e.wantPlace = false;
                if (!t.landed && (phase == SapPhase::Approach || phase == SapPhase::Cast))
                {
                    SapSpot const back = SapBackSpot(target->GetPositionX(), target->GetPositionY(), target->GetOrientation());
                    e.wantPlace = true;
                    e.wantX = back.x;
                    e.wantY = back.y;
                    e.wantZ = target->GetPositionZ();
                }
                if (phase == SapPhase::EndDiscovered || phase == SapPhase::EndMoved || phase == SapPhase::EndNoStealth)
                {
                    e.sapEnd = ToString(phase);
                    e.discoveredYd = phase == SapPhase::EndDiscovered ? t.distToUnit : -1.0f;
                    e.discoveredBy = phase == SapPhase::EndDiscovered ? why : "";
                    e.wantPlace = false;
                    Finish(e, phase == SapPhase::EndNoStealth ? CcStep::EndCannotCast : CcStep::EndNoLanding, now);
                }
            }
            if (phase != SapPhase::Cast)
                return acted;
        }

        // The trap's own part: the walk, the lay and the wait for the pull come before the hold machine; once the shot is due
        // (or out, or the hold is on) the hold machine judges the rest.
        if (CcKindIsTrap(o.kind) && !o.standby && f.targetAlive && !f.othersGone && !f.targetOnly)
        {
            Order w = o;
            if (!w.trapSpotTried && leader)
                PickTrapSpot(botAI, bot, target, leader, w);
            GameObject* go = TrapOf(bot);
            TrapFacts t;
            t.spotFound = w.trapSpotOk || f.pullTaken;
            t.trapDown = go != nullptr;
            t.pullTaken = f.pullTaken;
            t.canLay = w.arrow ? !bot->GetSpellHistory()->HasCooldown(w.arrowId) : botAI->CanCastSpell("freezing trap", target);
            t.shotCast = o.everCast;
            t.auraOn = f.auraOn;
            t.lays = w.lays;
            t.msSinceIssue = getMSTimeDiff(o.issuedMs, now);
            t.distToUnit = bot->GetExactDist2d(target);
            t.unitAtHunter = t.distToUnit <= kTrapReachedYd;
            uint32 const atSince = t.unitAtHunter ? (o.atHunterSinceMs ? o.atHunterSinceMs : now) : 0;
            t.msAtHunter = atSince ? getMSTimeDiff(atSince, now) : 0;
            t.everDown = o.everDown;
            if (w.trapSpotOk)
            {
                t.distToLay = bot->GetExactDist2d(w.layX, w.layY);
                t.distToStand = bot->GetExactDist2d(w.standX, w.standY);
            }
            uint32 const stillSince = bot->isMoving() ? 0 : (o.stillSinceMs ? o.stillSinceMs : now);
            t.msStill = stillSince ? getMSTimeDiff(stillSince, now) : 0;
            TrapPhase phase = DecideTrapPhase(t);
            bool laid = false;
            uint32 moveMs = o.moveMs;
            std::string lateWhy;
            if (phase == TrapPhase::Lay && !w.arrow && !f.pullTaken)
            {
                // the trap lands in front of where the hunter really stands: that point is judged, not the planned one
                std::vector<std::pair<float, float>> others;
                for (uint64 guid : o.pack)
                    if (guid != o.target)
                        if (Unit* u = botAI->GetUnit(ObjectGuid(guid)); u && u->IsAlive())
                            others.push_back({u->GetPositionX(), u->GetPositionY()});
                TrapSpot const real = TrapSpotAt(bot->GetPositionX(), bot->GetPositionY(), target->GetPositionX(), target->GetPositionY(),
                                                 std::max(kTrapFrontYd, bot->GetCombatReach()));
                if (!real.ok || !leader || !TrapSpotClear(real, others, leader->GetPositionX(), leader->GetPositionY()))
                {
                    phase = TrapPhase::EndNoSpot;
                    lateWhy = "lay_off";
                }
            }
            if (phase == TrapPhase::Lay)
            {
                if (w.arrow)
                {
                    // Freezing Arrow goes to a place: the core's cast at a destination, the hunter turned to it
                    if (FaceForCast(bot, bot->GetAngle(w.trapX, w.trapY)))
                        laid = bot->CastSpell(w.trapX, w.trapY, w.trapZ, w.arrowId, false) == SPELL_CAST_OK;
                }
                else
                {
                    // the trap lands in front of the caster's own facing, which the cast does not turn: turn to the unit first
                    if (FaceForCast(bot, bot->GetAngle(target)))
                        laid = botAI->CastSpell("freezing trap", target);
                }
            }
            else if (phase == TrapPhase::Walk && w.trapSpotOk)
                MoveExact(bot, w.layX, w.layY, w.layZ, moveMs, now);
            else if (phase == TrapPhase::StepBack && w.trapSpotOk)
                MoveExact(bot, w.standX, w.standY, w.standZ, moveMs, now);
            {
                std::lock_guard<std::mutex> lock(g_mtx);
                auto const it = g_orders.find(bot->GetGUID().GetRawValue());
                if (it == g_orders.end() || it->second.done)
                    return laid;
                Order& e = it->second;
                // what was found is kept on the order
                e.trapSpotTried = true;
                if (w.trapSpotOk && !e.trapSpotOk)
                {
                    e.trapSpotOk = true;
                    e.layX = w.layX;
                    e.layY = w.layY;
                    e.layZ = w.layZ;
                    e.standX = w.standX;
                    e.standY = w.standY;
                    e.standZ = w.standZ;
                    e.trapX = w.trapX;
                    e.trapY = w.trapY;
                    e.trapZ = w.trapZ;
                    e.arrow = w.arrow;
                    e.arrowId = w.arrowId;
                }
                e.spotCandidates = w.spotCandidates;
                e.spotNotClear = w.spotNotClear;
                e.spotNoSight = w.spotNoSight;
                e.spotNoPath = w.spotNoPath;
                e.moveMs = moveMs;
                e.pullSeen = e.pullSeen || f.pullTaken;
                e.stillSinceMs = stillSince;
                e.atHunter = t.unitAtHunter;
                e.atHunterSinceMs = atSince;
                if (phase == TrapPhase::Stand && !e.preReady)
                {
                    e.preReady = true;  // the trap lies and the hunter stands behind it: the pull need not wait any longer
                    e.preReadyMs = std::max<uint32>(1, getMSTimeDiff(e.issuedMs, now));
                    e.preReadyStampMs = now;
                }
                if (phase == TrapPhase::Shoot && !e.shootSinceMs)
                    e.shootSinceMs = now;
                if (go && !e.everDown)
                {
                    e.everDown = true;
                    // the waiting place is the trap's own place carried on, away from the unit: where the trap really is
                    float const dx = go->GetPositionX() - target->GetPositionX(), dy = go->GetPositionY() - target->GetPositionY();
                    float const d = std::hypot(dx, dy);
                    if (d > 1.0f && !e.arrow)
                    {
                        e.trapX = go->GetPositionX();
                        e.trapY = go->GetPositionY();
                        e.standX = e.trapX + dx / d * kTrapBackYd;
                        e.standY = e.trapY + dy / d * kTrapBackYd;
                        e.standZ = go->GetPositionZ();
                    }
                    e.trapOffWay = e.trapSpotOk ? DistanceToSegment2D(go->GetPositionX(), go->GetPositionY(), target->GetPositionX(),
                                                                       target->GetPositionY(), e.standX, e.standY)
                                                : -1.0f;
                }
                if (laid)
                {
                    ++e.lays;
                    if (!e.layMs)
                        e.layMs = t.msSinceIssue;
                    e.distAtLay = t.distToUnit;
                    e.laidLate = f.pullTaken;
                }
                // the place the follow action walks the hunter to: the lay place until it is laid, then the waiting place
                e.wantPlace = false;
                if (e.trapSpotOk && phase != TrapPhase::Shoot && phase < TrapPhase::EndNoSpot)
                {
                    e.wantPlace = true;
                    bool const standing = go || e.everDown;
                    e.wantX = standing ? e.standX : e.layX;
                    e.wantY = standing ? e.standY : e.layY;
                    e.wantZ = standing ? e.standZ : e.layZ;
                }
                else if (e.trapSpotOk && phase == TrapPhase::Shoot && go)
                {
                    e.wantPlace = true;  // stays where it waits while the unit comes
                    e.wantX = e.standX;
                    e.wantY = e.standY;
                    e.wantZ = e.standZ;
                }
                if (!f.pullTaken)
                    e.stepStartMs = now;
                if (phase >= TrapPhase::EndNoSpot)
                {
                    e.trapEnd = lateWhy.empty() ? ToString(phase) : lateWhy;
                    Finish(e, phase == TrapPhase::EndReached ? CcStep::EndNoLanding : CcStep::EndCannotCast, now);
                }
            }
            // the hold's grace begins with the fight, as it does for every order
            if (f.pullTaken && !o.pullSeen)
                DungeonLead::CcHold::Arm(o.group);
            if (phase != TrapPhase::Shoot)
                return laid;
            // Right before the shot the places are judged again from where the hunter and the unit stand now (the unit may
            // have moved since the order): in reach, in sight, and its way to the hunter passes the trap. A moment is given
            // for it to come true; then the trap is left.
            if (!o.everCast && !f.auraOn && !f.targetOnly)
            {
                uint32 const sinceDue = o.shootSinceMs ? getMSTimeDiff(o.shootSinceMs, now) : 0;
                if (!o.shotCheckMs || getMSTimeDiff(o.shotCheckMs, now) >= 400)
                {
                    bool good = false;
                    {
                        float const dist = bot->GetExactDist2d(target);
                        bool const los = bot->IsWithinLOSInMap(target);
                        PathGenerator its(target);
                        its.CalculatePath(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
                        bool const way = !(its.GetPathType() & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY | PATHFIND_INCOMPLETE));
                        float off = 1000.0f;
                        if (way && go)
                            for (size_t i = 0; i + 1 < its.GetPath().size(); ++i)
                                off = std::min(off, DistanceToSegment2D(go->GetPositionX(), go->GetPositionY(), its.GetPath()[i].x,
                                                                         its.GetPath()[i].y, its.GetPath()[i + 1].x, its.GetPath()[i + 1].y));
                        good = TrapShotGood(dist, los, way, off);
                    }
                    std::lock_guard<std::mutex> lock(g_mtx);
                    auto const it = g_orders.find(bot->GetGUID().GetRawValue());
                    if (it == g_orders.end() || it->second.done)
                        return false;
                    it->second.shotCheckMs = now;
                    if (!good && sinceDue >= kTrapShotGraceMs)
                    {
                        it->second.trapEnd = "shot_off";
                        it->second.wantPlace = false;
                        Finish(it->second, CcStep::EndOutOfRange, now);
                        return false;
                    }
                    if (!good)
                        return false;
                    it->second.shotCheckMs = 0;  // good: cast now, no wait for the next check
                }
                else
                    return false;
            }
        }

        // An order for the units that joined a fight walks its caster into reach: the free caster that cannot cast because the unit
        // is out of range or out of sight, or because it is on the move, is sent toward the unit and the order gives up only
        // after it has been blocked for kCcExtraGiveUpMs.
        bool const approachOn = o.extra && sDungeonLeadConfig.dungeonLeadCcExtrasApproach && !o.standby && !CcKindIsTrap(o.kind) &&
                                !o.opener && f.targetAlive;
        bool los = true;
        uint32 blockedSince = o.blockedSinceMs;
        uint32 moveMsNow = o.moveMs;
        bool walked = false;
        uint32 rejected = 0;
        float distNow = -1.f;
        if (approachOn)
        {
            los = bot->IsWithinLOSInMap(target);
            distNow = bot->GetExactDist(target);
            bool const free = !f.casting && !f.healFirst;
            bool const blocked = free && (!f.inRange || !f.canCast || !los);
            if (blocked && !blockedSince)
                blockedSince = now;
            else if (!blocked && free)
                blockedSince = 0;
            f.msBlocked = blockedSince ? getMSTimeDiff(blockedSince, now) : 0;
            f.giveUpMs = kCcExtraGiveUpMs;
            f.orderMaxMs = kCcExtraOrderMaxMs;
        }
        CcStep step = DecideCcStep(f);
        if (approachOn && step == CcStep::Wait && f.pullTaken && !f.casting && !f.healFirst)
        {
            if (CcApproachWanted(true, f.inRange, los))
            {
                uint32 const id = botAI->GetAiObjectContext()->GetValue<uint32>("spell id", spell)->Get();
                SpellInfo const* info = id ? sSpellMgr->GetSpellInfo(id) : nullptr;
                float const range = info ? info->GetMaxRange(false, bot) : 30.0f;
                float const dx = bot->GetPositionX() - target->GetPositionX(), dy = bot->GetPositionY() - target->GetPositionY();
                float const d2 = std::hypot(dx, dy);
                if (d2 > 0.5f && !DungeonLead::AvoidingArea(bot))
                {
                    float const off = CcApproachStandOffYd(d2, range, los);
                    float const sx = target->GetPositionX() + dx / d2 * off, sy = target->GetPositionY() + dy / d2 * off;
                    float const sz = target->GetPositionZ();
                    // The walk goes only where it wakes nobody, keeps the caster in the fight and out of the water: no enemy that
                    // does not fight yet near the spot or the way to it (the trap's watchers), no more than kCcApproachAnchorSlackYd
                    // farther from the combat anchor than the caster is, no water at the spot.
                    bool ok = true;
                    {
                        std::vector<Unit*> strangers;
                        ok = CcApproachWayClear(bot->GetPositionX(), bot->GetPositionY(), sx, sy, WatchersOf(botAI, bot, o.pack, strangers));
                    }
                    if (ok && leader && sDungeonRouteMgr.HasState(leader->GetGUID()))
                    {
                        DungeonLeadState const& ls = sDungeonRouteMgr.State(leader->GetGUID());
                        ok = CcApproachNearAnchor(ls.anchorSet, std::hypot(sx - ls.anchorX, sy - ls.anchorY),
                                                  std::hypot(bot->GetPositionX() - ls.anchorX, bot->GetPositionY() - ls.anchorY));
                    }
                    if (ok && bot->GetMap() && bot->GetMap()->IsInWater(bot->GetPhaseMask(), sx, sy, sz, bot->GetCollisionHeight()))
                        ok = false;
                    if (ok)
                    {
                        uint32 const before = moveMsNow;
                        MoveExact(bot, sx, sy, sz, moveMsNow, now);
                        walked = moveMsNow != before;
                    }
                    else
                        ++rejected;
                }
            }
            else if (!f.canCast && bot->isMoving() && !DungeonLead::InJumpFlight(bot) && !DungeonLead::AvoidingArea(bot))
            {
                // in reach and in sight: the walk is in the way only of a spell with a cast time that nothing else keeps from being cast
                uint32 const id = botAI->GetAiObjectContext()->GetValue<uint32>("spell id", spell)->Get();
                SpellInfo const* info = id ? sSpellMgr->GetSpellInfo(id) : nullptr;
                if (info && (info->CalcCastTime(bot) > 0 || info->IsChanneled()) && !bot->GetSpellHistory()->HasCooldown(id) && ManaEnough(bot, info) &&
                    !target->IsImmunedToSpell(info))
                    bot->StopMoving();
            }
        }
        // a trap is not laid again after it broke: the hold ends there
        if ((CcKindIsTrap(o.kind) || o.opener) && step == CcStep::Lost)
            step = CcStep::EndLostFinal;
        // the hold's grace (before only held units may be called the last enemies) begins again with the fight
        if (f.pullTaken && !o.pullSeen && !o.standby)
        {
            DungeonLead::CcHold::Arm(o.group);
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_orders.find(bot->GetGUID().GetRawValue());
            if (it != g_orders.end())
                it->second.pullSeen = true;
        }
        bool cast = false;
        bool targetFighting = false;
        if (step == CcStep::Cast)
        {
            targetFighting = target->IsInCombat();
            cast = botAI->CastSpell(spell, target);
        }
        std::string victims;
        if (step == CcStep::Landed || (step == CcStep::Held && o.victimsLater.empty() && getMSTimeDiff(o.landedMs, now) >= 2500))
            victims = VictimsOf(botAI, o);

        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_orders.find(bot->GetGUID().GetRawValue());
            if (it == g_orders.end() || it->second.done)
                return cast;
            Order& w = it->second;
            if (approachOn)
            {
                w.blockedSinceMs = blockedSince;
                w.blockedMsEnd = std::max<uint32>(w.blockedMsEnd, blockedSince ? getMSTimeDiff(blockedSince, now) : 0);
                w.moveMs = moveMsNow;
                w.approaches += walked;
                w.approachRejected += rejected;
                w.lastDist = distNow;
                w.lastLos = los;
                w.lastMoving = bot->isMoving();
            }
            switch (step)
            {
                case CcStep::Cast:
                    if (cast)
                    {
                        if (!w.firstCastMs)
                            w.castTargetFighting = targetFighting;
                        w.everCast = true;
                        w.castMs = now;
                        if (!w.firstCastMs)
                            w.firstCastMs = now;
                        ++w.tries;
                        ++w.casts;
                        if (w.opener && !w.castApproachMs)
                            w.castApproachMs = std::max<uint32>(1, getMSTimeDiff(w.issuedMs, now));
                        if (CcKindIsTrap(w.kind) && !w.shotMs)
                        {
                            w.shotMs = getMSTimeDiff(w.issuedMs, now);
                            w.distAtShot = target ? bot->GetExactDist2d(target) : -1.0f;
                        }
                    }
                    break;
                case CcStep::Call:
                    w.standby = false;
                    w.calledMs = now;
                    w.stepStartMs = now;
                    break;
                case CcStep::Landed:
                    w.landed = true;
                    w.landedMs = now;
                    if (!w.firstLandedMs)
                    {
                        w.firstLandedMs = now;
                        w.victimsLand = victims;
                    }
                    w.nominalMs = aura && aura->GetMaxDuration() > 0 ? uint32(aura->GetMaxDuration()) : 0;
                    w.healthAtLand = target->GetHealthPct();
                    break;
                case CcStep::Held:
                    if (!victims.empty())
                        w.victimsLater = victims;
                    break;
                case CcStep::Lost:
                {
                    uint32 const heldMs = getMSTimeDiff(w.landedMs, now);
                    w.heldTotalMs += heldMs;
                    ++w.lostCount;
                    w.lostWhy = ClassifyCcLoss(heldMs, w.nominalMs, target && target->GetHealthPct() + 0.5f < w.healthAtLand);
                    if (!DungeonLead::HoldBreak::Take(w.target, w.caster, w.landedMs, w.lostBy))
                        w.lostBy = DungeonLead::HoldBreak::Cause();
                    w.landed = false;
                    ++w.reapplies;
                    w.tries = 0;
                    w.everCast = false;
                    w.stepStartMs = now;
                    break;
                }
                case CcStep::Wait:
                    // the wait for the tank's pull is not the order's time
                    if (!f.pullTaken && !f.opening && !w.standby)
                        w.stepStartMs = now;
                    break;
                default:  // an end
                    if ((CcKindIsTrap(w.kind) || w.opener) && step == CcStep::EndLostFinal && w.landed)
                    {
                        // the hold broke: why, as for any other
                        w.lostWhy = ClassifyCcLoss(getMSTimeDiff(w.landedMs, now), w.nominalMs,
                                                   target && target->GetHealthPct() + 0.5f < w.healthAtLand);
                        ++w.lostCount;
                        if (!DungeonLead::HoldBreak::Take(w.target, w.caster, w.landedMs, w.lostBy))
                            w.lostBy = DungeonLead::HoldBreak::Cause();
                        if (CcKindIsTrap(w.kind))
                            w.trapEnd = "broke";
                    }
                    Finish(w, step, now);
                    break;
            }
        }
        // a backup that is called takes the marker as its own "rti cc"
        if (step == CcStep::Call && !CcKindIsTrap(o.kind))
            SetRti(botAI, bot, o.leader, o.icon);
        if (CcStepEnds(step) && approachOn && (o.approaches || walked) && getMSTimeDiff(moveMsNow, now) < kApproachWalkLiveMs)
            CancelApproachWalk(bot);
        return cast || walked;
    }

    bool Place(PlayerbotAI* botAI, WorldLocation& out)
    {
        if (!g_count.load())
            return false;
        Player* bot = botAI->GetBot();
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_orders.find(bot->GetGUID().GetRawValue());
        if (it == g_orders.end() || it->second.done || it->second.standby || !it->second.wantPlace)
            return false;
        Order const& o = it->second;
        out = WorldLocation(bot->GetMapId(), o.wantX, o.wantY, o.wantZ, 0.f);
        return true;
    }

    void OrderedTargets(uint64_t groupKey, std::vector<uint64_t>& out)
    {
        if (!g_count.load())
            return;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [caster, o] : g_orders)
            if (o.group == groupKey && !o.done && !o.standby)
                out.push_back(o.target);
        for (Marker const& m : g_markers)
            if (m.group == groupKey && m.placed)
                out.push_back(m.target);
    }

    bool GroupActive(uint64_t groupKey)
    {
        if (!g_count.load())
            return false;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [caster, o] : g_orders)
            if (o.group == groupKey && !o.done)
                return true;
        for (Marker const& m : g_markers)
            if (m.group == groupKey)
                return true;
        return false;
    }

    void CastingTargets(uint64_t groupKey, std::vector<uint64_t>& out)
    {
        if (!g_count.load())
            return;
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [caster, o] : g_orders)
            if (o.group == groupKey && !o.done && !o.standby && CcCastUnderway(o.everCast, o.landed, getMSTimeDiff(o.castMs, now)))
                out.push_back(o.target);
    }

    void LandedTargets(uint64_t groupKey, std::vector<uint64_t>& out)
    {
        if (!g_count.load())
            return;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [caster, o] : g_orders)
            if (o.group == groupKey && !o.done && !o.standby && o.landed)
                out.push_back(o.target);
    }

    void RunningTargets(uint64_t groupKey, std::vector<uint64_t>& out)
    {
        if (!g_count.load())
            return;
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [caster, o] : g_orders)
            if (o.group == groupKey && !o.done && !o.standby && CcKindIsTrap(o.kind) &&
                CcRunningKept(o.everCast, o.landed, o.atHunter, o.everCast ? getMSTimeDiff(o.castMs, now) : 0))
                out.push_back(o.target);
    }

    bool TrapOrderLive(Player* bot)
    {
        if (!bot || !g_count.load())
            return false;
        std::lock_guard<std::mutex> lock(g_mtx);
        auto const it = g_orders.find(bot->GetGUID().GetRawValue());
        return it != g_orders.end() && !it->second.done && !it->second.standby && CcKindIsTrap(it->second.kind);
    }

    bool IconWanted(uint64_t groupKey, int icon)
    {
        if (!g_count.load())
            return false;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto const& [caster, o] : g_orders)
            if (o.group == groupKey && !o.done && o.icon == icon)
                return true;
        for (Marker const& m : g_markers)
            if (m.group == groupKey && m.icon == icon)
                return true;
        return false;
    }

    void NoteAoeVeto(uint64_t groupKey, uint64_t unit)
    {
        if (!g_count.load())
            return;
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto& [caster, o] : g_orders)
            if (o.group == groupKey && o.target == unit && !o.done)
                ++o.aoeVetoes;
    }

    void Forget(uint64_t leaderKey)
    {
        Undo undo;
        std::vector<Order> none;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            g_plans.erase(std::remove_if(g_plans.begin(), g_plans.end(), [&](auto const& p) { return p.first == leaderKey; }),
                          g_plans.end());
            g_lastPlanMs.erase(leaderKey);
            g_inFightTried.erase(leaderKey);
            g_extraTrack.erase(leaderKey);
            g_finished.erase(std::remove_if(g_finished.begin(), g_finished.end(), [&](Order const& o) { return o.leader == leaderKey; }),
                             g_finished.end());
            DropLocked(leaderKey, 0, true, getMSTime(), false, none, undo);
            Sync();
        }
        Player* leader = ObjectAccessor::FindPlayer(ObjectGuid(leaderKey));
        if (!leader)
        {
            // the leader is gone: the other bots' values are still put back
            RestoreRtis(undo.rti);
            return;
        }
        ApplyUndo(leader, leader->GetGroup(), undo);
    }
}

std::vector<NextAction> DungeonLeadCcStrategy::getDefaultActions()
{
    // above the class AI's own crowd control (30) and interrupts (40), below the emergency actions
    return {NextAction("dungeon lead cc cast", 45.0f)};
}

bool DungeonLeadCcAction::isUseful()
{
    // the order of a plan, or a root or snare for a unit that runs for help at the end of its health (DungeonFleeGuard)
    return DungeonLead::CcOpen::HasOrder(bot) || DungeonLead::FleeGuard::Useful(botAI);
}

bool DungeonLeadCcAction::Execute(Event /*event*/)
{
    if (DungeonLead::CcOpen::HasOrder(bot))
        return DungeonLead::CcOpen::Step(botAI);
    return DungeonLead::FleeGuard::Step(botAI);
}
