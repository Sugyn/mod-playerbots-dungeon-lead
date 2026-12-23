/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonRouteTypes.h
 *
 * Route vocabulary, dependency-free so tests/ can use it. Two layers:
 *  - DungeonRouteKind: what the route DATA says a row is (playerbots_dungeon_route.kind). Drives
 *    run accounting (which rows are mandatory for a Complete outcome).
 *  - DungeonRouteNodeType: what the leader is going there to DO. Derived from the kind (plus the
 *    path-anchor convention), so existing route data needs no change.
 */

#ifndef MOD_DUNGEONLEAD_ROUTETYPES_H
#define MOD_DUNGEONLEAD_ROUTETYPES_H

#include <cstdint>
#include <string>
#include <vector>

// The DB column stays a plain VARCHAR - this is the C++-side representation, parsed once at
// Load(). A typo becomes Unknown, logged as an error at load time and rejected ahead of time by
// tools/validate_routes.py.
enum class DungeonRouteKind : uint8_t
{
    Boss,
    Optional,
    Required,  // trash that gates progress (an event, a door): fought like optional, never skipped
    HeroicOnly,
    Event,
    Use,   // use a game object (entry = gameobject): a cage, a lever - with the key if its lock needs one
    Talk,  // talk to an NPC (entry = creature) and pick its gossip option to start an event
    Door,
    Skip,
    Unknown,  // failed to parse - never walkable or mandatory, always a load-time LOG_ERROR
};

inline DungeonRouteKind ParseRouteKind(std::string const& s)
{
    if (s == "boss") return DungeonRouteKind::Boss;
    if (s == "optional") return DungeonRouteKind::Optional;
    if (s == "required") return DungeonRouteKind::Required;
    if (s == "heroic_only") return DungeonRouteKind::HeroicOnly;
    if (s == "event") return DungeonRouteKind::Event;
    if (s == "door") return DungeonRouteKind::Door;
    if (s == "use") return DungeonRouteKind::Use;
    if (s == "talk") return DungeonRouteKind::Talk;
    if (s == "skip") return DungeonRouteKind::Skip;
    return DungeonRouteKind::Unknown;
}

// entry=1 is AzerothCore's "Waypoint (Only GM can see it)" creature template - never gameplay
// content, only used in route data as a dummy entry for a pure navigation anchor.
constexpr uint32_t kPathAnchorEntry = 1;

enum class DungeonRouteNodeType : uint8_t
{
    Travel,        // navigation anchor - just pass through
    Pull,          // optional trash/rare: fight what is there
    TankPosition,  // where the tank should hold a pull (no route data yet)
    SafeSpot,      // regroup point (no route data yet)
    Boss,          // encounter
    Door,          // gate/door the party has to get through - waited for until it opens
    Interaction,   // event or object to interact with
    Recovery,      // where stranded members are brought back to (the route's entrance)
    End,           // route finished
};

inline char const* ToString(DungeonRouteNodeType t)
{
    switch (t)
    {
        case DungeonRouteNodeType::Travel:       return "travel";
        case DungeonRouteNodeType::Pull:         return "pull";
        case DungeonRouteNodeType::TankPosition: return "tank_position";
        case DungeonRouteNodeType::SafeSpot:     return "safe_spot";
        case DungeonRouteNodeType::Boss:         return "boss";
        case DungeonRouteNodeType::Door:         return "door";
        case DungeonRouteNodeType::Interaction:  return "interaction";
        case DungeonRouteNodeType::Recovery:     return "recovery";
        case DungeonRouteNodeType::End:          return "end";
    }
    return "unknown";
}

// What a route row asks the leader to do. Skip/Unknown rows are never walked; they classify as
// Travel only so the function is total.
inline DungeonRouteNodeType ClassifyRouteStep(DungeonRouteKind kind, uint32_t entry)
{
    if (entry == kPathAnchorEntry)
        return DungeonRouteNodeType::Travel;
    switch (kind)
    {
        case DungeonRouteKind::Boss:
        case DungeonRouteKind::HeroicOnly: return DungeonRouteNodeType::Boss;
        case DungeonRouteKind::Optional:
        case DungeonRouteKind::Required:   return DungeonRouteNodeType::Pull;
        case DungeonRouteKind::Event:
        case DungeonRouteKind::Use:
        case DungeonRouteKind::Talk:       return DungeonRouteNodeType::Interaction;
        case DungeonRouteKind::Door:       return DungeonRouteNodeType::Door;
        case DungeonRouteKind::Skip:
        case DungeonRouteKind::Unknown:    return DungeonRouteNodeType::Travel;
    }
    return DungeonRouteNodeType::Travel;
}

// Whether a kill at this row may be remembered instance-wide by creature entry
// (DungeonRouteMgr::MarkStepKilled/IsStepKilled), so a later step with the same entry is treated
// as already cleared without re-observing it. Boss rows only: a route commonly places several
// spatially distinct trash packs under the same creature entry, and an instance-wide memory would
// silently bypass every pack after the first one cleared. Trash progress instead relies on the
// per-step/pack state the route walk and DungeonPacks already track. A heroic_only row is a boss
// node too, but its entry may be shared with creatures elsewhere in the instance (a formation's
// leader entry spawns several times): it is remembered by where the unit spawned instead
// (PositionKillMemory).
inline bool EntryKillMemoryEligible(DungeonRouteKind kind, uint32_t entry)
{
    return kind == DungeonRouteKind::Boss && ClassifyRouteStep(kind, entry) == DungeonRouteNodeType::Boss;
}

// A heroic_only row's kill is remembered by the spawn spot of the unit that died (RememberKill/KilledNear):
// only a unit of the row's entry that spawned at the row's position clears the row.
inline bool PositionKillMemory(DungeonRouteKind kind, uint32_t entry)
{
    return kind == DungeonRouteKind::HeroicOnly && ClassifyRouteStep(kind, entry) == DungeonRouteNodeType::Boss;
}

// A creature seen to die in an instance: its entry and where it spawned (the static spawn spot - the home
// position moves with patrols and pulls).
struct RememberedKillPoint
{
    uint32_t entry;
    float x, y, z;
};

// Whether a unit of `entry` that spawned within `radius` yards (3D) of (x, y, z) is among the kills.
inline bool KilledNearPoint(std::vector<RememberedKillPoint> const& kills, uint32_t entry, float x, float y, float z,
                            float radius)
{
    for (RememberedKillPoint const& k : kills)
    {
        float const dx = k.x - x, dy = k.y - y, dz = k.z - z;
        if (k.entry == entry && dx * dx + dy * dy + dz * dz <= radius * radius)
            return true;
    }
    return false;
}

// Whether a unit of `unitEntry` that spawned `spawnDistToRow` yards from the row's position is the boss of the
// row: a boss row names every unit of its entry, a heroic_only row only the one spawned at its position (the
// same entry elsewhere in the instance is ordinary trash, not a route boss).
inline bool IsRouteBossUnit(DungeonRouteKind kind, uint32_t rowEntry, uint32_t unitEntry, float spawnDistToRow,
                            float radius)
{
    if (!rowEntry || rowEntry != unitEntry || ClassifyRouteStep(kind, rowEntry) != DungeonRouteNodeType::Boss)
        return false;
    return kind == DungeonRouteKind::Boss || spawnDistToRow <= radius;
}

// How much a route objective matters if it can't be completed. Only Optional content may ever
// be skipped; Required and Boss objectives are retried and, if still unresolved, end the run as
// partial - the route never advances past them.
enum class DungeonObjectiveRequirement : uint8_t
{
    Optional,
    Required,  // must be done, not a boss: `required` trash, a door
    Boss,
};

inline char const* ToString(DungeonObjectiveRequirement r)
{
    switch (r)
    {
        case DungeonObjectiveRequirement::Optional: return "optional";
        case DungeonObjectiveRequirement::Required: return "required";
        case DungeonObjectiveRequirement::Boss:     return "boss";
    }
    return "unknown";
}

// Boss -> Boss; required / door / use / talk -> Required (retried, then the run ends partial - never
// skipped); everything else (optional trash, heroic-only, event rows, path anchors) -> Optional.
inline DungeonObjectiveRequirement ClassifyRequirement(DungeonRouteKind kind, uint32_t entry)
{
    if (entry == kPathAnchorEntry)
        return DungeonObjectiveRequirement::Optional;
    switch (kind)
    {
        case DungeonRouteKind::Boss:     return DungeonObjectiveRequirement::Boss;
        case DungeonRouteKind::Required:
        case DungeonRouteKind::Door:
        case DungeonRouteKind::Use:
        case DungeonRouteKind::Talk:     return DungeonObjectiveRequirement::Required;  // nothing past it is reachable
        default:                         return DungeonObjectiveRequirement::Optional;
    }
}

// What AiPlayerbot.DungeonLead.SkipOptional may skip: optional fights only - a Pull node whose
// requirement is Optional. `required` trash is also a Pull node and must still be fought;
// bosses, doors, use/talk rows and path anchors (Travel) are never skipped by it.
inline bool SkipOptionalEligible(DungeonRouteKind kind, uint32_t entry)
{
    return ClassifyRouteStep(kind, entry) == DungeonRouteNodeType::Pull &&
           ClassifyRequirement(kind, entry) == DungeonObjectiveRequirement::Optional;
}

// How much of a dungeon a route models. A route can end Complete with content it never
// attempts or verifies: `skip` rows (unsupported mechanics, event dungeons), generic `event` rows
// (escorts, waves, vehicles, scripted spawns - no executor confirms them) and `heroic_only` rows
// without a resolved position. Complete then means "the modeled route", not "the dungeon".
enum class DungeonRouteScope : uint8_t
{
    Full,          // every row is a modeled objective (boss, trash, door, use/talk, anchor)
    PartialModel,  // some content is not modeled (UnmodeledContent)
    NoMandatory,   // nothing mandatory at all - a Complete would prove nothing
};

inline char const* ToString(DungeonRouteScope s)
{
    switch (s)
    {
        case DungeonRouteScope::Full:         return "full";
        case DungeonRouteScope::PartialModel: return "partial_model";
        case DungeonRouteScope::NoMandatory:  return "no_mandatory";
    }
    return "unknown";
}

inline bool UnmodeledContent(DungeonRouteKind kind, bool hasPosition)
{
    return kind == DungeonRouteKind::Skip || kind == DungeonRouteKind::Event || kind == DungeonRouteKind::Unknown ||
           (kind == DungeonRouteKind::HeroicOnly && !hasPosition);
}

inline DungeonRouteScope ClassifyRouteScope(bool anyMandatory, uint32_t unmodeledRows)
{
    if (!anyMandatory)
        return DungeonRouteScope::NoMandatory;
    return unmodeledRows ? DungeonRouteScope::PartialModel : DungeonRouteScope::Full;
}

#endif
