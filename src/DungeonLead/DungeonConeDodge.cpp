/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// A route boss's cast frontal cone (DungeonLeadKernels.h, "A boss's cast frontal cone"). The cast is read
// from the creature in the bot's own AI tick (a map thread, the map the boss is on); what leaves the tick
// is a record per member and cast under a lock, written to the telemetry by the world thread.

#include "DungeonConeDodge.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonRouteMgr.h"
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
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

namespace
{
    using DungeonLeadKernel::ConeZone;

    // A bot's own objects read the creature at most this often.
    constexpr uint32 kReadTtlMs = 100;
    // A walk order is repeated this often while the member is still in the zone, at most this many times.
    constexpr uint32 kMoveRepeatMs = 600;
    constexpr uint8 kMaxMoves = 3;
    // The point id of the dodge's walk (MotionMaster::MovePoint).
    constexpr uint32 kDodgePointId = 0xD0D6E;
    // A cast no bot has been seen in for this long is closed out by the world thread.
    constexpr uint32 kStaleMs = 12000;
    constexpr size_t kMaxPending = 512;
    // The candidate's way must not be much longer than the straight line.
    constexpr float kPathSlackFactor = 2.0f;
    constexpr float kPathSlackYd = 4.0f;
    // A spot on another floor is no spot.
    constexpr float kSpotMaxStepZ = 6.0f;

    // The boss entries of the routes of a map, both difficulties (the route table is read-only after
    // it is loaded; the cache has its own lock because map threads ask).
    std::mutex g_entriesMtx;
    std::unordered_map<uint32, std::set<uint32>> g_bossEntries;

    bool IsRouteBoss(uint32 mapId, uint32 entry)
    {
        {
            std::lock_guard<std::mutex> lock(g_entriesMtx);
            auto const it = g_bossEntries.find(mapId);
            if (it != g_bossEntries.end())
                return it->second.count(entry) != 0;
        }
        std::set<uint32> entries;
        for (uint32 difficulty : {0u, 1u})
            for (DungeonRoute const* route : sDungeonRouteMgr.GetByMap(mapId, difficulty))
                for (DungeonRouteStep const& step : route->steps)
                    if (step.entry && step.NodeType() == DungeonRouteNodeType::Boss)
                        entries.insert(step.entry);
        std::lock_guard<std::mutex> lock(g_entriesMtx);
        return (g_bossEntries[mapId] = std::move(entries)).count(entry) != 0;
    }

    // A bot of a running session: its group's leader has the session's state.
    bool InSession(Player* bot)
    {
        Group* group = bot->GetGroup();
        return group && sDungeonRouteMgr.HasState(group->GetLeaderGUID());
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
        uint32 lastMoveMs = 0;
        int32 outAfterMs = -1;   // from the first sight to the first sight outside the zone after a walk order
        float startDist = 0.f, startAngle = 0.f, endDist = 0.f, endAngle = 0.f;
        std::string name, role;
        bool leader = false;
        uint64 memberGuid = 0;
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

    DungeonLeadKernel::ConeFacts FactsFor(Player* bot, DungeonLead::ConeCast const& c)
    {
        DungeonLeadKernel::ConeFacts f;
        f.applies = c.applies;
        f.alive = bot->IsAlive();
        f.canMove = !bot->HasUnitState(UNIT_STATE_ROOT | UNIT_STATE_STUNNED | UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING) &&
                    !bot->IsCharmed() && !bot->IsInFlight();
        f.inZone = DungeonLeadKernel::InConeZone(c.zone, bot->GetPositionX(), bot->GetPositionY());
        f.distToCaster = DungeonLeadKernel::ConeDistance(c.zone, bot->GetPositionX(), bot->GetPositionY());
        f.radius = c.zone.radius;
        f.leftMs = c.leftMs;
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
            d.leader = bot->GetGroup() && bot->GetGroup()->GetLeaderGUID() == bot->GetGUID();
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

    // Whether a cast time of the action would stop a walk: the bot's own cast of a spell with a cast time.
    bool TakesCastTime(PlayerbotAI* botAI, Action* action)
    {
        if (!dynamic_cast<CastSpellAction*>(action))
            return false;
        uint32 const spellId = botAI->GetAiObjectContext()->GetValue<uint32>("spell id", action->getName())->Get();
        SpellInfo const* info = spellId ? sSpellMgr->GetSpellInfo(spellId) : nullptr;
        return info && info->CalcCastTime(botAI->GetBot()) != 0;
    }
}

DungeonLead::ConeCast const& DungeonLead::ConeCastReader::Get(PlayerbotAI* botAI)
{
    uint32 const now = getMSTime();
    if (m_read && getMSTimeDiff(m_readAt, now) < kReadTtlMs)
        return m_cast;
    m_read = true;
    m_readAt = now;
    m_cast = ConeCast();

    uint32 const mode = sDungeonLeadConfig.dungeonLeadConeDodge;
    Player* bot = botAI->GetBot();
    if (mode == DungeonLeadKernel::kConeDodgeOff || !bot || !bot->IsAlive() || !bot->IsInCombat())
        return m_cast;
    Map* map = bot->GetMap();
    if (!map || !map->IsDungeon())
        return m_cast;

    GuidVector const targets = botAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets no los")->Get();
    for (ObjectGuid const& guid : targets)
    {
        Unit* unit = botAI->GetUnit(guid);
        Creature* boss = unit ? unit->ToCreature() : nullptr;
        if (!boss || !boss->IsAlive() || !boss->HasUnitState(UNIT_STATE_CASTING))
            continue;
        Spell* spell = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!spell || spell->getState() != SPELL_STATE_PREPARING)
            continue;
        SpellInfo const* info = spell->GetSpellInfo();
        if (!info)
            continue;
        // the named spells first: the route lookup is only for a mode that asks for every cone cast
        bool const named = DungeonLeadKernel::IsNamedConeSpell(info->Id);
        if (!named && mode < DungeonLeadKernel::kConeDodgeAny)
            continue;

        bool coneTarget = false;
        uint32 targetType = 0;
        float radius = 0.0f;
        for (SpellEffectInfo const& effect : info->Effects)
        {
            if (!effect.IsEffect())
                continue;
            for (uint32 t : {uint32(effect.TargetA.GetTarget()), uint32(effect.TargetB.GetTarget())})
                if (t == 24 || t == 54 || t == 104)
                {
                    coneTarget = true;
                    targetType = t;
                    radius = effect.CalcRadius(boss);
                    break;
                }
            if (coneTarget)
                break;
        }
        uint32 const castMs = uint32(std::max<int32>(0, spell->GetCastTime()));
        if (!DungeonLeadKernel::ConeCastApplies(mode, IsRouteBoss(map->GetId(), boss->GetEntry()), coneTarget, info->Id,
                                                castMs))
            continue;
        if (!coneTarget || radius <= 0.0f)
            radius = 10.0f;  // a named spell whose data say no cone: the reach of Smash

        // the cast's own cone angle, as the core takes it
        SpellCone const* row = sSpellMgr->GetSpellCone(info->Id);
        float const degrees = DungeonLeadKernel::ConeDegreesFor(targetType, row ? int(row->cone_degrees) : 0);

        m_cast.applies = true;
        m_cast.bossGuid = boss->GetGUID().GetRawValue();
        m_cast.bossEntry = boss->GetEntry();
        m_cast.bossName = boss->GetName();
        m_cast.spellId = info->Id;
        m_cast.castMs = castMs;
        m_cast.leftMs = uint32(std::max<int32>(0, spell->GetCastTimeRemaining()));
        m_cast.zone = DungeonLeadKernel::MakeConeZone(boss->GetPositionX(), boss->GetPositionY(), boss->GetOrientation(),
                                                      radius, degrees);
        break;
    }
    // a session's own bots only
    if (m_cast.applies && !InSession(bot))
        m_cast = ConeCast();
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

bool DungeonLeadConeDodgeAction::isUseful()
{
    Player* bot = botAI->GetBot();
    DungeonLead::ConeCast const& cast = m_reader.Get(botAI);
    if (!cast.applies)
    {
        CloseIfOpen(bot);
        return false;
    }
    DungeonLeadKernel::ConeFacts const facts = FactsFor(bot, cast);
    Observe(bot, cast, facts);
    if (DungeonLeadKernel::DecideConeStep(facts) != DungeonLeadKernel::ConeStep::Leave)
        return false;
    // a walk that was ordered a moment ago is on its way; a member that has been sent three times is left alone
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> lock(g_dodgeMtx);
    auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
    if (it == g_dodges.end())
        return true;
    Dodge const& d = it->second;
    return d.moves < kMaxMoves && (!d.moves || getMSTimeDiff(d.lastMoveMs, now) >= kMoveRepeatMs);
}

bool DungeonLeadConeDodgeAction::Execute(Event /*event*/)
{
    Player* bot = botAI->GetBot();
    DungeonLead::ConeCast const& cast = m_reader.Get(botAI);
    if (!cast.applies)
        return false;
    float const px = bot->GetPositionX(), py = bot->GetPositionY();
    for (DungeonLeadKernel::ConePoint const& spot : DungeonLeadKernel::ConeDodgeCandidates(cast.zone, px, py))
    {
        float const z = GroundAt(bot, spot.x, spot.y);
        if (z <= INVALID_HEIGHT)
            continue;
        PathGenerator path(bot);
        path.CalculatePath(spot.x, spot.y, z);
        PathType const type = path.GetPathType();
        if (type & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY | PATHFIND_INCOMPLETE))
            continue;
        float const straight = std::hypot(spot.x - px, spot.y - py);
        if (path.getPathLength() > straight * kPathSlackFactor + kPathSlackYd)
            continue;
        if (bot->IsSitState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);
        bot->GetMotionMaster()->MovePoint(kDodgePointId, spot.x, spot.y, z, FORCED_MOVEMENT_NONE, 0.0f, 0.0f, true, true);
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
        if (it != g_dodges.end())
        {
            it->second.tried = true;
            ++it->second.moves;
            it->second.lastMoveMs = getMSTime();
        }
        return true;
    }
    return false;  // no open way out: the member is left as it is (no_spot)
}

float DungeonLeadConeDodgeMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;
    DungeonLead::ConeCast const& cast = m_reader.Get(botAI);
    if (!cast.applies)
        return 1.0f;
    std::string const name = action->getName();
    // mod-playerbots' tank dodge for Ingvar's Smash walks the tank through the boss to a spot 2 yd behind
    // it, which is inside the boss's own ring (DungeonLeadKernel::kConeRingYd); the zone's dodge replaces it
    if (name == "ingvar dodge smash" || name == "ingvar smash return")
        return 0.0f;
    Player* bot = botAI->GetBot();
    DungeonLeadKernel::ConeStep const step = DungeonLeadKernel::DecideConeStep(FactsFor(bot, cast));
    if (step == DungeonLeadKernel::ConeStep::Nothing)
        return 1.0f;
    // nothing walks the member back into the zone, or off the spot, while the boss casts
    if (dynamic_cast<MovementAction*>(action))
        return 0.0f;
    // a cast that takes time would stop the walk, so it waits until the walk is over
    if ((step == DungeonLeadKernel::ConeStep::Leave || bot->isMoving()) && TakesCastTime(botAI, action))
        return 0.0f;
    return 1.0f;
}

void DungeonLead::FlushConeDodgeEvents()
{
    std::vector<Pending> out;
    {
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        uint32 const now = getMSTime();
        for (auto it = g_dodges.begin(); it != g_dodges.end();)
        {
            if (getMSTimeDiff(it->second.lastMs, now) > kStaleMs)
            {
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
        Player* member = ObjectAccessor::FindPlayer(ObjectGuid(d.memberGuid));
        Group* group = member ? member->GetGroup() : nullptr;
        Player* leader = group ? ObjectAccessor::FindPlayer(group->GetLeaderGUID()) : nullptr;
        PlayerbotAI* leaderAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
        if (!leaderAI)
            continue;
        DungeonLead::RecordEventV2(
            leaderAI, "cone_dodge",
            DungeonLeadKernel::JsonLine()
                .Num("fight_id", uint32_t(sDungeonRouteMgr.HasState(leader->GetGUID())
                                              ? sDungeonRouteMgr.State(leader->GetGUID()).fightId
                                              : 0))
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
