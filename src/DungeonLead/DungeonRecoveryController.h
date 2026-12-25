/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonRecoveryController.h
 *
 * Bounded recovery for problems that waiting alone may never fix. Each reason has an action, a
 * success condition (the problem is no longer observed), a timeout, an escalation and finally an
 * abort that stops the session as failed - decided by DungeonLeadKernel::DecideRecovery.
 *
 *   reason              act (RecoveryTimeoutSeconds)       escalate (RecoveryEscalationSeconds)
 *   party_fragmented    leader walks back to the member    bring that bot member to the leader
 *   member_lost         wait (zoning, reconnect)           bring that bot member to the leader
 *   member_dead         wait for a resurrection or the run  none - recorded
 *                       back of the dead bot (see below)
 *   leadership_lost     wait for it to come back           none - recorded
 *   master_unavailable  wait (reconnect, release, rejoin)  none - recorded
 *   master_too_far      wait for the real player to return  none - recorded
 *   persistent_wait     wait (drink/heal/mana up)          end the combat of bots with no enemy left
 *
 * A bot is not brought into enemies: while a hostile creature that does not fight the party can get at the leader's
 * spot (in a fight near it, or awake with an aggro distance that reaches it and a line of sight to it:
 * DungeonLeadKernel::BringSpotDanger) the escalation holds (`bring_held`) for up to
 * DungeonLeadKernel::kBringSpotWaitMaxMs and then brings the bot as before; it does not hold while the party fights.
 * The hold keeps the escalation step and touches no clock of the recovery, and it only uses the time left before
 * the abort: an abort that is due, or about to be (DungeonLeadKernel::kBringAbortMarginMs), brings the bot at once.
 * A real player is never moved: only bot members are brought over (see DungeonRecoveryController
 * .cpp's `movable` check in the Escalate step - only party_fragmented/member_lost ever qualify).
 * master_unavailable/master_too_far/persistent_wait exist so a session can't be held open forever
 * by a dead/departed real player, one stuck past the leash, or a resource wait that never
 * resolves - but escalation for them moves nobody: waiting is the "action", abort is the
 * actual bound. In a session a player started, master_unavailable/master_too_far wait for the
 * player up to DungeonLeadKernel::kPlayerWaitMaxMs of one absence instead of the recovery
 * windows; the absence is timed on every pass, apart from the recovery
 * (DungeonLeadKernel::ObservePlayerPresence, PlayerWaitClock). Ordinary, brief instances of
 * these (a normal drink, a moment of low health) never reach escalate/abort at all; only a
 * persistent one does.
 * A recovery for a dead or straggling bot that is on its way back (DungeonRunBack.cpp) does not run
 * its windows out: the walk has its own bounds and fallbacks, and the recovery holds meanwhile. That
 * includes a party whose only healer is dead: the dead healer is the member the recovery waits for.
 * The leader's own death is the brain's WipeRecovery, not this.
 */

#ifndef MOD_DUNGEONLEAD_RECOVERYCONTROLLER_H
#define MOD_DUNGEONLEAD_RECOVERYCONTROLLER_H

class PlayerbotAI;
struct DungeonPartySnapshot;

namespace DungeonRecoveryController
{
    // From GuardActiveSessions() (2 s), before the brain. Returns false if it ended the session
    // (abort) - the caller must not touch the session afterwards.
    bool Update(PlayerbotAI* botAI, DungeonPartySnapshot const& party);
}

#endif
