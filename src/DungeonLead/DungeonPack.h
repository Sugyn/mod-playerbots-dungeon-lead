/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonPack.h
 *
 * The enemy group a route node is about. Defined from static route data only (creature entries
 * near the node's position); ObservePack() finds the live creatures each time it is asked, and
 * DungeonLeadKernel::DecidePackState turns that into Available / Engaged / Cleared.
 */

#ifndef MOD_DUNGEONLEAD_PACK_H
#define MOD_DUNGEONLEAD_PACK_H

#include "DungeonLeadKernels.h"
#include "DungeonRouteTypes.h"

#include "ObjectGuid.h"

#include <string>
#include <vector>

class Creature;
class Player;
struct DungeonRoute;
struct DungeonRouteStep;

struct DungeonPack
{
    uint32_t id = 0;  // route step index + 1 (0 = no pack)
    DungeonRouteNodeType type = DungeonRouteNodeType::Travel;
    std::string name;
    std::vector<uint32_t> expectedEntries;
    float x = 0.f, y = 0.f, z = 0.f;  // pull position: where the pack is expected
    float probeRadius = 0.f;          // how far from that position a creature still belongs to it
    bool bossPack = false;
    // A kill of the row's unit is remembered for the whole instance by creature entry
    // (EntryKillMemoryEligible): boss rows, not heroic_only ones, whose entry may spawn elsewhere too.
    bool entryKillMemory = false;
    bool optional = false;
    // The row names a spot where the party holds the fight (DungeonRouteStep::hasStand)
    bool hasStand = false;
    float standX = 0.f, standY = 0.f, standZ = 0.f;

    bool Exists() const { return id != 0; }
    // Packs the pull controller works: pulls and bosses, and any row with a stand spot (an event
    // row whose unit is fought from the spot is pulled like trash, from it)
    bool Pulled() const
    {
        return Exists() && (type == DungeonRouteNodeType::Pull || type == DungeonRouteNodeType::Boss || hasStand);
    }
};

// Kept deliberately small (no scripting engine): where to tank a boss and how far the tank may
// follow it. The generic default tanks the boss where it lives (its home position) - facing is
// left to mod-playerbots' own "tank face" combat strategy, which tank specs get by default.
struct DungeonBossStrategy
{
    uint32_t bossEntry = 0;
    float tankX = 0.f, tankY = 0.f, tankZ = 0.f;
    float leashRadius = 0.f;
};

struct DungeonPackSighting
{
    DungeonLeadKernel::PackObservation observation;
    Creature* firstAlive = nullptr;  // the live lead (nearest expected member); current tick only
    std::vector<ObjectGuid> members;  // the pack itself (what gets locked once engaged)
    uint32_t engagedAdds = 0;         // other units attacking the party, counted separately
    uint32_t rejected = 0;            // same-entry units judged to belong elsewhere
    // living units of the entry kept out only for standing too far from a row whose own group is
    // dead (DungeonLeadKernel::ResolvePack), and the nearest one's distance from the row
    uint32_t farRejected = 0;
    float farRejectedYd = 0.f;
    uint32_t fallen = 0;  // living units of the row that dropped off its floor (DungeonLeadKernel::UnitFellFromRow)
};

namespace DungeonPacks
{
    // A unit spawned this close to the pack's spot is part of it (plus the nearest one, see
    // DungeonLeadKernel::ResolvePack); farther ones with the same entry belong to another group.
    constexpr float kMemberRadius = 12.0f;

    // The pack for a route step, or an empty pack (Exists()==false) for nodes that have none:
    // Travel anchors, rows without a creature entry or position.
    // `spotIndex`: for a boss with several spawn points, the one the walk is on
    // (DungeonRouteStep::spawnSpots); the row's own position otherwise.
    DungeonPack ForStep(DungeonRoute const& route, uint32_t stepIndex, uint32_t spotIndex = 0);

    // Live units of `pack` as seen from `bot` (DungeonLeadKernel::ResolvePack): expected entries by
    // spawn position plus the lead, or the `locked` members once engaged, plus any unit attacking
    // the party; and the instance kill memory for `instanceId`.
    DungeonPackSighting Observe(Player* bot, DungeonPack const& pack, uint32_t instanceId,
                                std::vector<ObjectGuid> const& locked = {});

    // Whether `c` is the boss of a row of `route`: any unit of the entry of a boss row, and of a heroic_only
    // row only the unit that spawned at the row's position (IsRouteBossUnit) - the same entry spawned
    // elsewhere is trash.
    bool IsRouteBossUnit(DungeonRoute const& route, Creature const* c);

    // The row `c` is the boss of (IsRouteBossUnit), or null.
    DungeonRouteStep const* RouteBossRow(DungeonRoute const& route, Creature const* c);

    // Whether the unit of a heroic_only row died: one of the row's entry spawned at the row's position
    // (or at one of its spawn spots) and was seen to die in this instance (PositionKillMemory).
    bool HeroicRowKilled(uint32_t instanceId, DungeonRouteStep const& step);

    // Generic boss strategy for a live boss of `pack` (route data has no per-boss positions yet).
    DungeonBossStrategy BossStrategyFor(DungeonPack const& pack, Creature const* boss, float leashRadius);
}

#endif
