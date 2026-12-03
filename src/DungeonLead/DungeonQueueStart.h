/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef MOD_DUNGEONLEAD_QUEUESTART_H
#define MOD_DUNGEONLEAD_QUEUESTART_H

#include "DungeonRouteMgr.h"
#include "ObjectGuid.h"
#include <string>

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
    // How a queue session's route ended, handed over at the route's end (before the session is
    // stopped): the party is told and the run's telemetry written from the world update.
    struct QueueRunReport
    {
        ObjectGuid group;
        ObjectGuid player;   // the real (or simulated) player of the run
        ObjectGuid tank;     // the session's leader
        DungeonRunTag tag;   // the run's telemetry lineage at the route's end
        bool routeComplete = false;
        bool fullScope = false;
        std::string scope;   // the route's scope, as telemetry names it
        uint32 unmodeledParts = 0;
    };
    // The route of a queue session has ended (its lead is handed back by the caller): the party is told
    // how it ended, and the bots of the group leave it kQueueBreakupDelayMs after the dungeon finder
    // reports the dungeon finished - at once, or later when the party finishes it on its own. The
    // classification of the end and the break-up are recorded as `queue_run_end` / `queue_breakup`.
    void WatchQueueRun(QueueRunReport const& report);
    // A session of any origin starts for `group` in the instance `instanceId`: the queue start never
    // starts one there afterwards, not even when that session is stopped before the next tick.
    void NoteSessionStart(Group* group, uint32 instanceId);
}

#endif
