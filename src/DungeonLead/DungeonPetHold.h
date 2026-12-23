/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonPetHold.h
 *
 * A hunter's or warlock's pet does not open a fight and does not attack a held unit (DungeonLeadKernel::DecidePetHold
 * and the notes there): while the party is not fighting the pet is passive and follows, when a fight is on its stance
 * is put back, and a pet that goes for a held unit is called off. Done from the owner's own AI tick.
 */

#ifndef MOD_DUNGEONLEAD_PETHOLD_H
#define MOD_DUNGEONLEAD_PETHOLD_H

#include "Action.h"
#include "Strategy.h"

#include <cstdint>
#include <string>

class Player;
class PlayerbotAI;

namespace DungeonLead::PetHold
{
    // The owner's tick: the pet's stance or target is to be changed now.
    bool Useful(PlayerbotAI* botAI);

    // The owner's tick: does it. True when the pet was touched.
    bool Step(PlayerbotAI* botAI);

    // The session ended (or the owner left it): the stance is put back.
    void Forget(Player* owner);

    // The records of the changes that were made, written by the world thread's pass.
    void Pass(PlayerbotAI* leaderAI);
}

// On every party bot of a session in heroic dungeons (AiPlayerbot.DungeonLead.PetHold), both engines.
class DungeonLeadPetStrategy : public Strategy
{
public:
    DungeonLeadPetStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead pet"; }
    std::vector<NextAction> getDefaultActions() override;
};

class DungeonLeadPetAction : public Action
{
public:
    DungeonLeadPetAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead pet hold") {}

    bool isUseful() override;
    bool Execute(Event event) override;
};

#endif
