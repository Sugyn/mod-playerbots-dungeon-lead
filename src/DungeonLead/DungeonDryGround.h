/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonDryGround.h
 *
 * The decision of the way out of the water (DungeonDryGroundLive.cpp builds the paths): whether a path can be
 * walked up by a player. Dependency-free, so tests/ can exercise it.
 */

#ifndef MOD_DUNGEONLEAD_DRYGROUND_H
#define MOD_DUNGEONLEAD_DRYGROUND_H

#include <cmath>
#include <cstddef>

namespace DungeonLeadKernel
{
    struct PathPoint
    {
        float x = 0.f, y = 0.f, z = 0.f;
    };

    // A path a player can walk up: no segment of more than a yard climbs steeper than kPathMaxSlope (50 degrees; rise over run), and no
    // stretch of kPathSustainRunYd of run climbs more than kPathSustainSlope of it (about 39 degrees held for that long: ground the mesh
    // calls walkable that a client does not get up). Going down is not judged.
    constexpr float kPathMaxSlope = 1.1918f;
    constexpr float kPathSustainRunYd = 8.0f;
    constexpr float kPathSustainSlope = 0.8f;
    inline bool PathClimbable(PathPoint const* pts, size_t n)
    {
        for (size_t i = 0; i + 1 < n; ++i)
        {
            float const dz = pts[i + 1].z - pts[i].z;
            if (dz <= 0.f)
                continue;
            float const run = std::hypot(pts[i + 1].x - pts[i].x, pts[i + 1].y - pts[i].y);
            if (std::hypot(run, dz) > 1.0f && dz > kPathMaxSlope * run)
                return false;
        }
        for (size_t i = 0; i + 1 < n; ++i)
        {
            float run = 0.f;
            for (size_t j = i + 1; j < n && run < kPathSustainRunYd; ++j)
            {
                run += std::hypot(pts[j].x - pts[j - 1].x, pts[j].y - pts[j - 1].y);
                if (run >= kPathSustainRunYd && pts[j].z - pts[i].z > kPathSustainSlope * run)
                    return false;
            }
        }
        return true;
    }
}

#endif
