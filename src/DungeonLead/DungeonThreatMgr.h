/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonThreatMgr.h
 *
 * Loads the threat table (DungeonThreat.h) from the playerbots database once, when the server starts (the first
 * world tick; a lookup before that loads it too), and answers read-only lookups afterwards. A table that is
 * changed in the database is read after the next restart.
 */

#ifndef MOD_DUNGEONLEAD_THREATMGR_H
#define MOD_DUNGEONLEAD_THREATMGR_H

#include "DungeonThreat.h"

#include <mutex>

class DungeonThreatMgr
{
public:
    static DungeonThreatMgr& instance()
    {
        static DungeonThreatMgr mgr;
        return mgr;
    }

    // The row of a creature template entry (the heroic entry of a heroic fight), or null when the table has none
    // or is not installed. The table and the plans are immutable after the first call: the pointers stay valid.
    DungeonThreat::Row const* Find(uint32_t entry);
    // The row of a spawn's entry in the dungeon mode: the heroic row in a heroic dungeon when the table has one, else
    // the normal row.
    DungeonThreat::Row const* FindMode(uint32_t normalEntry, bool heroic);
    DungeonThreat::Table const& Get();
    DungeonThreat::PlanTable const& Plans();
    uint32_t Rows();

private:
    void Load();
    void EnsureLoaded() { std::call_once(loadOnce_, [this] { Load(); }); }

    DungeonThreat::Table table_;
    DungeonThreat::PlanTable plans_;
    std::once_flag loadOnce_;
};

#endif  // MOD_DUNGEONLEAD_THREATMGR_H
