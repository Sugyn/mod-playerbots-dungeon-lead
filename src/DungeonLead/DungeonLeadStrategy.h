/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef PLAYERBOTS_DUNGEONLEADSTRATEGY_H
#define PLAYERBOTS_DUNGEONLEADSTRATEGY_H

#include "GrindingStrategy.h"
#include "Multiplier.h"
#include "Strategy.h"

class PlayerbotAI;

// Added to BOTH engines by the "startdungeon" chat command (see DungeonLeadActions.cpp).
class DungeonLeadStrategy : public Strategy
{
public:
    DungeonLeadStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead"; }
    void InitTriggers(std::vector<TriggerNode*>& triggers) override;
    void InitMultipliers(std::vector<Multiplier*>& multipliers) override;
};

// The leader's own pulls: what the stock "grind" strategy does, under a type of its own. "grind" counts as a damage
// dealer's strategy, so mod-playerbots took the leading tank for one (PlayerbotAI::IsDps) and its dungeon strategies gave
// it the damage dealers' targets.
class DungeonLeadPullStrategy : public GrindingStrategy
{
public:
    DungeonLeadPullStrategy(PlayerbotAI* botAI) : GrindingStrategy(botAI) {}

    std::string const getName() override { return "dungeon lead pull"; }
    uint32 GetType() const override { return STRATEGY_TYPE_NONCOMBAT; }
};

// Gates the class AI's own movement/pulls by the session: no chasing beyond the combat leash, and
// no opportunistic pull ("attack anything") unless the brain's state and the party's pull readiness allow it.
class DungeonLeadMultiplier : public Multiplier
{
public:
    DungeonLeadMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "dungeon lead") {}
    float GetValue(Action* action) override;
};

// BOT_STATE_DEAD of every session bot (leader and followers): the session decides when a dead bot
// releases (a resurrecter in the party may bring it back in place) and walks its ghost from the
// graveyard to the dungeon's portal. Upstream's own release and corpse run are held off meanwhile;
// accepting a resurrection and self-resurrection stay untouched. Also in the followers'
// non-combat engine: their own follow waits while the run back walks them to the leader, and their
// "dps assist" does not attack a boss row's unit before the leader has (TankOpensBoss).
class DungeonLeadRunBackStrategy : public Strategy
{
public:
    DungeonLeadRunBackStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead run back"; }
    void InitMultipliers(std::vector<Multiplier*>& multipliers) override;
};

// BOT_STATE_COMBAT of the followers, while ThreatHold or MeleeStand is on or a route row says `fight=spot`: the holds of the damage dealers are asked for
// every attack and every approach of a running fight.
class DungeonLeadFightStrategy : public Strategy
{
public:
    DungeonLeadFightStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead fight"; }
    void InitMultipliers(std::vector<Multiplier*>& multipliers) override;
};

class DungeonLeadFightMultiplier : public Multiplier
{
public:
    DungeonLeadFightMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "dungeon lead fight") {}
    float GetValue(Action* action) override;
};

class DungeonLeadRunBackMultiplier : public Multiplier
{
public:
    DungeonLeadRunBackMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "dungeon lead run back") {}
    float GetValue(Action* action) override;
};

#endif
