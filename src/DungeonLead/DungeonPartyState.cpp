/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPartyState.h"

#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "Timer.h"
#include "Group.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"

#include <algorithm>

namespace
{
    // In combat and either attacked or attacking nearby - or not for long
    // (DungeonLeadKernel::CombatCounts, EnemyCounts). The per-member clock lives in the leader's
    // session state; outside a session the plain flag. A member on another map is not scanned (its
    // units belong to another map's update); it has no enemy here.
    bool CombatWithEnemy(Player* leader, Player* member)
    {
        bool const inCombat = member->IsInCombat();
        bool hasEnemy = false;
        // an enemy the session left out (DungeonLeadKernel::StuckIgnored) is no enemy here
        static std::vector<DungeonLeadKernel::StuckIgnoreEntry> const none;
        std::vector<DungeonLeadKernel::StuckIgnoreEntry> const& ignored =
            sDungeonRouteMgr.HasState(leader->GetGUID()) ? sDungeonRouteMgr.State(leader->GetGUID()).stuckIgnored : none;
        if (member->GetMap() == leader->GetMap())
        {
            auto const near = [member, &ignored](Unit* unit)
            {
                bool const sameMap = unit && unit->IsInWorld() && unit->GetMap() == member->GetMap();
                return DungeonLeadKernel::EnemyCounts(sameMap, sameMap ? member->GetDistance(unit) : 0.0f) &&
                       !DungeonLeadKernel::StuckIgnored(ignored, unit->GetGUID().GetRawValue());
            };
            hasEnemy = near(member->GetVictim()) ||
                       std::any_of(member->getAttackers().begin(), member->getAttackers().end(), near);
        }
        if (!sDungeonRouteMgr.HasState(leader->GetGUID()))
            return inCombat;
        DungeonLeadState& st = sDungeonRouteMgr.State(leader->GetGUID());
        auto it = std::find_if(st.staleCombatSince.begin(), st.staleCombatSince.end(),
                               [&](auto const& p) { return p.first == member->GetGUID(); });
        if (!inCombat || hasEnemy)
        {
            if (it != st.staleCombatSince.end())
                st.staleCombatSince.erase(it);
            return inCombat;
        }
        if (it == st.staleCombatSince.end())
        {
            st.staleCombatSince.emplace_back(member->GetGUID(), getMSTime());
            return true;
        }
        return DungeonLeadKernel::CombatCounts(inCombat, hasEnemy, GetMSTimeDiffToNow(it->second));
    }
}

bool DungeonPartyState::LeaderFightsEnemy(Player* leader)
{
    return CombatWithEnemy(leader, leader);
}

bool DungeonPartyState::MemberFightsEnemy(Player* leader, Player* member)
{
    return CombatWithEnemy(leader, member);
}

bool DungeonPartyState::HeldOnlyByIgnored(Player* leader, Player* member)
{
    if (!member->IsInCombat() || !sDungeonRouteMgr.HasState(leader->GetGUID()))
        return false;
    auto const& ignored = sDungeonRouteMgr.State(leader->GetGUID()).stuckIgnored;
    auto const& refs = member->GetCombatManager().GetPvECombatRefs();
    if (ignored.empty() || refs.empty())
        return false;
    for (auto const& [guid, ref] : refs)
    {
        Unit* other = ref->GetOther(member);
        if (!other || !DungeonLeadKernel::StuckIgnored(ignored, other->GetGUID().GetRawValue()))
            return false;
    }
    return true;
}

DungeonPartySnapshot DungeonPartyState::Evaluate(PlayerbotAI* leaderAI)
{
    DungeonPartySnapshot snap;
    DungeonLeadKernel::PartyFacts& f = snap.facts;
    Player* bot = leaderAI->GetBot();
    Group* group = bot->GetGroup();

    f.hasGroup = group != nullptr;
    f.selfInCombat = CombatWithEnemy(bot, bot);

    // Only touch session state when a session actually exists for this leader (readiness is also
    // evaluated outside an active session, e.g. canary probing) - same guard CombatWithEnemy() uses.
    bool const haveSession = sDungeonRouteMgr.HasState(bot->GetGUID());
    DungeonLeadState* st = haveSession ? &sDungeonRouteMgr.State(bot->GetGUID()) : nullptr;
    // Where the leader stands: the reference for how far the master is (DungeonLeadKernel::LeaderIsReference).
    // The dungeon's map is the one this session latched; before that (no map yet) any map will do.
    f.leaderAlive = bot->IsAlive();
    f.leaderInWorld = bot->IsInWorld();
    f.leaderOnDungeonMap = !st || !st->mapId || bot->GetMapId() == st->mapId;

    Player* master = leaderAI->GetMaster();
    bool const requestedByPlayer =
        DungeonLeadKernel::SessionRequestedByPlayer(st != nullptr, st && st->origin == DungeonLeadSessionOrigin::AutoCanary);
    if (master && (master == bot || !DungeonLeadKernel::MasterGatesParty(requestedByPlayer, DungeonLead::IsBotActor(master))))
        master = nullptr;
    ObjectGuid masterGuid;
    if (master)
    {
        f.master.assigned = true;
        f.master.online = master->IsInWorld() && master->GetSession();
        f.master.alive = master->IsAlive();
        f.master.inGroup = !group || group->IsMember(master->GetGUID());
        f.master.sameMap = master->GetMap() == bot->GetMap();
        f.master.away = master->isAFK();
        if (f.master.sameMap)
            f.master.distance = bot->GetDistance(master);
        masterGuid = master->GetGUID();
        if (st)
            st->masterGuid = masterGuid;
    }
    else if (st && st->masterGuid && requestedByPlayer)
    {
        // PlayerbotAI::GetMaster() returns null once mod-playerbots' own
        // RandomPlayerbotMgr::OnPlayerLogout clears it on a full logout - by then the Player object
        // is already deleted, so there is nothing left to query online/alive/inGroup on directly.
        // Report the last-known master as offline instead of letting it drop out of f.master
        // entirely: without this, ReadyStatus::MasterUnavailable could never fire for the most
        // common case (the real player's client disconnecting), since f.master.assigned would
        // simply go back to false.
        f.master.assigned = true;
        f.master.online = false;
        f.master.alive = false;
        f.master.inGroup = !group || group->IsMember(st->masterGuid);
        f.master.sameMap = false;
        f.master.distance = 0.0f;
        masterGuid = st->masterGuid;
    }

    if (!group)
        return snap;

    // Group::GetFirstMember() only walks currently-resolvable (online) Player* objects -
    // a fully offline member's slot never produces one at all, so it silently disappears from
    // f.members instead of appearing unavailable. GetMemberSlots() is the full roster (online and
    // offline alike); resolve each slot individually instead.
    for (Group::MemberSlot const& slot : group->GetMemberSlots())
    {
        Player* member = ObjectAccessor::FindPlayer(slot.guid);
        DungeonLeadKernel::PartyMemberFacts m;
        m.isSelf = slot.guid == bot->GetGUID();
        m.isMaster = masterGuid && slot.guid == masterGuid;
        if (member)
        {
            // bySpec=true for availability: the default lags behind a fresh talent change (see
            // DungeonTestBotPool's VerifyReady); the mana check keeps mod-playerbots' own default,
            // same as its "healer low mana" value did.
            m.isHealerBySpec = PlayerbotAI::IsHeal(member, /*bySpec*/ true);
            m.isHealerRole = PlayerbotAI::IsHeal(member);
            m.gameMaster = member->IsGameMaster();
            m.alive = member->IsAlive();  // a ghost is DeathState::Dead too
            m.online = member->IsInWorld() && member->GetSession();
            m.sameMap = member->GetMap() == bot->GetMap();
            m.inCombat = CombatWithEnemy(bot, member);
            // Sitting is a wait only while eating or drinking (a regeneration aura) - bots sit
            // only for that; a player who just sits down does not hold the party.
            m.sitting = member->IsSitState() &&
                        (member->HasAuraType(SPELL_AURA_MOD_REGEN) || member->HasAuraType(SPELL_AURA_MOD_POWER_REGEN));
            m.manaPct = member->GetPowerPct(POWER_MANA);
            m.healthPct = member->GetHealthPct();
            if (m.sameMap)
                m.distance = bot->GetDistance(member);
            // A bot walking back after its death, far from the party, is judged by its distance
            // alone (returningFar), and its fight there is not the party's to wait in combat for
            // (rejoiningFar, for a bounded time): the recovery waits for the member instead.
            m.returningFar = st && DungeonLeadKernel::RejoinerFightsApart(DungeonLead::RunBackReturning(*st, member),
                                                                          m.sameMap, m.distance,
                                                                          sDungeonLeadConfig.dungeonLeadPartyHardRange);
            m.rejoiningFar = st && DungeonLeadKernel::RejoinerFightsApart(DungeonLead::RunBackFightExempt(*st, member),
                                                                          m.sameMap, m.distance,
                                                                          sDungeonLeadConfig.dungeonLeadPartyHardRange);
            // healers only (a sight check per member and tick is not free)
            if (m.sameMap && m.isHealerBySpec && !m.isSelf)
                m.lineOfSight = member->IsWithinLOSInMap(bot);
            if (st)
            {
                auto it = std::find_if(st->knownHealerRole.begin(), st->knownHealerRole.end(),
                                       [&](auto const& p) { return p.first == slot.guid; });
                if (it == st->knownHealerRole.end())
                    st->knownHealerRole.emplace_back(slot.guid, m.isHealerRole);
                else
                    it->second = m.isHealerRole;
            }
        }
        else
        {
            // Offline: no live Player* to ask anything of. online/alive/sameMap/distance all read
            // as "not here", matching PartyMemberFacts' semantics (see DungeonLeadKernels.h) - this
            // is what lets EvaluateCohesion()/EvaluateHealer() see a LostMember/Unavailable instead
            // of nothing. The role can only come from the last time this guid was seen online in
            // this session; a guid never seen before defaults to isHealerRole = isHealerBySpec =
            // false - an explicit "unknown", not a guess, same policy as the master cache above.
            m.online = false;
            m.alive = false;
            m.sameMap = false;
            m.distance = 0.0f;
            if (st)
            {
                auto it = std::find_if(st->knownHealerRole.begin(), st->knownHealerRole.end(),
                                       [&](auto const& p) { return p.first == slot.guid; });
                if (it != st->knownHealerRole.end())
                    m.isHealerBySpec = m.isHealerRole = it->second;
            }
        }
        f.members.push_back(m);
        snap.members.push_back(member);
    }
    return snap;
}

DungeonLeadKernel::ReadinessPolicy DungeonPartyState::Policy()
{
    DungeonLeadKernel::ReadinessPolicy p;
    p.healerManaPct = float(sDungeonLeadConfig.dungeonLeadHealerManaPct);
    p.leash = sDungeonLeadConfig.dungeonLeadLeash;
    p.softRange = sDungeonLeadConfig.dungeonLeadPartySoftRange;
    p.hardRange = sDungeonLeadConfig.dungeonLeadPartyHardRange;
    p.minHealthPct = float(sDungeonLeadConfig.dungeonLeadPostCombatMinHealthPct);
    return p;
}

DungeonLeadKernel::Readiness DungeonPartyState::Readiness(DungeonPartySnapshot const& snap,
                                                          DungeonLeadKernel::ReadyPurpose purpose)
{
    return DungeonLeadKernel::EvaluateReadiness(snap.facts, Policy(), purpose);
}
