/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonInterrupts.h
 *
 * The party's interrupts, assigned by the module (DungeonLeadKernel::PickInterrupters and the notes there): every
 * cast of an enemy that fights the party is judged (again with every look until a member has cast), one member that
 * can act now is named to interrupt it and a second as its backup, the members cast from their own AI tick, and the
 * class AI's own interrupt actions are kept from acting while a named member can act.
 */

#ifndef MOD_DUNGEONLEAD_INTERRUPTS_H
#define MOD_DUNGEONLEAD_INTERRUPTS_H

#include "Action.h"
#include "Multiplier.h"
#include "Strategy.h"

#include <cstdint>
#include <string>

class Group;
class Player;
class PlayerbotAI;
class Unit;

namespace DungeonLead::Interrupts
{
    // How dangerous a cast of the creature entry is (1 minor, 2 damage, 3 dangerous), by the judgement the interrupts make
    // (the threat table's letters first, then the effects of the spell), worked out once per spell of an entry and
    // dungeon mode: the first look with a caster decides it (`caster` null: judged from the spell alone and not kept).
    // `fromTable`: the table's verdict decided. False when the spell is unknown or there is no group. Telemetry reads it.
    bool SpellDanger(uint32_t entry, uint32_t spellId, Unit* caster, Group* group, bool heroic, uint32_t& danger, bool& fromTable);

    // The bot is in a fight (cheap: the caster's strategy asks every tick).
    bool Useful(Player* bot);

    // The member's tick: judges the casts of the enemies, interrupts the one it is assigned to. True when a cast was
    // started.
    bool Step(PlayerbotAI* botAI);

    // The class AI's own interrupt or stun action (also on the enemy healer, and Spell Lock) is not made while a
    // named member can act, for a cast it cannot stop, or for a cast left alone on purpose.
    bool StockVetoed(PlayerbotAI* botAI, Action* action);

    // Once per pass (world thread): the records of judged casts that are over are written.
    void Pass(PlayerbotAI* leaderAI);

    // The session ended: its records are dropped.
    void Forget(uint64_t leaderKey);
}

// On every party bot of a session in heroic dungeons (AiPlayerbot.DungeonLead.Interrupts): the assigned interrupt as a
// default action and the veto of the class AI's own interrupt actions (combat engine).
class DungeonLeadInterruptStrategy : public Strategy
{
public:
    DungeonLeadInterruptStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead interrupt"; }
    std::vector<NextAction> getDefaultActions() override;
    void InitMultipliers(std::vector<Multiplier*>& multipliers) override;
};

class DungeonLeadInterruptAction : public Action
{
public:
    DungeonLeadInterruptAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead interrupt cast") {}

    bool isUseful() override;
    bool Execute(Event event) override;
};

class DungeonLeadInterruptMultiplier : public Multiplier
{
public:
    DungeonLeadInterruptMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "dungeon lead interrupt") {}

    float GetValue(Action* action) override;
};

#endif
