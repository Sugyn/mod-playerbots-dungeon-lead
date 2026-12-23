/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonSpotCheck.h
 *
 * The live half of the standing-spot check (DungeonLeadKernel::JudgeStandingSpot and the notes there): the ring of
 * ground heights and navmesh answers around a spot that a spot picker of the module is about to send a bot to. Every
 * picker that sends a bot to a point of its own choosing asks it before the walk, so the bot does not end on the top
 * of a rail. World thread only; header-only so each picker's file carries it.
 */

#ifndef MOD_DUNGEONLEAD_SPOTCHECK_H
#define MOD_DUNGEONLEAD_SPOTCHECK_H

#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"
#include "DungeonLeadKernels.h"
#include "Group.h"
#include "Map.h"
#include "MapCollisionData.h"
#include "MapDefines.h"
#include "ObjectAccessor.h"
#include "Player.h"

#include <cmath>

namespace DungeonLead::SpotCheck
{
    // The floor of the party: where its leader stands, or where the bot itself stands when the leader is not on the map.
    inline float FloorZ(Player* bot)
    {
        if (Group* group = bot->GetGroup())
            if (Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID()))
                if (leader->GetMap() == bot->GetMap() && leader->IsAlive())
                    return leader->GetPositionZ();
        return bot->GetPositionZ();
    }

    // The verdict on the spot (x, y, z) for `bot`, against the floor height `floorZ`.
    inline DungeonLeadKernel::SpotVerdict Judge(Player* bot, float x, float y, float z, float floorZ)
    {
        Map* map = bot->GetMap();
        if (!map)
            return DungeonLeadKernel::SpotVerdict::Ok;
        dtNavMeshQuery const* query = map->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
        dtQueryFilter filter;
        filter.setIncludeFlags(NAV_GROUND | NAV_GROUND_STEEP);
        DungeonLeadKernel::SpotRingSample ring[DungeonLeadKernel::kSpotRingPoints];
        for (size_t i = 0; i < DungeonLeadKernel::kSpotRingPoints; ++i)
        {
            float dx = 0.f, dy = 0.f;
            DungeonLeadKernel::SpotRingOffset(i, DungeonLeadKernel::kSpotRingPoints, dx, dy);
            float const rx = x + dx, ry = y + dy;
            // the ground is looked for from just above the spot down, so a lower deck beside a rail shows as lower ground
            float const gz = map->GetHeight(bot->GetPhaseMask(), rx, ry, z + 0.6f, true, 3.0f);
            if (gz <= INVALID_HEIGHT + 1.0f)
                continue;
            bool walks = true;
            if (query)
            {
                float const at[3] = {ry, gz, rx};  // Detour order (y, z, x)
                float const ext[3] = {0.3f, 0.5f, 0.3f};
                dtPolyRef ref = 0;
                float nearest[3];
                query->findNearestPoly(at, ext, &filter, &ref, nearest);
                walks = ref != 0;
            }
            ring[i].walkable = walks;
            ring[i].z = gz;
        }
        return DungeonLeadKernel::JudgeStandingSpot(z, floorZ, ring, DungeonLeadKernel::kSpotRingPoints);
    }

    inline bool Ok(Player* bot, float x, float y, float z, float floorZ)
    {
        return Judge(bot, x, y, z, floorZ) == DungeonLeadKernel::SpotVerdict::Ok;
    }
}

#endif
