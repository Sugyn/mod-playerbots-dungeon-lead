/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonDryGroundLive.h
 *
 * The way out of the water: the nearest dry ground for a unit that is in or under the water, from the navigation mesh
 * (the drown guard of DungeonDrownGuard.h and the run back of DungeonRunBack.cpp use it). It only reads.
 */

#ifndef MOD_DUNGEONLEAD_DRYGROUNDLIVE_H
#define MOD_DUNGEONLEAD_DRYGROUNDLIVE_H

class Player;

namespace DungeonLead
{
    // The nearest dry ground for a unit that is in or under the water: ground polygons of the navigation mesh that are no
    // water, lava or slime and not steep, the nearest one that a complete way leads to from where `p` is (`byPath` true, the way
    // is one a player can climb, DungeonLeadKernel::PathClimbable), else the nearest such polygon within 40 yards, whatever lies
    // between (`byPath` false). The spot is on the ground. False when there is none. Map thread or world thread; reads only.
    bool NearestDryGround(Player* p, float& x, float& y, float& z, bool* byPath = nullptr);
}

#endif
