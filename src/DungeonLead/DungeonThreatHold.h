/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonThreatHold.h
 *
 * A damage dealer of a session leaves out an attack that would take an enemy off the leading tank
 * (DungeonLeadKernel::DecideThreatHold and the notes there; AiPlayerbot.DungeonLead.ThreatHold). Asked by the
 * multiplier of the party's bots, from the member's own AI tick.
 */

#ifndef MOD_DUNGEONLEAD_THREATHOLD_H
#define MOD_DUNGEONLEAD_THREATHOLD_H

class Action;
class PlayerbotAI;

namespace DungeonLead::ThreatHold
{
    // The member's tick: the action is an attack that is left out now.
    bool Vetoed(PlayerbotAI* botAI, Action* action);

    // The records of the holds that are over, written by the world thread's pass of the leader.
    void Pass(PlayerbotAI* leaderAI);
}

#endif
