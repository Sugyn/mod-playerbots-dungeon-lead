/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef PLAYERBOTS_DUNGEONSCAN_H
#define PLAYERBOTS_DUNGEONSCAN_H

#include "Common.h"
#include "ObjectGuid.h"

#include <string>
#include <vector>

// Dungeon scan (`.dungeonlead scan <lfgId>...`, docs/scan.md): one test bot goes into a fresh instance of a
// dungeon and stands at every spot of the dungeon's route, and at spots along the way between them, the way the
// route's leader walks it. At each of them the module writes down what the game itself says: what a player is
// stopped by on the walked way (game object models in the dynamic collision tree, closed doors above all, which
// the navigation mesh does not know), the state of every door, lever and button, the creatures that are alive and
// where they stand and move, which of them would wake for a player of the bot's level, and sight lines between
// given spots. One JSONL file per scan in the server's log directory. Nothing is fought, opened or changed: the
// bot is immune to creatures and held still between steps.
//
// Off unless AiPlayerbot.DungeonLead.ScanEnabled is set. The work runs on the world thread in pieces bounded by
// AiPlayerbot.DungeonLead.ScanTickBudgetMs.
namespace DungeonLead
{
    // Starts the scans of the given dungeons, one after another. Returns why not, or what was started.
    std::string StartScan(std::vector<uint32> const& lfgIds);
    std::string StopScan();
    std::string ScanStatus();

    // World thread, every update (throttled internally).
    void ScanTick();

    // Whether a scan is running (or queued), and whether this character is its bot.
    bool ScanActive();
    bool IsScanBot(ObjectGuid guid);
}

#endif
