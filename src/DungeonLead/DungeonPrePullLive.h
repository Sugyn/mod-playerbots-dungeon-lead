/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonPrePullLive.h
 *
 * The world side of DungeonPrePull.h: reads the creatures around the pull target, keeps the decision's clocks per
 * leader and writes its record. Called by the pull controller (a row's pull) and by the leader's own attack.
 */

#ifndef MOD_DUNGEONLEAD_PREPULLLIVE_H
#define MOD_DUNGEONLEAD_PREPULLLIVE_H

#include "DungeonPrePull.h"

#include <string>
#include <vector>

class Creature;
class Player;
class PlayerbotAI;

namespace DungeonPrePull::Live
{
    struct Outcome
    {
        Decision decision;
        Count count;
        bool backActive = false;   // the leader is on its way to another spot
    };

    // A row's pull that is about to be ordered. `subject` names the row and `round` the pull attempt (a new one
    // starts the decision over, and its record is its own); `packUnits` are the guids of the row's own units (never
    // joiners); `standRow` is a row with a stand spot (no other spot is looked for). Called from the controller's
    // pass. The creatures are read and the spots searched outside the lock the slots are kept under.
    Outcome Row(PlayerbotAI* botAI, uint64_t subject, uint32_t round, std::string const& name, uint32_t step,
                Creature* target, std::vector<uint64_t> const& packUnits, bool standRow, bool ownRangedPull);

    // The leader's own attack on unengaged trash that no row names: true while the attack is to be held (a patrol).
    // Nothing is held where the decision does not cover the map, a real player pulls, or a bound is spent.
    // The attack is one decision for the leader while calls follow within a few seconds of each other, whatever the
    // target; it starts over after a quiet spell.
    bool OwnAttackHeld(PlayerbotAI* botAI, Creature* target, bool rangedPull);

    // The spot the leader is walking to (a Back verdict), for the walk. False when it is not walking to one; ends the
    // walk when the spot is reached or the walk has gone on too long.
    bool BackSpot(Player* leader, float& x, float& y, float& z);
    // True once at each start and each end of such a walk: the route walk starts its stuck clock again then.
    bool BackWalkEdge(Player* leader);

    // What the decision counted for the leader's last row pull (the pull's record names it), -1 when it did not run.
    int32_t PredictedJoiners(Player* leader);

    // The id of the leader's pull (DungeonLeadKernel::PullIdBook): given when the decision is recorded or the pull ordered,
    // taken by the fight that follows (0 when no pull is behind the fight). Any thread.
    uint32_t PullIdForDecision(Player* leader);
    uint32_t PullIdForOrder(Player* leader);
    uint32_t PullIdForFight(Player* leader);

    void Forget(uint64_t leaderRaw);
    // A pass on which the leader is on no pull row: the row's clocks are cleared.
    void ForgetRow(uint64_t leaderRaw);
}

#endif  // MOD_DUNGEONLEAD_PREPULLLIVE_H
