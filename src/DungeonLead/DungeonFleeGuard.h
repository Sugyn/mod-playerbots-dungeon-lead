/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonFleeGuard.h
 *
 * A creature that runs for help at the end of its health (flee for assistance, or fleeing) brings the next pack. With
 * AiPlayerbot.DungeonLead.FleeGuard the party kills it where it runs and does not follow it out of the place the fight is
 * held in (DungeonLeadKernel::FleeGuardActive and the notes there): the target plan keeps it the first kill target as far
 * as the fight reaches, the tank's reach actions are held while another enemy is on the party, a member that is no tank and
 * no healer roots or slows it when it has a spell for that, and a root on it is no crowd control hold.
 */

#ifndef MOD_DUNGEONLEAD_FLEEGUARD_H
#define MOD_DUNGEONLEAD_FLEEGUARD_H

#include <string>

class Creature;
class Player;
class PlayerbotAI;
class Unit;

namespace DungeonLead::FleeGuard
{
    // The unit runs for help (flee for assistance, or fleeing): the unit state and the motion master say so.
    bool RunningForHelp(Creature* unit);

    // The unit is a guarded flee target for this member's party: the setting is on, the unit and the member fight, the unit
    // runs for help and has kFleeGuardHealthPct of its health or less.
    bool Guarded(Creature* unit, Player* member);

    // The tank does not walk after this unit: it is guarded and another enemy is still on the party.
    bool TankHolds(Player* tank, Unit* target);

    // The member's tick: a root or a snare may be cast at a guarded unit now (cheap).
    bool Useful(PlayerbotAI* botAI);

    // The member's tick: casts it. True when a cast was started.
    bool Step(PlayerbotAI* botAI);

    // What the guard did since the last call, as a JSON object (the heartbeat's flee_guard): the member ticks and where they stop
    // (all members and the mages), the casts, and for an area spell the rule that held it back. The counts restart at zero.
    std::string TakeStatsJson();
}

#endif
