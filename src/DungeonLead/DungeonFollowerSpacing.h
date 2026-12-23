/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonFollowerSpacing.h
 *
 * Where the party stands while a ranged pull is on (DungeonLeadKernel::ComputeSpacingSpot and the notes there): every
 * member but the leading tank a few yards farther from the pack than the tank, so the pack's first victim is the tank.
 * The place is the formation's: the follow action of the members walks to it, nothing else moves them.
 */

#ifndef MOD_DUNGEONLEAD_FOLLOWERSPACING_H
#define MOD_DUNGEONLEAD_FOLLOWERSPACING_H

#include "Position.h"

#include <cstdint>

class PlayerbotAI;

namespace DungeonLead::Spacing
{
    // The member's place for now, or false when it follows the leader as usual (no arrival hold of a pack, the setting
    // off, the member is the leader, no safe place). Cached for a quarter of a second per member.
    bool Spot(PlayerbotAI* botAI, WorldLocation& out);

    // The records of the places that were given, written by the world thread's pass.
    void Pass(PlayerbotAI* leaderAI);
}

#endif
