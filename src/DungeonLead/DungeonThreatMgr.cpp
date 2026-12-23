/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonThreatMgr.h"

#include <algorithm>

#include "Log.h"
#include "DatabaseEnv.h"
#include "QueryResult.h"  // Field/ResultSet are only forward-declared by DatabaseEnv.h

// Since the playerbots database moved from the core fork into mod-playerbots, DatabaseEnv.h no
// longer brings in PlayerbotsDatabase; trees before that change still ship it there.
#if __has_include("PlayerbotsDatabase.h")
#include "PlayerbotsDatabase.h"
#endif

namespace
{
std::vector<DungeonThreat::Cc> ParseCcList(std::string const& s)
{
    std::vector<DungeonThreat::Cc> out;
    for (std::string const& name : DungeonThreat::Split(s, ','))
    {
        DungeonThreat::Cc const kind = DungeonThreat::ParseCc(name);
        if (kind != DungeonThreat::Cc::Count)
            out.push_back(kind);
    }
    return out;
}

// True when the table exists and has every column in `columns`.
bool HasColumns(char const* table, std::vector<std::string> const& columns)
{
    QueryResult found = PlayerbotsDatabase.Query(std::string("SHOW COLUMNS FROM `") + table + "`");
    if (!found)
        return false;
    std::vector<std::string> have;
    do
    {
        have.push_back(found->Fetch()[0].Get<std::string>());
    } while (found->NextRow());
    for (std::string const& c : columns)
        if (std::find(have.begin(), have.end(), c) == have.end())
            return false;
    return true;
}
}  // namespace

void DungeonThreatMgr::Load()
{
    // The tables are optional (sql/playerbots_dungeon_threat.sql): without them, or with columns of another
    // version of the file, every lookup answers null.
    if (!PlayerbotsDatabase.Query("SHOW TABLES LIKE 'playerbots_dungeon_threat'") ||
        !PlayerbotsDatabase.Query("SHOW TABLES LIKE 'playerbots_dungeon_threat_pack'"))
    {
        LOG_INFO("playerbots", "DungeonThreatMgr: tables playerbots_dungeon_threat and playerbots_dungeon_threat_pack are not installed - no threat table");
        return;
    }
    if (!HasColumns("playerbots_dungeon_threat",
                    {"entry", "normal_entry", "difficulty", "rank", "ctype", "prio", "weak", "order_key", "cc_mask",
                     "cc_mask_raw", "flags", "imm_mech", "imm_school", "imm_dispel", "spells", "ov_cc", "ov_interrupt", "kick"}) ||
        !HasColumns("playerbots_dungeon_threat_pack", {"kind", "map_id", "entries", "kill_order", "cc_plan", "interrupt", "min_units", "holds"}))
    {
        LOG_ERROR("playerbots", "DungeonThreatMgr: the threat tables have other columns than this module reads - load "
                  "sql/playerbots_dungeon_threat.sql again; no threat table");
        return;
    }

    // Everything is read into local tables and put in place at the end: a load that stops halfway (a query that
    // fails, a row that cannot be read) leaves the tables as they were, never half of a table.
    DungeonThreat::Table table;
    DungeonThreat::PlanTable plans;

    QueryResult result = PlayerbotsDatabase.Query(
        "SELECT entry, normal_entry, difficulty, `rank`, ctype, prio, weak, order_key, cc_mask, cc_mask_raw, flags, "
        "imm_mech, imm_school, imm_dispel, spells, ov_cc, ov_interrupt, kick FROM playerbots_dungeon_threat");
    if (result)
    {
        do
        {
            Field* f = result->Fetch();
            DungeonThreat::Row row;
            row.entry = f[0].Get<uint32>();
            row.normalEntry = f[1].Get<uint32>();
            row.difficulty = f[2].Get<uint8>();
            row.rank = f[3].Get<uint8>();
            row.creatureType = f[4].Get<uint8>();
            row.prio = static_cast<DungeonThreat::Prio>(f[5].Get<uint8>());
            row.weak = f[6].Get<uint8>() != 0;
            row.orderKey = f[7].Get<uint8>();
            row.ccMask = f[8].Get<uint32>();
            row.ccMaskRaw = f[9].Get<uint32>();
            row.flags = f[10].Get<uint32>();
            row.immuneMechanics = f[11].Get<uint64>();
            row.immuneSchools = f[12].Get<uint32>();
            row.immuneDispels = f[13].Get<uint32>();
            row.spells = f[14].Get<std::string>();
            row.planCc = ParseCcList(f[15].Get<std::string>());
            row.interrupt = DungeonThreat::ParseIdList(f[16].Get<std::string>());
            DungeonThreat::ParseKick(f[17].Get<std::string>(), row);
            table.Add(std::move(row));
        } while (result->NextRow());
    }

    QueryResult planResult = PlayerbotsDatabase.Query(
        "SELECT kind, map_id, entries, kill_order, cc_plan, `interrupt`, min_units, holds FROM playerbots_dungeon_threat_pack");
    if (planResult)
    {
        do
        {
            Field* f = planResult->Fetch();
            DungeonThreat::Plan plan;
            plan.boss = f[0].Get<std::string>() == "boss";
            plan.mapId = f[1].Get<uint32>();
            plan.entries = DungeonThreat::ParseIdList(f[2].Get<std::string>());
            plan.kill = DungeonThreat::ParseIdList(f[3].Get<std::string>());
            plan.cc = DungeonThreat::ParseCcPlan(f[4].Get<std::string>());
            plan.interrupt = DungeonThreat::ParseIdList(f[5].Get<std::string>());
            plan.minUnits = f[6].Get<uint32>();
            plan.holds = f[7].Get<int32>();
            plans.Add(std::move(plan));
        } while (planResult->NextRow());
    }

    if (table.Size() == 0)
    {
        // The tables exist but hold no rows (the file was loaded and the insert failed, or the tables were emptied):
        // every lookup answers null, which is the same as no table. Say so, it is easy to miss.
        LOG_WARN("playerbots", "DungeonThreatMgr: the threat table is empty (0 rows loaded) - no threat table; load "
                 "sql/playerbots_dungeon_threat.sql again and restart");
        return;
    }
    table_ = std::move(table);
    plans_ = std::move(plans);
    LOG_INFO("playerbots", "DungeonThreatMgr: loaded {} threat rows and {} plans", table_.Size(), plans_.Size());
}

DungeonThreat::Row const* DungeonThreatMgr::Find(uint32_t entry)
{
    EnsureLoaded();
    return table_.Find(entry);
}

DungeonThreat::Row const* DungeonThreatMgr::FindMode(uint32_t normalEntry, bool heroic)
{
    EnsureLoaded();
    return table_.FindMode(normalEntry, heroic);
}

DungeonThreat::Table const& DungeonThreatMgr::Get()
{
    EnsureLoaded();
    return table_;
}

DungeonThreat::PlanTable const& DungeonThreatMgr::Plans()
{
    EnsureLoaded();
    return plans_;
}

uint32_t DungeonThreatMgr::Rows()
{
    EnsureLoaded();
    return static_cast<uint32_t>(table_.Size());
}
