/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonTargetManager.h
 *
 * One stable target plan per fight: primary (skull), secondary (cross) and a CC candidate
 * (moon). Candidates are the hostiles around the current pack before a pull, and the units in
 * combat around the leader during one. The plan (DungeonLeadKernel::PickTargetPlan) is
 * authoritative; raid marks only mirror it, and only marks this module placed are ever moved or
 * cleared - a player's own mark is left alone. The class AI picks its targets from those marks.
 */

#ifndef MOD_DUNGEONLEAD_TARGETMANAGER_H
#define MOD_DUNGEONLEAD_TARGETMANAGER_H

#include <cstdint>

class Creature;
class PlayerbotAI;
struct DungeonLeadState;

namespace DungeonTargetManager
{
    // Records how one moon ended ("cc_outcome"): the breakable crowd control aura on the target
    // and its caster, or, for each party bot that can crowd control, why it did not (range, line
    // of sight, spell not castable, busy casting). Called once per moon outcome, never per tick.
    void RecordCcOutcome(PlayerbotAI* botAI, Creature* target, char const* outcome, uint32_t markedMs);

    // Whether the plan's marks are held back for now: the current step names a stand spot, the leader is
    // not in a fight and has not reached the spot (DungeonLeadKernel::StandHoldsMarks). Party bots attack
    // the marked unit on their own, so it stays unmarked until the leader holds the spot.
    bool StandMarksHeld(PlayerbotAI* botAI, DungeonLeadState const& st);

    // Whether the plan's marks wait for the pull outside a fight: the party rests or no pull is under way
    // (DungeonLeadKernel::MarksWait, AiPlayerbot.DungeonLead.MarksWithPull).
    bool MarksWait(PlayerbotAI* botAI, DungeonLeadState const& st);

    // Rebuilds the plan and syncs the marks. Called from GuardActiveSessions() before the pull
    // controller, and on demand by the "dungeon lead mark" action when a boss comes into range.
    // Returns true if any mark changed.
    bool Update(PlayerbotAI* botAI);

    // The peel (DungeonLeadKernel::PickPeel): in a fight, the leading tank takes an enemy that stands on the party's healer (else on
    // a member who is no tank) as its own target, taunts it or walks up and hits it. The marks are not touched. Called from
    // GuardActiveSessions() after the plan. Returns true if an order was given.
    bool PeelHealer(PlayerbotAI* botAI);

    // A fight out of the party's sight (DungeonLeadKernel::PickFarFight): the bots of the party that have had no enemy of the fight
    // in sight for some seconds walk to the one that beats a member; for the leading tank the fight's anchor moves there too, or the
    // leash would call it back. Goes with the peel's switch, called after it. Returns true if a walk was ordered.
    bool GoToFarFight(PlayerbotAI* botAI);
}

#endif
