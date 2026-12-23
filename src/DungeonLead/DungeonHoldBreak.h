/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonHoldBreak.h
 *
 * Who broke a hold (telemetry only, nothing is decided from it). The crowd control orders publish the units whose hold
 * they watch; the damage hooks of the core, called for every hit of the server, return at once for a unit that is not
 * watched (one atomic count, then a short look at a small array). For a watched unit the hit's attacker (and the spell
 * calculated just before it) is kept for the moment the hold's aura is removed inside the same call: only a removal
 * that follows a hit of that unit in that very call names its attacker (DungeonLeadKernel::HoldBrokenByDamage); an expiry,
 * a dispel or a hold replaced names nobody.
 */

#ifndef MOD_DUNGEONLEAD_HOLDBREAK_H
#define MOD_DUNGEONLEAD_HOLDBREAK_H

#include "SharedDefines.h"
#include "SpellAuraDefines.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class AuraApplication;
class Unit;

namespace DungeonLead::HoldBreak
{
    // What is known of who broke a hold.
    struct Cause
    {
        std::string who = "unknown";  // `bot`, `player`, `pet` (a pet or guardian of a member), `enemy`, or `unknown`
        std::string name;             // the member (a pet's owner) or the creature
        std::string cls;              // the member's class, empty for an enemy
        std::string role;             // `tank`, `healer`, `dps`, empty for an enemy
        int64_t spell = -1;           // the spell's id, 0 for a melee hit, -1 when the spell is not known
    };

    // The units whose hold is watched: (victim, caster) pairs, published whole by the crowd control orders. The records of
    // pairs that stay are kept.
    void Publish(std::vector<std::pair<uint64_t, uint64_t>> const& watched);

    // The cause of the last break of the caster's hold on the victim at or after `sinceMs` (the clock of getMSTime); the
    // record is taken. False when no removal of that hold was seen since.
    bool Take(uint64_t victim, uint64_t caster, uint32_t sinceMs, Cause& out);

    // The hooks of the core (UnitScript), all return at once while nothing is watched.
    void OnDamage(Unit* attacker, Unit* victim);
    void OnSpellDamage(Unit* target, Unit* attacker, uint32_t spellId);  // spellId 0: a melee hit
    void OnAuraRemove(AuraApplication* aurApp, AuraRemoveMode mode);
}

#endif
