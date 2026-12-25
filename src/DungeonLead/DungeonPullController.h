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

#include <G3D/Vector3.h>

#include <cstdint>
#include <vector>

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

    // From the leader's walk (its own AI): a leading bear tank that a buff or a heal took out of its form shifts
    // back (AiPlayerbot.DungeonLead.TankFormOnWalk, DungeonLeadKernel::WalkFormDue). The walk goes on meanwhile.
    void WalkInBearForm(PlayerbotAI* botAI, DungeonLeadState& st);

    // The pack of a live arrival hold of `bot` (a pack that is pulled at range and has not arrived at the leader):
    // its units' guids. False for no hold, a boss hold, or a hold not refreshed.
    bool ArrivalHoldUnits(Player* bot, std::vector<uint64_t>& units);
    bool LeaderHoldLive(Player* leader);

    // Whether every living unit of the row `bot` is held from is held now (BossOpenHolds). For an action that chooses
    // its target only when it runs (DungeonLeadKernel::IsUpstreamSkullOpener). False for no hold.
    bool BossOpenHoldsRow(Player* bot);

    // Whether every living unit of the row the leader waits at is held now (LeaderHolds), as BossOpenHoldsRow is for
    // the party: for an action that chooses its target only when it runs. False for no hold.
    bool LeaderHoldsRow(Player* leader);

    // Whether the leader's own opening action on the target is set aside because the party rests
    // (DungeonLeadKernel::RestHoldBlocksAttack). Reads the session's state; the leader's own thread.
    bool RestHolds(Player* leader, Unit const* target);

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

    // The decision before a pull order (AiPlayerbot.DungeonLead.PrePull) for the leader's own attack on trash that no
    // row names: true while the attack is to be held (a patrol is about to join). Asked before TryOwnRangedPull, also
    // with OwnRangedPull off. Bounded: the hold ends at the wait bound, the budget, or when a real player pulls or a
    // member fights.
    bool PrePullHoldsOwnAttack(PlayerbotAI* botAI, Unit* target);

    // The stop before an enemy on the way (AiPlayerbot.DungeonLead.WayStop), asked with the path the leader is about to
    // walk. True: the leader stands (it opens the fight from here, or waits until the party is ready). False: the path is
    // walked; it may have been cut short at the stop (`points` and `length` are changed then).
    bool WayStopHolds(PlayerbotAI* botAI, std::vector<G3D::Vector3>& points, float& length);
    // The enemy the leader's walk stopped for, while it is still to be pulled; null otherwise.
    Unit* WayStopTarget(PlayerbotAI* botAI);
    // The leader stays where it pulled from at range until the enemies have come (AiPlayerbot.DungeonLead.PullStand): true
    // while its move to the unit (a run or a charge) is to be set aside.
    bool PullStandHolds(PlayerbotAI* botAI, Unit* target);
    // Whether the leader that waits on its spot leaves `unit` where it is although it shoots at a member
    // (DungeonLeadKernel::StandsAwayOnMember): the healer peel taunts such a unit and keeps the tank on what is at it.
    bool PullStandLeavesAway(PlayerbotAI* botAI, Unit* unit);

    // The ranged pull just ordered is not over although its unit casts: it is not in combat yet, the shot is still to
    // come (DungeonLeadKernel::PullEndHeld).
    bool PullEndHolds(PlayerbotAI* botAI);

    // From a member's own AI: a melee damage dealer makes no run and no charge at `target` now
    // (AiPlayerbot.DungeonLead.MeleeStand, DungeonLeadKernel::DecideMeleeStand).
    bool MeleeStandHolds(PlayerbotAI* botAI, Unit* target);
    // A living ranged damage dealer of the leader's party, other than the leader, stands near enough to the target and sees it
    bool RangedCanHit(Player* leader, Unit* target);

    // The route row `leader` is at keeps its fight at the stand spot (`fight=spot`, DungeonLeadKernel::ParseFightNote): a
    // copy the controller's pass publishes, for the members' own ticks.
    bool RowKeepsSpot(Player* leader);

    // An idle enemy would notice `bot` at the place of `target` (a search of the grid: ask where it decides something).
    bool IdleEnemyBeside(Player* bot, Unit* target);
    // A leader's session has ended: what is kept for it (its own pull, the early end of its pull, its hold) goes.
    void ForgetLeader(ObjectGuid leader);
    // The stock attack was made after TryOwnRangedPull: records it (own_pull) when `why` names a reason.
    void NoteOwnAttack(PlayerbotAI* botAI, Unit* target, char const* why, bool accepted);
}

#endif
