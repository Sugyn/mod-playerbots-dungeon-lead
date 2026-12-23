/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef MOD_DUNGEONLEAD_RUNBACK_H
#define MOD_DUNGEONLEAD_RUNBACK_H

#include "DungeonLeadKernels.h"

#include <cstdint>
#include <string>

class Player;
class PlayerbotAI;
struct DungeonLeadState;

namespace DungeonLead
{
    // What the dead-state multiplier of a bot needs to know about its session's run back.
    struct RunBackGate
    {
        bool inSession = false;     // a bot of an active session's party
        bool onInstanceMap = false;  // on the session's dungeon map
        DungeonLeadKernel::RunBackPhase phase = DungeonLeadKernel::RunBackPhase::None;
        bool walkHasPath = true;  // the walk order found a navmesh path (else the bot's own follow may move it)
        bool jumpOnly = false;    // the gate exists for the jump's hold alone (no run back wrote it)
        bool jumpHold = false;    // the party's bots go down an authored jump one after another: nobody follows meanwhile
    };
    RunBackGate RunBackGateFor(Player* bot);
    // The jump's hold on (or off) a party bot's own follow (RunBackGate::jumpHold); the other fields of
    // its gate stay as the run back wrote them.
    void PublishJumpHold(Player* bot, bool hold);
    // A member sent down the authored jump (SendDown, and the run back's own jump): while it is in the air - until it is
    // on the landing, dead, or the flight's bound is over, whichever is first - the bot's multipliers allow no action
    // at all (a meal or an item used in mid-air stops its movement). It keeps no session state: nothing that ends a
    // session or kills the leader can keep it set.
    void PublishJumpFlight(Player* bot, uint32_t sentTs, float landingZ);
    bool InJumpFlight(Player* bot);

    // From GuardActiveSessions() (every pass): resurrection in place, release, the ghost's walk
    // to the portal, the walk to the party, and the teleport fallback of a failed walk.
    void RunBackMembers(PlayerbotAI* leaderAI, DungeonLeadState& st);

    // From the guard pass (every pass, before RunBackMembers): a living party bot that has fallen
    // through the world (DungeonLeadKernel::ObserveFall) is put back next to the leader, on the
    // last spot it stood on or at the entrance, with a fall_rescue event. Bots only - a real player
    // is never watched or moved.
    void RescueFallenMembers(PlayerbotAI* leaderAI, DungeonLeadState& st);

    // A walk order for a living bot straggler (recovery, party_fragmented): it walks to the leader,
    // who waits; RunBackMembers drives the walk and its fallback. `cutOff`: the member is cut off
    // from the leader (another level, a long way round) - the walk then ends only when it is no
    // longer cut off, not at the soft range, and an order already given is marked the same.
    void OrderStragglerWalk(PlayerbotAI* leaderAI, DungeonLeadState& st, Player* who, bool cutOff = false);

    // A party bot moved to (mapId, x, y, z) with a member_teleport event and its reason - the only
    // way the module moves a party bot. False for a real player (never moved) or a failed teleport.
    bool TeleportMember(PlayerbotAI* leaderAI, Player* m, uint32_t mapId, float x, float y, float z, float o,
                        std::string const& reason, char const* context);

    // A bot was brought to the leader (a straggler's fallback or the recovery's escalation): counted for
    // the route step the party is on and for the run (DungeonLeadKernel::StragglerBrought).
    void NoteStragglerBrought(DungeonLeadState& st, uint64_t key);
    // Which limit the bot's bring count has reached, if any (DungeonLeadKernel::StragglerLimitHit).
    DungeonLeadKernel::StragglerLimit StragglerLimitOf(DungeonLeadState const& st, uint64_t key);

    // `who` is on its way back (dead, walking to the portal or to the party) and still held for.
    bool RunBackActive(DungeonLeadState const& st, Player* who);
    // Any party bot is on its way back and still held for.
    bool RunBackAny(DungeonLeadState const& st);
    // A dead bot is held for a resurrection (a bot's or a real player's).
    bool RunBackAnyHeld(DungeonLeadState const& st);
    // `who` died and walks back to the party alive (not a living straggler's walk order).
    bool RunBackReturning(DungeonLeadState const& st, Player* who);
    // `who` is such a bot and its far fights are still exempt from the party's combat (the exemption
    // is bounded: kRejoinFightApartMaxMs from the first of them).
    bool RunBackFightExempt(DungeonLeadState const& st, Player* who);
    // `who` is such a bot and fights farther from the leader than the hard range: that fight is its
    // own (the party's combat does not count it).
    bool RunBackFightsApart(DungeonLeadState const& st, Player* leader, Player* who);
}

#endif
