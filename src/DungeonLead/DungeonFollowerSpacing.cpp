/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// A member's own AI (a map thread) asks for its place from the formation (the target name and the location of the follow
// action); the answer is cached per member under a lock. The world thread's pass writes the records.

#include "DungeonFollowerSpacing.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonPullController.h"
#include "DungeonRouteMgr.h"
#include "DungeonSpotCheck.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "Timer.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace DungeonLeadKernel;

namespace
{
    constexpr uint32 kTtlMs = 250;
    // the way to the place must not be much longer than the straight line
    constexpr float kPathSlackFactor = 2.0f;
    constexpr float kPathSlackYd = 4.0f;
    constexpr float kSpotMaxStepZ = 4.0f;

    struct Cached
    {
        uint32 ms = 0;
        bool ok = false;
        float x = 0.f, y = 0.f, z = 0.f;
        uint32 mapId = 0;
        uint64 holdKey = 0;  // the first unit of the pack, to tell one hold from the next
        bool told = false;
    };

    std::mutex g_mtx;
    std::unordered_map<uint64, Cached> g_spots;                // by member
    std::vector<std::pair<uint64, std::string>> g_events;     // leader, JSON

    bool Compute(PlayerbotAI* botAI, Cached& c)
    {
        Player* bot = botAI->GetBot();
        Group* group = bot->GetGroup();
        Map* map = bot->GetMap();
        if (!group || !map || !CcOpenCovers(sDungeonLeadConfig.dungeonLeadFollowerSpacing, map->IsHeroic()))
            return false;
        Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
        if (!leader || leader == bot || leader->GetMap() != map || !leader->IsAlive())
            return false;
        if (!sDungeonRouteMgr.HasState(leader->GetGUID()) || !IsActive(sDungeonRouteMgr.State(leader->GetGUID()).state))
            return false;
        std::vector<uint64_t> units;
        if (!DungeonPullController::ArrivalHoldUnits(bot, units))
            return false;

        float px = 0.f, py = 0.f;
        uint32 alive = 0;
        uint64 first = 0;
        std::vector<Unit*> pack;
        for (uint64_t guid : units)
        {
            Unit* u = botAI->GetUnit(ObjectGuid(guid));
            if (!u || !u->IsAlive())
                continue;
            px += u->GetPositionX();
            py += u->GetPositionY();
            ++alive;
            pack.push_back(u);
            if (!first)
                first = guid;
        }
        if (!alive)
            return false;
        px /= float(alive);
        py /= float(alive);

        SpacingSpot const raw = ComputeSpacingSpot(leader->GetPositionX(), leader->GetPositionY(), px, py,
                                                   float(sDungeonLeadConfig.dungeonLeadFollowerSpacingYards),
                                                   SpacingSlot(bot->GetGUID().GetRawValue()));
        // the place of the last answer stays while the hold is live, also when the pack is too near the tank for a new one
        if (SpacingKeepsOldSpot(raw.ok, c.ok, c.holdKey == first && c.mapId == map->GetId()))
            return true;
        if (!raw.ok)
            return false;
        // the place of the last answer stays while the new one is near it (one hold)
        if (c.ok && c.holdKey == first && c.mapId == map->GetId() && SpacingKeepsSpot(c.x, c.y, raw.x, raw.y))
            return true;

        // the place, or a place nearer the tank when it is on a rail's top or a ledge too thin to stand on (the party stands
        // on the deck of a walkway, and the height query of a point answers with the rail's top)
        // not toward another pack (SpacingOtherEnemyBlocks): a place nearer the tank is tried then as well
        std::vector<Unit*> others;
        GuidVector const seen = botAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets no los")->Get();
        for (ObjectGuid const& guid : seen)
        {
            Unit* u = botAI->GetUnit(guid);
            if (u && u->IsAlive() && !u->IsInCombat() && !u->IsPlayer() &&
                std::find(units.begin(), units.end(), guid.GetRawValue()) == units.end())
                others.push_back(u);
        }
        float spotX = 0.f, spotY = 0.f, z = 0.f;
        bool found = false;
        for (size_t step = 0; step < kSpotFallbackTries && !found; ++step)
        {
            SpacingSpot const at = SpotFallbackPoint(leader->GetPositionX(), leader->GetPositionY(), raw.x, raw.y, step);
            float const h = map->GetHeight(bot->GetPhaseMask(), at.x, at.y, leader->GetPositionZ() + 2.0f, true);
            if (h <= INVALID_HEIGHT || std::fabs(h - leader->GetPositionZ()) > kSpotMaxStepZ)
                continue;
            if (!DungeonLead::SpotCheck::Ok(bot, at.x, at.y, h, leader->GetPositionZ()))
                continue;
            if (std::any_of(others.begin(), others.end(), [&](Unit* u)
                            { return SpacingOtherEnemyBlocks(u->GetExactDist(at.x, at.y, h), u->GetExactDist(leader)); }))
                continue;
            if (!map->isInLineOfSight(leader->GetPositionX(), leader->GetPositionY(), leader->GetPositionZ() + 2.0f, at.x, at.y,
                                      h + 2.0f, bot->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing))
                continue;
            PathGenerator path(bot);
            path.CalculatePath(at.x, at.y, h);
            PathType const type = path.GetPathType();
            if (type & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY | PATHFIND_INCOMPLETE))
                continue;
            float const straight = std::hypot(at.x - bot->GetPositionX(), at.y - bot->GetPositionY());
            if (path.getPathLength() > straight * kPathSlackFactor + kPathSlackYd)
                continue;
            spotX = at.x;
            spotY = at.y;
            z = h;
            found = true;
        }
        if (!found)
            return false;
        c.x = spotX;
        c.y = spotY;
        c.z = z;
        c.mapId = map->GetId();
        if (c.holdKey != first)
            c.told = false;
        c.holdKey = first;
        return true;
    }
}

namespace DungeonLead::Spacing
{
    bool Spot(PlayerbotAI* botAI, WorldLocation& out)
    {
        if (!botAI || !sDungeonLeadConfig.dungeonLeadFollowerSpacing)
            return false;
        Player* bot = botAI->GetBot();
        uint64 const key = bot->GetGUID().GetRawValue();
        uint32 const now = getMSTime();
        Cached c;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_spots.find(key);
            if (it != g_spots.end())
            {
                c = it->second;
                if (getMSTimeDiff(c.ms, now) < kTtlMs)
                {
                    if (!c.ok)
                        return false;
                    out = WorldLocation(c.mapId, c.x, c.y, c.z, 0.f);
                    return true;
                }
            }
        }
        c.ok = Compute(botAI, c);
        c.ms = now;
        bool tell = false;
        if (c.ok && !c.told)
        {
            c.told = true;
            tell = true;
        }
        Group* group = bot->GetGroup();
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            g_spots[key] = c;
            if (tell && group)
            {
                if (g_events.size() > 64)
                    g_events.erase(g_events.begin());
                g_events.push_back({group->GetLeaderGUID().GetRawValue(),
                                    JsonLine()
                                        .Str("member", bot->GetName())
                                        .Num("yards", uint32(sDungeonLeadConfig.dungeonLeadFollowerSpacingYards))
                                        .Num("x", c.x)
                                        .Num("y", c.y)
                                        .Num("dist_now", bot->GetExactDist(c.x, c.y, c.z))
                                        .Done()});
            }
        }
        if (!c.ok)
            return false;
        out = WorldLocation(c.mapId, c.x, c.y, c.z, 0.f);
        return true;
    }

    void Pass(PlayerbotAI* leaderAI)
    {
        uint64 const leaderKey = leaderAI->GetBot()->GetGUID().GetRawValue();
        std::vector<std::string> mine;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (auto it = g_events.begin(); it != g_events.end();)
                if (it->first == leaderKey)
                {
                    mine.push_back(it->second);
                    it = g_events.erase(it);
                }
                else
                    ++it;
            if (g_spots.size() > 64)
                for (auto it = g_spots.begin(); it != g_spots.end();)
                    it = getMSTimeDiff(it->second.ms, getMSTime()) > 60000 ? g_spots.erase(it) : std::next(it);
        }
        for (std::string const& line : mine)
            DungeonLead::RecordEventV2(leaderAI, "follower_spacing", line);
    }
}
