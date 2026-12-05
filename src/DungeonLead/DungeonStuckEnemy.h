/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonStuckEnemy.h
 *
 * An enemy that holds a fight and cannot be hurt: found by its own health clock
 * (DungeonLeadKernel::EvaluateStuckEnemy), shaken by a new skull mark, and then left out of the
 * module's combat rule - or, when the route needs it, handed to the objective failure policy. The
 * decisions are in DungeonLeadKernels.h; this file gathers the facts and acts.
 */

#ifndef MOD_DUNGEONLEAD_STUCKENEMY_H
#define MOD_DUNGEONLEAD_STUCKENEMY_H

#include <cstdint>
#include <string>
#include <vector>

class PlayerbotAI;
class Unit;
struct DungeonLeadState;

namespace DungeonStuckEnemy
{
    // One step for an active session, from the session guard (every ~2 s, world thread). `enemies`
    // is what holds the fight right now (empty unless the fight is watched); `msSinceKill` is the
    // fight watch's clock of the last kill. Units that were left out are checked for coming back
    // whatever the state. Returns false if it ended the session.
    bool Update(PlayerbotAI* botAI, DungeonLeadState& st, std::vector<Unit*> const& enemies, bool fightWatched,
                uint32_t msSinceKill);

    // The ladder's state for the fight watch's snapshot: each tracked unit's rung and clocks, and the
    // units left out of the combat rule.
    std::string LadderJson(DungeonLeadState const& st);
}

#endif
