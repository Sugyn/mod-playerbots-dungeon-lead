/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonQueueFillLive.h
 *
 * The solo dungeon finder fill (AiPlayerbot.DungeonLead.QueueFill, off by default): a player on
 * QueueFillAccounts who waits alone in the dungeon finder for one dungeon that has a route gets the other seats
 * of the party from mod-playerbots' AddClass bots (the characters of AddClass accounts). The bots log in, are prepared at the player's level, and join the finder
 * one by one for the same dungeon with the missing roles; the finder makes the proposal (mod-playerbots answers
 * it for them) and the queue start (QueueAutoStart) hands the group to the bot tank. The decisions are in
 * DungeonQueueFill.h. Nothing is done to the player: their queue is never joined, left or changed.
 */

#ifndef MOD_DUNGEONLEAD_QUEUEFILLLIVE_H
#define MOD_DUNGEONLEAD_QUEUEFILLLIVE_H

#include <cstdint>

namespace DungeonLead
{
    // World thread, every tick (self-throttled to a second): starts a fill for a player of QueueFillAccounts who queues alone,
    // and moves the fills that run on. A single flag check while the fill is off.
    void QueueFillTick();
    // Fills that hold bots now (gathering, queued or running): they count in the shared budget of test parties.
    uint32_t ActiveQueueFillCount();
}

#endif
