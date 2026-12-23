/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonPartyState.h
 *
 * The one place that observes the party for readiness. Evaluate() reads the live group once into
 * plain facts (DungeonLeadKernel::PartyFacts); the decision is DungeonLeadKernel::EvaluateReadiness.
 * The route walk (DungeonLeadNextAction::isUseful) and the pull gate (DungeonLeadMultiplier) both
 * go through here, so they cannot disagree about whether the party is ready.
 */

#ifndef MOD_DUNGEONLEAD_PARTYSTATE_H
#define MOD_DUNGEONLEAD_PARTYSTATE_H

#include "DungeonLeadKernels.h"

#include <vector>

class Player;
class PlayerbotAI;

struct DungeonPartySnapshot
{
    DungeonLeadKernel::PartyFacts facts;
    std::vector<Player*> members;  // parallel to facts.members, valid for the current tick only

    Player* Member(int index) const
    {
        return index >= 0 && size_t(index) < members.size() ? members[index] : nullptr;
    }
};

namespace DungeonPartyState
{
    DungeonPartySnapshot Evaluate(PlayerbotAI* leaderAI);

    // The leader's own combat as the brain counts it (DungeonLeadKernel::CombatCounts): a combat
    // flag that has had no enemy for kStaleCombatMs does not count. The route walk and its trigger
    // use this, not the raw flag, so they never disagree with the brain about whether to walk.
    bool LeaderFightsEnemy(Player* leader);

    // A living enemy in combat with the party (on a member's threat list) is under fear or confusion or runs for help, wherever it is
    // within DungeonLeadKernel::kDisplacedFarYd: the party does not walk on or count its pack as cleared while it lives.
    bool DisplacedEnemyAlive(Player* leader);
    // The same for any member (the leader's session state holds the clocks).
    bool MemberFightsEnemy(Player* leader, Player* member);
    // The member's combat flag is held only by units the session left out of its combat rule
    // (DungeonStuckEnemy): it fights nobody that counts.
    bool HeldOnlyByIgnored(Player* leader, Player* member);
    DungeonLeadKernel::ReadinessPolicy Policy();  // from DungeonLeadConfig

    // Sitting with a food or drink regeneration aura: what the readiness counts as eating or drinking
    // (a character that only sits down does not hold the party).
    bool IsEatingOrDrinking(Player* member);

    // The way from `member` to the leader along the navmesh by the member's own path search: -1 when
    // it cannot be measured, DungeonLeadKernel::kUnreachableYd when there is no way, else its length.
    float WayToLeader(Player* member, Player* leader);
    DungeonLeadKernel::Readiness Readiness(DungeonPartySnapshot const& snap, DungeonLeadKernel::ReadyPurpose purpose);
}

#endif
