/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonPullController.h
 *
 * Pull lifecycle for the current Pull/Boss pack: Approaching -> WaitingParty -> Marking ->
 * Initiating -> Establishing -> Established, or Failed (bounded retries, then the pack is skipped
 * and recorded - never a silent route advance). Decisions in DungeonLeadKernel::DecidePull.
 *
 * Orchestration only: the pull target is the target plan's primary, skull-marked by
 * DungeonTargetManager; the controller waits for that mark and starts the attack through
 * mod-playerbots' own "attack rti target"; the class AI does the fighting. A fight the class AI
 * opens on its own (grind) is simply observed as Established.
 */

#ifndef MOD_DUNGEONLEAD_PULLCONTROLLER_H
#define MOD_DUNGEONLEAD_PULLCONTROLLER_H

#include "ObjectGuid.h"

class Player;
class PlayerbotAI;
class Unit;
struct DungeonLeadState;
struct DungeonPartySnapshot;

namespace DungeonPullController
{
    // One step for an active session, from GuardActiveSessions() (every 2 s, world thread, after
    // all map updates have joined). Runs before DungeonLeadBrain::Update so the brain sees the
    // current pull state.
    void Update(PlayerbotAI* botAI, DungeonPartySnapshot const& party);

    // For the walk (every AI tick): the leader has just come into pull range and sight of the
    // current pack's pull target while the controller is still Approaching - stop here instead
    // of running on until its next pass (2 s is ~14 yd, enough to walk into aggro). Bounded:
    // a stop the controller doesn't pick up within a few seconds lets the walk go on.
    bool StopForPull(PlayerbotAI* botAI, DungeonLeadState& st);

    // The tank opens a boss fight (AiPlayerbot.DungeonLead.TankOpensBoss): for the party member `bot`'s
    // own AI, asked when its "dps assist" is about to attack `target` - true while the leader has not
    // engaged the unit yet (docs/architecture.md). Published by Update() for a boss row's pull; false
    // for the leader, a unit that already has a victim, anything not published and a hold not
    // refreshed for 5 s, so the party is never held longer than the controller keeps passing.
    bool BossOpenHolds(Player* bot, Unit const* target);
    // Whether `bot` has a live hold at all (published within the last 5 s): the cheap question asked before
    // the action's target is worked out.
    bool BossOpenLive(Player* bot);
    bool LeaderHoldLive(Player* leader);

    // The leader waits for the controller's pull (AiPlayerbot.DungeonLead.TankWaitsForPull): asked from
    // the leader's own AI when one of its opening actions (tank assist, the grind strategy's attack, ...)
    // is about to attack `target` - true while the controller works the row the unit belongs to and has
    // not ordered the pull. False for a unit that attacks the party, in a running fight, for anything not
    // published and for a hold not refreshed for 5 s (docs/architecture.md).
    bool LeaderHolds(Player* leader, Unit const* target);

    // The leader's own pull of trash that no row of the route names (AiPlayerbot.DungeonLead.OwnRangedPull),
    // asked from the grind strategy's "attack anything" of the session's leader: true when the ranged pull
    // of mod-playerbots was ordered for `target` (the action is done), false when the stock attack is to
    // follow at once - no wait, no second try of the same unit within a minute. `why` is empty when the
    // setting does not concern the case (nothing is recorded), else the reason the attack follows
    // (docs/architecture.md). The damage dealers and the healer are held from the pack for a few seconds.
    bool TryOwnRangedPull(PlayerbotAI* botAI, Unit* target, char const*& why);
    // A leader's session has ended: what is kept for it (its own pull, the early end of its pull, its hold) goes.
    void ForgetLeader(ObjectGuid leader);
    // The stock attack was made after TryOwnRangedPull: records it (own_pull) when `why` names a reason.
    void NoteOwnAttack(PlayerbotAI* botAI, Unit* target, char const* why, bool accepted);
}

#endif
