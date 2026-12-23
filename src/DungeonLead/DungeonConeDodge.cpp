/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// A named boss cast's frontal cone (DungeonLeadKernels.h, "A boss's cast frontal cone"). The cast is read
// from the creature in the bot's own AI tick (a map thread, the map the boss is on); what leaves the tick
// is a record per member and cast under a lock, written to the telemetry by the world thread.
// A ground hazard (DungeonLeadKernels.h, "A hazard on the ground") is read in the same tick, from a short list
// of the hazard creatures a creature hook keeps; its record is one per creature, under its own lock.

#include "DungeonConeDodge.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonRouteMgr.h"
#include "DungeonSpotCheck.h"
#include "DungeonTelemetryV2.h"
#include "GenericSpellActions.h"
#include "Group.h"
#include "Map.h"
#include "MotionMaster.h"
#include "MovementActions.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "TemporarySummon.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
    using DungeonLeadKernel::ConeZone;

    // A bot's own objects read the creature at most this often.
    constexpr uint32 kReadTtlMs = 100;
    // The point id of the dodge's walk (MotionMaster::MovePoint).
    constexpr uint32 kDodgePointId = 0xD0D6E;
    // A walk out of an area counts as pending for this long after it was ordered (AvoidingArea).
    constexpr uint32 kAvoidWalkLiveMs = 3000;
    // A cast no bot has been seen in for this long is closed out by the world thread.
    constexpr uint32 kStaleMs = 12000;
    constexpr size_t kMaxPending = 512;
    // The candidate's way must not be much longer than the straight line.
    constexpr float kPathSlackFactor = 2.0f;
    constexpr float kPathSlackYd = 4.0f;
    // A spot on another floor is no spot.
    constexpr float kSpotMaxStepZ = 6.0f;

    // A bot of a running session: its group's leader has the session's state.
    bool InSession(Player* bot)
    {
        Group* group = bot->GetGroup();
        return group && sDungeonRouteMgr.HasState(group->GetLeaderGUID());
    }

    uint32 FightIdOf(ObjectGuid leader)
    {
        return sDungeonRouteMgr.HasState(leader) ? sDungeonRouteMgr.State(leader).fightId : 0;
    }

    char const* RoleOf(Player* p)
    {
        return PlayerbotAI::IsTank(p) ? "tank" : PlayerbotAI::IsHeal(p) ? "healer" : "dps";
    }

    // One member's cast: where it stood when the cast was first seen and when it was last seen.
    struct Dodge
    {
        uint64 bossGuid = 0;
        uint32 spellId = 0;
        uint32 bossEntry = 0;
        std::string bossName;
        uint32 castMs = 0;
        uint32 firstMs = 0;      // getMSTime() of the first sight
        uint32 lastMs = 0;
        uint32 leftAtFirst = 0;  // of the cast, at the first sight
        bool inStart = false;
        bool inLast = false;
        bool alive = true;
        bool tried = false;      // a walk was ordered
        uint8 moves = 0;
        uint8 failedSearches = 0;
        uint32 lastMoveMs = 0;
        int32 outAfterMs = -1;   // from the first sight to the first sight outside the zone after a walk order
        float startDist = 0.f, startAngle = 0.f, endDist = 0.f, endAngle = 0.f;
        std::string name, role;
        bool leader = false;
        uint64 memberGuid = 0;
        uint64 leaderGuid = 0;   // the group's leader at the first sight, whose session the event belongs to
        uint32 fightId = 0;      // the leader's fight at the first sight
    };

    // The member's closed-out casts, for the world thread.
    struct Pending
    {
        Dodge d;
        char const* outcome = "";
    };

    std::mutex g_dodgeMtx;
    std::unordered_map<uint64, Dodge> g_dodges;   // by member guid
    std::vector<Pending> g_pending;
    std::atomic<uint32> g_open{0};                // g_dodges.size(), readable without the lock

    // One reader per bot (see ConeReaderFor); the map's nodes do not move.
    std::mutex g_readersMtx;
    std::unordered_map<uint64, DungeonLead::ConeCastReader> g_readers;

    // One hazard creature on the ground: from its entering the world to its leaving it. The telemetry
    // fields are filled by the members' ticks, from the first sight of a bot of a session.
    struct HazardRec
    {
        struct Slot
        {
            uint64 guid = 0;
            uint32 lastMs = 0;       // the last sight of the member inside the damage radius
            bool wasInside = false;
            bool counted = false;
        };
        uint64 guid = 0;
        uint32 entry = 0;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 spawnMs = 0;
        float spawnX = 0.0f, spawnY = 0.0f;   // where it entered the world
        uint32 lifeMs = 0;           // set when it leaves the world
        bool seen = false;           // a bot of a session has read it
        uint32 firstMs = 0;
        uint64 leaderGuid = 0;
        uint32 fightId = 0;
        std::string name, bossName;
        float damageYd = 0.0f;
        bool arrived = false;        // it has been seen standing: any move after that is its way back
        int32 arrivedMs = -1;        // from the first sight to the first sight standing
        bool destKnown = false;
        float destX = 0.0f, destY = 0.0f;
        bool targetChosen = false;
        uint64 targetGuid = 0;
        std::string target, targetRole;
        bool targetInStart = false;
        int32 targetLeftMs = -1;     // from the first sight to the first sight of the target outside the zone
        uint8 insideAtFirst = 0;
        uint8 touched = 0;           // members seen inside the damage radius while it stood
        uint32 insideMs = 0;         // member-time seen inside the damage radius while it stood
        uint8 walks = 0;
        uint8 noSpot = 0;
        Slot slots[6];
    };

    // A member's walks for the hazard it is leaving (ConeGivenUp's counts).
    struct HazardWalk
    {
        uint64 hazardGuid = 0;
        uint8 moves = 0;
        uint8 failedSearches = 0;
        uint32 lastMoveMs = 0;
    };

    std::mutex g_hazMtx;
    std::unordered_map<uint64, HazardRec> g_hazards;        // by creature guid
    std::unordered_map<uint64, HazardWalk> g_hazardWalks;   // by member guid
    std::vector<HazardRec> g_hazardPending;
    std::atomic<uint32> g_hazOpen{0};                       // g_hazards.size(), readable without the lock
    std::atomic<uint32> g_walksOpen{0};                     // g_hazardWalks.size(), readable without the lock
    std::atomic<bool> g_hazardsFullLogged{false};
    constexpr size_t kMaxHazards = 8;
    constexpr uint32 kHazardOutboundMaxMs = 6000;   // the way out is 70 yd at most, at about 20 yd/s

    void ClosePending(Dodge const& d)
    {
        // caller holds g_dodgeMtx
        if (g_pending.size() >= kMaxPending)
            return;
        Pending p;
        p.d = d;
        p.outcome = DungeonLeadKernel::ConeOutcome(d.inStart, d.inLast, d.alive, d.tried);
        g_pending.push_back(std::move(p));
    }

    // The tick sees no cast any more: a record that is open is the cast that has ended.
    void CloseIfOpen(Player* bot)
    {
        if (!g_open.load(std::memory_order_relaxed))
            return;
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
        if (it == g_dodges.end())
            return;
        it->second.alive = bot->IsAlive();
        ClosePending(it->second);
        g_dodges.erase(it);
        g_open.store(uint32(g_dodges.size()), std::memory_order_relaxed);
    }

    // Whether the dodge has given up on a member: no open way out found, or its walk orders used up.
    // Caller holds g_dodgeMtx.
    bool GivenUpLocked(Player* bot, Dodge const& d, uint32 now)
    {
        return DungeonLeadKernel::ConeGivenUp(d.moves, d.moves ? getMSTimeDiff(d.lastMoveMs, now) : 0, d.failedSearches,
                                              bot->isMoving());
    }

    bool CanWalk(Player* bot)
    {
        // rooted, stunned, feared, confused, charmed, in flight, jumping or knocked back, charging, in a vehicle
        return !bot->HasUnitState(UNIT_STATE_LOST_CONTROL | UNIT_STATE_NOT_MOVE | UNIT_STATE_IN_FLIGHT) && !bot->IsCharmed() &&
               !bot->GetVehicle() && !bot->Unit::IsFalling();
    }

    DungeonLeadKernel::ConeFacts FactsFor(Player* bot, DungeonLead::ConeCast const& c)
    {
        DungeonLeadKernel::ConeFacts f;
        f.applies = c.applies;
        f.alive = bot->IsAlive();
        f.canMove = CanWalk(bot);
        f.inZone = DungeonLeadKernel::InConeZone(c.zone, bot->GetPositionX(), bot->GetPositionY());
        f.distToCaster = DungeonLeadKernel::ConeDistance(c.zone, bot->GetPositionX(), bot->GetPositionY());
        f.radius = c.zone.radius;
        f.leftMs = c.leftMs;
        {
            std::lock_guard<std::mutex> lock(g_dodgeMtx);
            auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
            f.givenUp = it != g_dodges.end() && GivenUpLocked(bot, it->second, getMSTime());
        }
        return f;
    }

    // The record of this member's cast: opened at the first sight, updated at every one.
    void Observe(Player* bot, DungeonLead::ConeCast const& c, DungeonLeadKernel::ConeFacts const& f)
    {
        uint32 const now = getMSTime();
        uint64 const key = bot->GetGUID().GetRawValue();
        float const angle = DungeonLeadKernel::ConeAngleDeg(c.zone, bot->GetPositionX(), bot->GetPositionY());
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto it = g_dodges.find(key);
        // a record of another cast (the boss cast again before this bot's AI saw the gap): closed out
        if (it != g_dodges.end() && (it->second.bossGuid != c.bossGuid || it->second.spellId != c.spellId ||
                                     getMSTimeDiff(it->second.lastMs, now) > 2000 ||
                                     getMSTimeDiff(it->second.firstMs, now) > c.castMs + 1500))
        {
            ClosePending(it->second);
            g_dodges.erase(it);
            it = g_dodges.end();
        }
        if (it == g_dodges.end())
        {
            Dodge d;
            d.bossGuid = c.bossGuid;
            d.bossEntry = c.bossEntry;
            d.bossName = c.bossName;
            d.spellId = c.spellId;
            d.castMs = c.castMs;
            d.firstMs = now;
            d.leftAtFirst = c.leftMs;
            d.inStart = f.inZone;
            d.startDist = f.distToCaster;
            d.startAngle = angle;
            d.name = bot->GetName();
            d.role = RoleOf(bot);
            Group* group = bot->GetGroup();
            d.leaderGuid = group ? group->GetLeaderGUID().GetRawValue() : 0;
            d.leader = d.leaderGuid == key;
            d.fightId = group ? FightIdOf(group->GetLeaderGUID()) : 0;
            d.memberGuid = key;
            it = g_dodges.emplace(key, std::move(d)).first;
        }
        Dodge& d = it->second;
        d.lastMs = now;
        d.inLast = f.inZone;
        d.alive = f.alive;
        d.endDist = f.distToCaster;
        d.endAngle = angle;
        if (d.tried && !f.inZone && d.outAfterMs < 0)
            d.outAfterMs = int32(getMSTimeDiff(d.firstMs, now));
        g_open.store(uint32(g_dodges.size()), std::memory_order_relaxed);
    }

    HazardRec::Slot& SlotFor(HazardRec& r, uint64 member)
    {
        for (HazardRec::Slot& s : r.slots)
            if (s.guid == member)
                return s;
        for (HazardRec::Slot& s : r.slots)
            if (!s.guid)
            {
                s.guid = member;
                return s;
            }
        return r.slots[5];   // a party has five members: never reached
    }

    // The first sight of a hazard creature by a bot of a session: whose fight it belongs to, and who it is
    // thrown at, which is the member nearest to the place it runs to (the group's members are read once).
    void OpenHazardRec(HazardRec& r, Player* bot, Creature* c, Creature* boss, float damageYd, bool outbound,
                       DungeonLeadKernel::HazardCircle const& zone, uint32 now)
    {
        r.seen = true;
        r.firstMs = now;
        r.damageYd = damageYd;
        r.name = c->GetName();
        r.bossName = boss ? boss->GetName() : "";
        Group* group = bot->GetGroup();
        r.leaderGuid = group ? group->GetLeaderGUID().GetRawValue() : 0;
        r.fightId = group ? FightIdOf(group->GetLeaderGUID()) : 0;
        r.targetChosen = true;
        if (!group)
            return;
        float best = 3.0f;
        Player* target = nullptr;
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
        {
            Player* member = ObjectAccessor::FindPlayer(slot.guid);
            if (!member || !member->IsInWorld() || member->GetMap() != bot->GetMap() || !member->IsAlive())
                continue;
            float const d = std::hypot(member->GetPositionX() - zone.x, member->GetPositionY() - zone.y);
            if (d < zone.r && r.insideAtFirst < 255)
                ++r.insideAtFirst;
            if (outbound && d < best)   // seen already standing: the member it was thrown at is not known
            {
                best = d;
                target = member;
            }
        }
        if (!target)
            return;
        r.targetGuid = target->GetGUID().GetRawValue();
        r.target = target->GetName();
        r.targetRole = RoleOf(target);
        r.targetInStart = best < zone.r;
        if (!r.targetInStart)
            r.targetLeftMs = 0;
    }

    // The hazards on the bot's map, as the zones to leave this tick (see DungeonLeadKernel::HazardField): the place
    // a creature runs to while it is on its way, its own place once it stands, and the boss it came from.
    void ReadHazards(Player* bot, Map* map, DungeonLead::ConeCast& out)
    {
        if (!g_hazOpen.load(std::memory_order_relaxed))
            return;
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_hazMtx);
        for (auto& entry : g_hazards)
        {
            HazardRec& r = entry.second;
            if (r.mapId != map->GetId() || r.instanceId != map->GetInstanceId() ||
                getMSTimeDiff(r.spawnMs, now) > DungeonLeadKernel::kHazardMaxLifeMs)
                continue;
            Creature* c = ObjectAccessor::GetCreature(*bot, ObjectGuid(entry.first));
            DungeonLeadKernel::HazardCreature const* def = DungeonLeadKernel::FindHazardCreature(r.mapId, r.entry);
            if (!c || !def || !c->IsInWorld() || !c->IsAlive())
                continue;
            float const radiusYd = def->RadiusYd(map->IsHeroic());
            TempSummon* summon = c->ToTempSummon();
            Creature* boss = summon && summon->GetSummonerGUID() ? ObjectAccessor::GetCreature(*c, summon->GetSummonerGUID()) : nullptr;
            bool const moving = !c->movespline->Finalized();
            // it has stood and moves again: its way back to the boss, which is no zone (the boss's own area would
            // become one, and the party would be pulled off the boss for it)
            if (moving && r.arrived)
                continue;
            // never seen standing, and moving for longer than its way out takes: it is on its way back
            if (moving && !r.arrived && getMSTimeDiff(r.spawnMs, now) > kHazardOutboundMaxMs)
                continue;
            if (!moving && !r.arrived)
            {
                r.arrived = true;
                r.arrivedMs = r.seen ? int32(getMSTimeDiff(r.firstMs, now)) : 0;
            }
            bool const outbound = moving && !r.arrived;
            float cx = c->GetPositionX(), cy = c->GetPositionY();
            if (outbound)
            {
                if (!r.destKnown)
                {
                    G3D::Vector3 const dest = c->movespline->FinalDestination();
                    r.destX = dest.x;
                    r.destY = dest.y;
                    r.destKnown = true;
                }
                cx = r.destX;
                cy = r.destY;
            }
            DungeonLeadKernel::HazardCircle const zone = DungeonLeadKernel::MakeHazardCircle(cx, cy, radiusYd);
            if (!r.seen)
                OpenHazardRec(r, bot, c, boss, radiusYd, outbound, zone, now);
            if (!out.hazardOn)
            {
                out.hazardOn = true;
                out.hazardGuid = entry.first;
                out.hazardOutbound = outbound;
                out.hazardX = cx;
                out.hazardY = cy;
                out.hazardDamageYd = radiusYd;
            }
            DungeonLeadKernel::AddHazardCircle(out.hazard, zone);
            if (outbound && !out.hazard.hasPath)
            {
                // its way out: the spots on it are tried last
                out.hazard.hasPath = true;
                out.hazard.pathX0 = r.spawnX;
                out.hazard.pathY0 = r.spawnY;
                out.hazard.pathX1 = cx;
                out.hazard.pathY1 = cy;
                out.hazard.pathR = zone.r;
            }
            if (boss && !out.hazard.bossKnown)
            {
                out.hazard.bossKnown = true;
                out.hazard.bossX = boss->GetPositionX();
                out.hazard.bossY = boss->GetPositionY();
                out.bossMeleeYd = boss->GetMeleeRange(bot);
            }
        }
    }

    // The member's sight of the hazard it reads: whether the member the creature was thrown at has left the zone, and
    // how long members stood inside the damage radius while the creature stood.
    void ObserveHazard(Player* bot, DungeonLead::ConeCast const& c)
    {
        uint32 const now = getMSTime();
        uint64 const key = bot->GetGUID().GetRawValue();
        float const px = bot->GetPositionX(), py = bot->GetPositionY();
        std::lock_guard<std::mutex> lock(g_hazMtx);
        auto const it = g_hazards.find(c.hazardGuid);
        if (it == g_hazards.end())
            return;
        HazardRec& r = it->second;
        if (r.targetGuid == key && r.targetLeftMs < 0 && !DungeonLeadKernel::InHazardField(c.hazard, px, py))
            r.targetLeftMs = int32(getMSTimeDiff(r.firstMs, now));
        if (c.hazardOutbound)
            return;
        HazardRec::Slot& slot = SlotFor(r, key);
        if (DungeonLeadKernel::InHazardDamage(c.hazardX, c.hazardY, c.hazardDamageYd, px, py))
        {
            if (slot.wasInside)
                r.insideMs += DungeonLeadKernel::HazardExposureMs(getMSTimeDiff(slot.lastMs, now));
            if (!slot.counted)
            {
                slot.counted = true;
                if (r.touched < 255)
                    ++r.touched;
            }
            slot.wasInside = true;
            slot.lastMs = now;
        }
        else
            slot.wasInside = false;
    }

    // The member's walk record for this hazard (a new one when the hazard is another). Caller holds g_hazMtx.
    HazardWalk& WalkFor(uint64 member, uint64 hazardGuid)
    {
        HazardWalk& w = g_hazardWalks[member];
        g_walksOpen.store(uint32(g_hazardWalks.size()), std::memory_order_relaxed);
        if (w.hazardGuid != hazardGuid)
        {
            w = HazardWalk();
            w.hazardGuid = hazardGuid;
        }
        return w;
    }

    // No hazard on the ground any more: the member's walk records go.
    void ClearHazardWalk(Player* bot)
    {
        if (!g_walksOpen.load(std::memory_order_relaxed))
            return;
        std::lock_guard<std::mutex> lock(g_hazMtx);
        g_hazardWalks.erase(bot->GetGUID().GetRawValue());
        g_walksOpen.store(uint32(g_hazardWalks.size()), std::memory_order_relaxed);
    }

    DungeonLeadKernel::HazardFacts HazardFactsFor(Player* bot, DungeonLead::ConeCast const& c)
    {
        DungeonLeadKernel::HazardFacts f;
        f.applies = c.hazardOn;
        f.alive = bot->IsAlive();
        f.canMove = CanWalk(bot);
        f.edgeDist = DungeonLeadKernel::HazardEdgeDistance(c.hazard, bot->GetPositionX(), bot->GetPositionY());
        f.inside = f.edgeDist < 0.0f;
        std::lock_guard<std::mutex> lock(g_hazMtx);
        auto const it = g_hazardWalks.find(bot->GetGUID().GetRawValue());
        f.givenUp = it != g_hazardWalks.end() && it->second.hazardGuid == c.hazardGuid &&
                    DungeonLeadKernel::ConeGivenUp(it->second.moves,
                                                   it->second.moves ? getMSTimeDiff(it->second.lastMoveMs, getMSTime()) : 0,
                                                   it->second.failedSearches, bot->isMoving());
        return f;
    }

    // The ground under a spot, or INVALID_HEIGHT.
    float GroundAt(Player* bot, float x, float y)
    {
        Map* map = bot->GetMap();
        if (!map)
            return INVALID_HEIGHT;
        float const z = map->GetHeight(bot->GetPhaseMask(), x, y, bot->GetPositionZ() + 2.0f);
        if (z <= INVALID_HEIGHT + 1.0f || std::fabs(z - bot->GetPositionZ()) > kSpotMaxStepZ)
            return INVALID_HEIGHT;
        return z;
    }

    // Whether a cast time of the action would stop a walk: the bot's own cast of a spell with a cast time,
    // by the spell the action casts (also for the actions that name a target, like a heal on a party member).
    bool TakesCastTime(PlayerbotAI* botAI, Action* action)
    {
        CastSpellAction* cast = dynamic_cast<CastSpellAction*>(action);
        if (!cast)
            return false;
        uint32 const spellId = botAI->GetAiObjectContext()->GetValue<uint32>("spell id", cast->getSpell())->Get();
        SpellInfo const* info = spellId ? sSpellMgr->GetSpellInfo(spellId) : nullptr;
        return info && info->CalcCastTime(botAI->GetBot()) != 0;
    }

    // The zone of a named cast: the cone of the spell's own target type and radius, from the caster.
    ConeZone ZoneOf(Unit* caster, SpellInfo const* info)
    {
        uint32 targetType = 0;
        float radius = 0.0f;
        for (SpellEffectInfo const& effect : info->Effects)
        {
            if (!effect.IsEffect())
                continue;
            for (uint32 t : {uint32(effect.TargetA.GetTarget()), uint32(effect.TargetB.GetTarget())})
                if (t == 24 || t == 54 || t == 104)
                {
                    targetType = t;
                    radius = effect.CalcRadius(caster);
                    break;
                }
            if (targetType)
                break;
        }
        if (radius <= 0.0f)
            radius = 10.0f;  // a named spell whose data say no cone: the reach of Smash
        // the cast's own cone angle, as the core takes it
        SpellCone const* row = sSpellMgr->GetSpellCone(info->Id);
        float const degrees = DungeonLeadKernel::ConeDegreesFor(targetType, row ? int(row->cone_degrees) : 0);
        return DungeonLeadKernel::MakeConeZone(caster->GetPositionX(), caster->GetPositionY(), caster->GetOrientation(),
                                               radius, degrees);
    }

    // The named cast the creature is in the middle of preparing, or null.
    Spell* NamedCastOf(Creature* c, uint32 mode, uint32 mapId)
    {
        if (!c || !c->IsAlive() || !c->HasUnitState(UNIT_STATE_CASTING))
            return nullptr;
        Spell* spell = c->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!spell || spell->getState() != SPELL_STATE_PREPARING || !spell->GetSpellInfo())
            return nullptr;
        return DungeonLeadKernel::ConeCastApplies(mode, mapId, spell->GetSpellInfo()->Id) ? spell : nullptr;
    }

    // Among the units this player is in combat with.
    Creature* NamedCasterAmong(Player* who, uint32 mode, uint32 mapId, Spell*& spell)
    {
        for (auto const& entry : who->GetCombatManager().GetPvECombatRefs())
        {
            Unit* other = entry.second->GetOther(who);
            Creature* c = other ? other->ToCreature() : nullptr;
            if (Spell* s = NamedCastOf(c, mode, mapId))
            {
                spell = s;
                return c;
            }
        }
        return nullptr;
    }
}

DungeonLead::ConeCastReader& DungeonLead::ConeReaderFor(Player* bot)
{
    std::lock_guard<std::mutex> lock(g_readersMtx);
    return g_readers[bot->GetGUID().GetRawValue()];
}

DungeonLead::ConeCast const& DungeonLead::ConeCastReader::Get(PlayerbotAI* botAI)
{
    uint32 const now = getMSTime();
    if (m_read && getMSTimeDiff(m_readAt, now) < kReadTtlMs)
        return m_cast;
    m_read = true;
    m_readAt = now;
    m_cast = ConeCast();

    // the cheap questions first: the switch, the bot, the map
    uint32 const mode = sDungeonLeadConfig.dungeonLeadConeDodge;
    Player* bot = botAI->GetBot();
    if (mode == DungeonLeadKernel::kConeDodgeOff || !bot || !bot->IsAlive() || !bot->IsInCombat())
        return m_cast;
    Map* map = bot->GetMap();
    if (!map || !(DungeonLeadKernel::ConeMapHasNamedCast(map->GetId()) || DungeonLeadKernel::HazardMapHas(map->GetId())))
        return m_cast;
    // never for a real player's character or a simulated player
    if (!DungeonLead::IsBotActor(bot) || !InSession(bot))
        return m_cast;

    // the ground hazards of the map (none, and no lock taken, unless one is on the ground)
    ReadHazards(bot, map, m_cast);

    // the caster is among the units the bot, or else someone of its group, is in combat with
    Spell* spell = nullptr;
    Creature* boss = NamedCasterAmong(bot, mode, map->GetId(), spell);
    if (!boss)
        if (Group* group = bot->GetGroup())
            for (Group::MemberSlot const& slot : group->GetMemberSlots())
            {
                Player* member = slot.guid == bot->GetGUID() ? nullptr : ObjectAccessor::FindPlayer(slot.guid);
                if (!member || !member->IsInWorld() || member->GetMap() != map || !member->IsAlive())
                    continue;
                boss = NamedCasterAmong(member, mode, map->GetId(), spell);
                if (boss)
                    break;
            }
    if (!boss || !spell)
        return m_cast;

    SpellInfo const* info = spell->GetSpellInfo();
    m_cast.applies = true;
    m_cast.bossGuid = boss->GetGUID().GetRawValue();
    m_cast.bossEntry = boss->GetEntry();
    m_cast.bossName = boss->GetName();
    m_cast.spellId = info->Id;
    m_cast.castMs = uint32(std::max<int32>(0, spell->GetCastTime()));
    m_cast.leftMs = uint32(std::max<int32>(0, spell->GetCastTimeRemaining()));
    m_cast.zone = ZoneOf(boss, info);
    return m_cast;
}

std::vector<NextAction> DungeonLeadConeDodgeStrategy::getDefaultActions()
{
    // above everything a class does in a fight, like mod-playerbots' own `avoid aoe`
    return {NextAction("dungeon lead cone dodge", ACTION_EMERGENCY)};
}

void DungeonLeadConeDodgeStrategy::InitMultipliers(std::vector<Multiplier*>& multipliers)
{
    multipliers.push_back(new DungeonLeadConeDodgeMultiplier(botAI));
}

DungeonLead::ConeCastReader& DungeonLeadConeDodgeAction::Reader()
{
    if (!m_reader)
        m_reader = &DungeonLead::ConeReaderFor(botAI->GetBot());
    return *m_reader;
}

bool DungeonLeadConeDodgeAction::isUseful()
{
    Player* bot = botAI->GetBot();
    DungeonLead::ConeCast const& cast = Reader().Get(botAI);
    if (!cast.applies)
        CloseIfOpen(bot);
    if (!cast.hazardOn)
        ClearHazardWalk(bot);
    if (!cast.applies && !cast.hazardOn)
        return false;
    DungeonLeadKernel::ConeAct coneAct = DungeonLeadKernel::ConeAct::None;
    if (cast.applies)
    {
        DungeonLeadKernel::ConeFacts facts = FactsFor(bot, cast);
        Observe(bot, cast, facts);
        facts.givenUp = FactsFor(bot, cast).givenUp;
        bool const channelling = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL) != nullptr;
        coneAct = DungeonLeadKernel::DecideConeAct(facts, channelling);
    }
    DungeonLeadKernel::HazardStep hazardStep = DungeonLeadKernel::HazardStep::Nothing;
    if (cast.hazardOn)
    {
        ObserveHazard(bot, cast);
        hazardStep = DungeonLeadKernel::DecideHazardStep(HazardFactsFor(bot, cast));
    }
    bool const coneLeave = coneAct != DungeonLeadKernel::ConeAct::None;
    bool const hazardLeave = hazardStep == DungeonLeadKernel::HazardStep::Leave;
    if (!coneLeave && !hazardLeave)
        return false;
    // a walk that was ordered a moment ago is on its way
    uint32 const now = getMSTime();
    uint64 const key = bot->GetGUID().GetRawValue();
    if (coneLeave)
    {
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto const it = g_dodges.find(key);
        if (it == g_dodges.end() || !it->second.moves ||
            getMSTimeDiff(it->second.lastMoveMs, now) >= DungeonLeadKernel::kConeMoveRepeatMs)
            return true;
    }
    if (hazardLeave)
    {
        std::lock_guard<std::mutex> lock(g_hazMtx);
        auto const it = g_hazardWalks.find(key);
        if (it == g_hazardWalks.end() || it->second.hazardGuid != cast.hazardGuid || !it->second.moves ||
            getMSTimeDiff(it->second.lastMoveMs, now) >= DungeonLeadKernel::kConeMoveRepeatMs)
            return true;
    }
    return false;
}

bool DungeonLead::AvoidingArea(Player* bot)
{
    uint64 const key = bot->GetGUID().GetRawValue();
    uint32 const now = getMSTime();
    if (g_open.load(std::memory_order_relaxed))
    {
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto const it = g_dodges.find(key);
        if (it != g_dodges.end() && it->second.tried && getMSTimeDiff(it->second.lastMoveMs, now) < kAvoidWalkLiveMs)
            return true;
    }
    if (g_walksOpen.load(std::memory_order_relaxed))
    {
        std::lock_guard<std::mutex> lock(g_hazMtx);
        auto const it = g_hazardWalks.find(key);
        if (it != g_hazardWalks.end() && it->second.moves && getMSTimeDiff(it->second.lastMoveMs, now) < kAvoidWalkLiveMs)
            return true;
    }
    return false;
}

bool DungeonLeadConeDodgeAction::Execute(Event /*event*/)
{
    Player* bot = botAI->GetBot();
    DungeonLead::ConeCast const& cast = Reader().Get(botAI);
    if (!cast.applies && !cast.hazardOn)
        return false;
    bool const channelling = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL) != nullptr;
    DungeonLeadKernel::ConeAct const act =
        cast.applies ? DungeonLeadKernel::DecideConeAct(FactsFor(bot, cast), channelling) : DungeonLeadKernel::ConeAct::None;
    bool const coneLeave = act != DungeonLeadKernel::ConeAct::None;
    bool const hazardLeave =
        cast.hazardOn && DungeonLeadKernel::DecideHazardStep(HazardFactsFor(bot, cast)) == DungeonLeadKernel::HazardStep::Leave;
    if (!coneLeave && !hazardLeave)
        return false;
    float const px = bot->GetPositionX(), py = bot->GetPositionY();
    // a tank keeps the boss on it: only a spot the boss still reaches is one it moves to out of a hazard
    float const maxBossDist = hazardLeave && PlayerbotAI::IsTank(bot) ? DungeonLeadKernel::HazardTankReachYd(cast.bossMeleeYd) : 0.0f;
    uint64 const key = bot->GetGUID().GetRawValue();
    float const floorZ = DungeonLead::SpotCheck::FloorZ(bot);
    for (DungeonLeadKernel::ConePoint const& spot :
         DungeonLeadKernel::DodgeCandidates(cast.applies ? &cast.zone : nullptr, coneLeave, cast.hazard, hazardLeave, px, py, maxBossDist))
    {
        float const z = GroundAt(bot, spot.x, spot.y);
        if (z <= INVALID_HEIGHT)
            continue;
        // not on a rail's top or a ledge too thin to stand on: the next place
        if (!DungeonLead::SpotCheck::Ok(bot, spot.x, spot.y, z, floorZ))
            continue;
        PathGenerator path(bot);
        path.CalculatePath(spot.x, spot.y, z);
        PathType const type = path.GetPathType();
        if (type & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY | PATHFIND_INCOMPLETE))
            continue;
        float const straight = std::hypot(spot.x - px, spot.y - py);
        if (path.getPathLength() > straight * kPathSlackFactor + kPathSlackYd)
            continue;
        // a channel holds up a walk order that would still count as sent: the channel ends first
        if (bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
            bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        if (bot->IsSitState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);
        bot->GetMotionMaster()->MovePoint(kDodgePointId, spot.x, spot.y, z, FORCED_MOVEMENT_NONE, 0.0f, 0.0f, true, true);
        if (coneLeave)
        {
            std::lock_guard<std::mutex> lock(g_dodgeMtx);
            auto const it = g_dodges.find(key);
            if (it != g_dodges.end())
            {
                it->second.tried = true;
                ++it->second.moves;
                it->second.lastMoveMs = getMSTime();
            }
        }
        if (hazardLeave)
        {
            std::lock_guard<std::mutex> lock(g_hazMtx);
            HazardWalk& w = WalkFor(key, cast.hazardGuid);
            ++w.moves;
            w.lastMoveMs = getMSTime();
            auto const it = g_hazards.find(cast.hazardGuid);
            if (it != g_hazards.end() && it->second.walks < 255)
                ++it->second.walks;
        }
        return true;
    }
    // no open way out: counted, and after kConeMaxSearches the member is the class AI's again
    if (coneLeave)
    {
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto const it = g_dodges.find(key);
        if (it != g_dodges.end() && it->second.failedSearches < 255)
            ++it->second.failedSearches;
    }
    if (hazardLeave)
    {
        std::lock_guard<std::mutex> lock(g_hazMtx);
        HazardWalk& w = WalkFor(key, cast.hazardGuid);
        if (w.failedSearches < 255)
            ++w.failedSearches;
        auto const it = g_hazards.find(cast.hazardGuid);
        if (w.failedSearches == DungeonLeadKernel::kConeMaxSearches && it != g_hazards.end() && it->second.noSpot < 255)
            ++it->second.noSpot;   // the member is given up on: no open spot for it
    }
    return false;
}

float DungeonLeadConeDodgeMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;
    if (!m_reader)
        m_reader = &DungeonLead::ConeReaderFor(botAI->GetBot());
    DungeonLead::ConeCast const& cast = m_reader->Get(botAI);
    if (!cast.applies && !cast.hazardOn)
        return 1.0f;
    Player* bot = botAI->GetBot();
    std::string const name = action->getName();
    DungeonLeadKernel::ConeActionKind kind;
    kind.upstreamDodge = DungeonLeadKernel::IsUpstreamConeDodge(name);
    kind.movement = dynamic_cast<MovementAction*>(action) != nullptr;
    kind.gapCloser = DungeonLeadKernel::IsGapCloserAction(name);
    if (cast.applies)
    {
        kind.timedCast = TakesCastTime(botAI, action);
        if (DungeonLeadKernel::ConeBlocksAction(FactsFor(bot, cast), kind, bot->isMoving()))
            return 0.0f;
    }
    // the hazard keeps movement from a member, never a cast: the upstream tank dodge is the cone's alone
    kind.upstreamDodge = false;
    if (cast.hazardOn && DungeonLeadKernel::HazardBlocksAction(HazardFactsFor(bot, cast), kind))
        return 0.0f;
    return 1.0f;
}

namespace
{
    void FlushHazardEvents()
    {
        std::vector<HazardRec> out;
        {
            std::lock_guard<std::mutex> lock(g_hazMtx);
            if (g_hazardPending.empty())
                return;
            out.swap(g_hazardPending);
        }
        for (HazardRec const& r : out)
        {
            Player* leader = ObjectAccessor::FindPlayer(ObjectGuid(r.leaderGuid));
            PlayerbotAI* leaderAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
            if (!leaderAI)
                continue;
            bool const inTime = r.targetGuid && r.targetLeftMs >= 0 && (r.arrivedMs < 0 || r.targetLeftMs <= r.arrivedMs);
            DungeonLead::RecordEventV2(
                leaderAI, "ground_hazard",
                DungeonLeadKernel::JsonLine()
                    .Num("fight_id", r.fightId)
                    .Str("name", r.name)
                    .Str("boss", r.bossName)
                    .Num("entry", r.entry)
                    .Num("life_ms", r.lifeMs)
                    .Num("arrived_ms", r.arrivedMs)
                    .Str("target", r.target)
                    .Str("target_role", r.targetRole)
                    .Bool("target_in_start", r.targetInStart)
                    .Num("target_left_ms", r.targetLeftMs)
                    .Bool("target_in_time", inTime)
                    .Num("inside_at_first", uint32_t(r.insideAtFirst))
                    .Num("members_inside", uint32_t(r.touched))
                    .Num("inside_ms", r.insideMs)
                    .Num("walks", uint32_t(r.walks))
                    .Num("no_spot", uint32_t(r.noSpot))
                    .Done());
        }
    }
}

void DungeonLead::FlushConeDodgeEvents()
{
    FlushHazardEvents();
    std::vector<Pending> out;
    {
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        if (g_dodges.empty() && g_pending.empty())
            return;
        uint32 const now = getMSTime();
        for (auto it = g_dodges.begin(); it != g_dodges.end();)
        {
            if (getMSTimeDiff(it->second.lastMs, now) > kStaleMs)
            {
                // not seen since: it died or left the map
                Player* member = ObjectAccessor::FindPlayer(ObjectGuid(it->first));
                it->second.alive = member && member->IsAlive();
                ClosePending(it->second);
                it = g_dodges.erase(it);
            }
            else
                ++it;
        }
        g_open.store(uint32(g_dodges.size()), std::memory_order_relaxed);
        out.swap(g_pending);
    }
    for (Pending const& p : out)
    {
        Dodge const& d = p.d;
        Player* leader = ObjectAccessor::FindPlayer(ObjectGuid(d.leaderGuid));
        PlayerbotAI* leaderAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
        if (!leaderAI)
            continue;
        DungeonLead::RecordEventV2(
            leaderAI, "cone_dodge",
            DungeonLeadKernel::JsonLine()
                .Num("fight_id", d.fightId)
                .Str("name", d.name)
                .Str("role", d.role)
                .Bool("leader", d.leader)
                .Str("boss", d.bossName)
                .Num("entry", d.bossEntry)
                .Num("spell_id", d.spellId)
                .Num("cast_ms", d.castMs)
                .Num("left_ms", d.leftAtFirst)
                .Bool("in_zone_start", d.inStart)
                .Bool("in_zone_end", d.inLast)
                .Bool("tried", d.tried)
                .Num("moves", uint32_t(d.moves))
                .Num("out_after_ms", d.outAfterMs)
                .Num("dist_start", d.startDist)
                .Num("angle_start", d.startAngle)
                .Num("dist_end", d.endDist)
                .Num("angle_end", d.endAngle)
                .Str("outcome", p.outcome)
                .Done());
    }
}

namespace
{
    // The moment the boss starts a named cast: a member of a session that is in the zone and in the middle
    // of a cast or a channel has it stopped. A bot that is preparing a cast does not reach its engine
    // (PlayerbotAI::UpdateAI waits for the cast), so nothing else could. The hook runs on the map thread
    // that updates the boss, the thread of every bot of that map; RequestSpellInterrupt only sets the
    // bot's flag, which its next tick acts on (mod-playerbots' own encounter scripts call it the same way).
    class DungeonLeadConeSpellScript : public AllSpellScript
    {
    public:
        DungeonLeadConeSpellScript() : AllSpellScript("DungeonLeadConeSpellScript", {ALLSPELLHOOK_ON_PREPARE}) {}

        void OnSpellPrepare(Spell* /*spell*/, Unit* caster, SpellInfo const* info) override
        {
            // the cheapest questions first: this hook is called for every spell of the server
            if (!info || !DungeonLeadKernel::IsNamedConeSpell(info->Id) || !caster)
                return;
            uint32 const mode = sDungeonLeadConfig.dungeonLeadConeDodge;
            Map* map = caster->GetMap();
            if (!map || !DungeonLeadKernel::ConeCastApplies(mode, map->GetId(), info->Id))
                return;
            ConeZone const zone = ZoneOf(caster, info);
            Spell* spell = caster->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            uint32 const castMs = spell ? uint32(std::max<int32>(0, spell->GetCastTime())) : 0;
            Map::PlayerList const& players = map->GetPlayers();
            for (Map::PlayerList::const_iterator it = players.begin(); it != players.end(); ++it)
            {
                Player* player = it->GetSource();
                if (!player || !player->IsAlive() || !player->IsInCombat())
                    continue;
                bool const casting = (player->GetCurrentSpell(CURRENT_GENERIC_SPELL) &&
                                      player->GetCurrentSpell(CURRENT_GENERIC_SPELL)->getState() == SPELL_STATE_PREPARING) ||
                                     player->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
                if (!casting)
                    continue;
                PlayerbotAI* botAI = GET_PLAYERBOT_AI(player);
                if (!botAI || !botAI->HasStrategy("dungeon lead dodge", BOT_STATE_COMBAT) || !DungeonLead::IsBotActor(player) ||
                    !InSession(player))
                    continue;
                DungeonLeadKernel::ConeFacts f;
                f.applies = true;
                f.alive = true;
                f.canMove = CanWalk(player);
                f.inZone = DungeonLeadKernel::InConeZone(zone, player->GetPositionX(), player->GetPositionY());
                f.distToCaster = DungeonLeadKernel::ConeDistance(zone, player->GetPositionX(), player->GetPositionY());
                f.radius = zone.radius;
                f.leftMs = castMs;
                if (DungeonLeadKernel::ConeInterruptsAtPrepare(f, casting))
                    botAI->RequestSpellInterrupt();
            }
        }
    };
}

namespace
{
    // The hazard creatures of the maps that have any, while they are in the world: the ticks of the bots find them
    // here, without a search of the grid. The hook is called for every creature that enters or leaves the world, so
    // the first question is the cheapest one.
    class DungeonLeadHazardCreatureScript : public AllCreatureScript
    {
    public:
        DungeonLeadHazardCreatureScript() : AllCreatureScript("DungeonLeadHazardCreatureScript") {}

        void OnCreatureAddWorld(Creature* creature) override
        {
            if (!creature || sDungeonLeadConfig.dungeonLeadConeDodge == DungeonLeadKernel::kConeDodgeOff ||
                !DungeonLeadKernel::FindHazardCreature(creature->GetMapId(), creature->GetEntry()))
                return;
            std::lock_guard<std::mutex> lock(g_hazMtx);
            if (g_hazards.size() >= kMaxHazards)
            {
                if (!g_hazardsFullLogged.exchange(true))
                    LOG_WARN("playerbots", "[DungeonLead] ground hazard list full ({}): further hazard creatures are not tracked",
                             uint32(kMaxHazards));
                return;
            }
            HazardRec r;
            r.guid = creature->GetGUID().GetRawValue();
            r.entry = creature->GetEntry();
            r.mapId = creature->GetMapId();
            r.instanceId = creature->GetInstanceId();
            r.spawnMs = getMSTime();
            r.spawnX = creature->GetPositionX();
            r.spawnY = creature->GetPositionY();
            g_hazards[r.guid] = std::move(r);
            g_hazOpen.store(uint32(g_hazards.size()), std::memory_order_relaxed);
        }

        void OnCreatureRemoveWorld(Creature* creature) override
        {
            if (!g_hazOpen.load(std::memory_order_relaxed) || !creature)
                return;
            std::lock_guard<std::mutex> lock(g_hazMtx);
            auto const it = g_hazards.find(creature->GetGUID().GetRawValue());
            if (it == g_hazards.end())
                return;
            HazardRec& r = it->second;
            uint64 const gone = r.guid;
            r.lifeMs = getMSTimeDiff(r.spawnMs, getMSTime());
            if (r.seen && r.leaderGuid && g_hazardPending.size() < kMaxPending)
                g_hazardPending.push_back(std::move(r));
            g_hazards.erase(it);
            // Walks for this hazard end with it, also for members that never tick again.
            for (auto w = g_hazardWalks.begin(); w != g_hazardWalks.end();)
                w = w->second.hazardGuid == gone ? g_hazardWalks.erase(w) : std::next(w);
            g_walksOpen.store(uint32(g_hazardWalks.size()), std::memory_order_relaxed);
            g_hazardsFullLogged.store(false, std::memory_order_relaxed);
            g_hazOpen.store(uint32(g_hazards.size()), std::memory_order_relaxed);
        }
    };
}

void DungeonLead::AddConeDodgeScripts()
{
    new DungeonLeadConeSpellScript();
    new DungeonLeadHazardCreatureScript();
}
