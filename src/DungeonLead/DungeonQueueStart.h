/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef MOD_DUNGEONLEAD_QUEUESTART_H
#define MOD_DUNGEONLEAD_QUEUESTART_H

#include "ObjectGuid.h"

class Group;

// Start from the dungeon queue (AiPlayerbot.DungeonLead.QueueAutoStart, off by default): when a group
// the dungeon finder formed enters a supported dungeon with a bot tank and a real player, the bot
// tank leads the run by itself (origin queue: the party waits for its player like a manual session).
// A player tank leads themselves; an unsupported dungeon gets one short message. When the route
// ends the leader hands the lead back; the bots leave the group a little after the dungeon finder
// reports the dungeon finished.
namespace DungeonLead
{
    // From the world update, throttled inside.
    void QueueStartTick();
    // The route of a queue session has ended (its lead is handed back by the caller): the party is told
    // how it ended, and the bots of `group` leave it kQueueBreakupDelayMs after the dungeon finder
    // reports the dungeon finished - at once, or later when the party finishes it on its own.
    void WatchQueueRun(ObjectGuid group, ObjectGuid player, bool routeComplete, bool fullScope, uint32 unmodeledParts);
    // A session of any origin starts for `group` in the instance `instanceId`: the queue start never
    // starts one there afterwards, not even when that session is stopped before the next tick.
    void NoteSessionStart(Group* group, uint32 instanceId);
}

#endif
