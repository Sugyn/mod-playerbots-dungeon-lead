/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonPartyChat.h
 *
 * What the session's player can say to the party in party chat ("oom", "ready", see
 * DungeonLeadKernel::ParseChatWord) and what the party says about its own waits. The decisions are
 * in DungeonLeadKernels.h; this file hears the chat, gathers the facts and acts.
 *
 * The chat reaches the module through the core's group chat hook (PlayerScript::OnPlayerCanUseChat
 * with a Group): the same hook mod-playerbots listens on for its own party commands, called for a
 * real player's message and for one a bot character sends as an ordinary chat packet.
 */

#ifndef MOD_DUNGEONLEAD_PARTYCHAT_H
#define MOD_DUNGEONLEAD_PARTYCHAT_H

#include <cstdint>
#include <string>

class Group;
class Player;
class PlayerbotAI;
struct DungeonLeadState;
struct DungeonPartySnapshot;

namespace DungeonLead
{
    // The group chat hook (any thread): a message that is one of the words is queued for the world
    // thread. Everything else is left alone and costs a string compare.
    void NotePartyChat(Player* sender, uint32_t chatType, uint32_t lang, std::string const& msg, Group* group);

    // World thread, every tick before the guard pass: decides the queued words against the sessions
    // (who said it, whether a hold is on) and writes a `player_chat` event for each.
    void RunPartyChat();

    // From GuardActiveSessions() for an active session: the player's hold (recovered, out of time,
    // gone) and the bot healer that says it is drinking. Writes `player_chat` events.
    void StepPartyChat(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party);

    // From GuardActiveSessions() for an active session, after StepPartyChat: a damage dealer bot that the leader waits for
    // (readiness: low on mana, DpsManaPct) and that does not drink is told to. Writes `drink_order` events.
    void StepDrinkOrder(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party);

    // Test tool: the simulated player says `text` in party chat the way a client does - a chat packet
    // queued on its own session, handled by the core's chat handler like any player's.
    bool SayInPartyChat(Player* speaker, std::string const& text);
}

#endif
