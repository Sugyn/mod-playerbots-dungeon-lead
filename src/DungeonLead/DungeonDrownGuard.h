/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonDrownGuard.h
 *
 * Bots of a party do not drown, and the party does not swim out after a player who is in the water
 * (AiPlayerbot.DungeonLead.DrownGuard). The code is in DungeonRunBack.cpp, with the other ways a bot
 * comes back to the party.
 *
 *  - A bot of a party in a dungeon (never a real player) that has been under the water for
 *    DungeonLeadKernel::kDrownUnderMs, or whose breath is down to kDrownBreathLowMs, is put on the
 *    nearest dry ground of the same map (DungeonLead::NearestDryGround). It works for the sessions that
 *    are active and, for kDrownTailMs, for the bots of a party whose session has ended or been stopped,
 *    while they are in the instance the session ran in.
 *  - The water hold: with a real player in the water out of reach, the leader holds on the ground
 *    (DungeonLeadKernel::WaterHoldNext, DungeonPartyState); a leader that is in the water is led out of it.
 *  - When a session ends with a real player of the party in the water, the party's bots hold where they
 *    stand, without the default follow, for up to kWaterTailHoldMs, so that they do not follow the player
 *    into the water.
 */

#ifndef MOD_DUNGEONLEAD_DROWNGUARD_H
#define MOD_DUNGEONLEAD_DROWNGUARD_H

#include "DungeonRouteMgr.h"

#include <vector>

class Group;
class Player;
class PlayerbotAI;

namespace DungeonLead
{
    // World thread, every tick: one pass a second over the bots of the active sessions and of the tails.
    void DrownGuardTick();

    // World thread, as a session ends (Stop, a leader that left the world): the party's bots are watched for a while and, with
    // a real player of the party in the water, held. `snapshots` are the strategies the session found the members with (the
    // leader's too, when it has one); `tag` is the run's lineage for the events.
    void DrownGuardSessionEnded(ObjectGuid leader, DungeonRunTag const& tag, Group* group,
                                std::vector<DungeonLeadMemberSnapshot> const& snapshots);

    // World thread: a bot that a hold of a tail keeps still gets its follow back (a new session snapshots it as it was).
    void DrownGuardReleaseHold(Player* member);

    // The leader's own AI tick (map thread), while the party holds for a player in the water: a leader that is in the water is
    // sent to the nearest dry ground. True while it is on its way out (the caller does not stop it).
    bool WaterHoldLeaveWater(PlayerbotAI* leaderAI, DungeonLeadState& st);
}

#endif
