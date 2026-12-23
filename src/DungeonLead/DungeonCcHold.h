/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonCcHold.h
 *
 * A unit that is held (a crowd control of a party member is on it, or its hold is ordered) is not a target of
 * the party's tank, damage and debuff choices while other enemies are left, and an area spell or ability with
 * a held unit inside its area is not made. Works for any hold, a planned one or the class AI's own.
 */

#ifndef MOD_DUNGEONLEAD_CCHOLD_H
#define MOD_DUNGEONLEAD_CCHOLD_H

#include "Multiplier.h"
#include "Strategy.h"

#include <cstdint>
#include <string>
#include <vector>

class Action;
class Aura;
class PlayerbotAI;

namespace DungeonLead::CcHold
{
    // The held units of the bot's group that the party must not attack now (empty when only held units are left).
    void AppendHeld(PlayerbotAI* botAI, std::vector<uint64_t>& out);

    // An area spell or ability with a held unit inside its area is not made.
    bool AoeVetoed(PlayerbotAI* botAI, Action* action);

    // A plan for the group was made: the party is given the grace period in which it has not been seen to have
    // enemies other than the held ones yet.
    void Arm(uint64_t groupKey);

    // The group has held units and no enemy but them for a while: they are killed now (an order for them ends).
    bool OnlyHeldLeft(PlayerbotAI* botAI);

    // The party has an enemy that is not the unit: an attacker, or another held unit.
    bool EnemyBesides(PlayerbotAI* botAI, uint64_t unit);

    // The aura holds its unit: a crowd control that breaks by damage or lasts (sleep, polymorph, banish, shackle, a
    // breakable stun, fear, root or transform).
    bool IsHoldAura(Aura const* aura);

    // How many area attacks were kept away from a held unit (all groups, since the server started).
    uint32_t Vetoes();
}

// On every party bot of a session in heroic dungeons (AiPlayerbot.DungeonLead.CcHold): the exclusion of held units
// from the party's targets and the veto of area attacks around them (the combat engine).
class DungeonLeadCcHoldStrategy : public Strategy
{
public:
    DungeonLeadCcHoldStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead cc hold"; }
    void InitMultipliers(std::vector<Multiplier*>& multipliers) override;
    void AppendTargetExclusions(GuidSet& exclusions, TargetValueExclusionType type) override;
    bool HasTargetExclusions() const override { return true; }
};

class DungeonLeadCcHoldMultiplier : public Multiplier
{
public:
    DungeonLeadCcHoldMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "dungeon lead cc hold") {}

    float GetValue(Action* action) override;
};

#endif
