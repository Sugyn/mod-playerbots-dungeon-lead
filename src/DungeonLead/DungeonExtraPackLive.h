/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonExtraPackLive.h
 *
 * The world side of DungeonExtraPack.h: reads the creatures around the unit that opens a fight and the facts of a
 * unit that joins it. Read only, bounded (one grid search per fight, kMaxNodes creatures), telemetry only.
 */

#ifndef MOD_DUNGEONLEAD_EXTRAPACKLIVE_H
#define MOD_DUNGEONLEAD_EXTRAPACKLIVE_H

#include "DungeonExtraPack.h"

class Creature;
class Player;

namespace DungeonExtraPack
{
    // Home position and formation of a creature.
    Node HomeNode(Creature* c);

    // The opener and the living hostile creatures within kScanYd of it (the opener first), at most kMaxNodes, the
    // nearest first.
    std::vector<Node> NearbyNodes(Player* bot, Creature* opener);

    // What is known of `c` as it joins a fight that opened `ms` ago; `victim` is the party member it attacks.
    JoinFacts MakeJoin(Player* bot, Creature* c, Player* victim, uint32_t ms);
}

#endif  // MOD_DUNGEONLEAD_EXTRAPACKLIVE_H
