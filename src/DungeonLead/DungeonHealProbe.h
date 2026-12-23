/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonHealProbe.h
 *
 * Telemetry only: why a member that stands hurt out of combat is not healed. While a member has been below
 * DungeonLeadKernel::kHealProbeBelowPct for kHealProbeAfterMs with a healer near, the world thread's guard pass writes a
 * `heal_probe` event (every kHealProbeEveryMs, at most kHealProbeCapBleed in a run for a member that bleeds and
 * kHealProbeCapPlain for one that does not): the member and the healers
 * with what the core says (combat flag, stand state, movement, cast, health gained since the last probe) and what
 * mod-playerbots' AI says (its engine, the last action it tried and how long ago, the member its heal value names,
 * whether the heal could be cast now). Nothing is decided from it.
 */

#ifndef MOD_DUNGEONLEAD_HEALPROBE_H
#define MOD_DUNGEONLEAD_HEALPROBE_H

#include "DungeonPartyState.h"

#include <cstdint>
#include <string>

class PlayerbotAI;
struct DungeonLeadState;

namespace DungeonLead
{
    // From GuardActiveSessions (the world thread, while no map updates), with the party facts of that pass. Never from
    // a bot's own AI tick: it reads other bots' state and their engines.
    void HealProbePass(PlayerbotAI* leaderAI, DungeonLeadState& st, DungeonPartySnapshot const& party);

    // Every bot of the party gets its note of the last actions (the same pass, the same thread).
    void NoteActionsPass(DungeonPartySnapshot const& party);

    // What the bot's AI did in the last seconds before a hit, oldest first: "name:ms before the hit|...". Empty for a
    // member with no note (a real player, a bot whose first pass has not come).
    std::string ActionsBeforeHit(uint64_t botGuid, uint32_t hitMs);
}

#endif
