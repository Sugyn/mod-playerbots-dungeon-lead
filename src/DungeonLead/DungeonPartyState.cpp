/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPartyState.h"

#include "CellImpl.h"
#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "Timer.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <list>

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

    // How often the leader looks for an enemy near it, and how long a measured way to a member
    // holds: the party moves a few yards in that time, the walk reads the facts every tick.
    constexpr uint32 kEnemyScanMs = 500;
    constexpr uint32 kWayMemoMs = 1000;
    constexpr uint32 kTrackMs = 1000;

    // The distance to the nearest enemy the walk could run into: an unengaged creature hostile to
    // the leader that a pull or a proximity aggro can start a fight with, whether or not the
    // leader sees it yet (the point is to hold before it does).
    float NearestEnemy(Player* leader, float range)
    {
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(leader, leader, range);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(leader, units, check);
        Cell::VisitObjects(leader, searcher, range);
        float nearest = DungeonLeadKernel::kNoEnemyNear;
        for (Unit* unit : units)
        {
            Creature* c = unit->ToCreature();
            if (!c || !c->IsInWorld() || c->IsInCombat() || c->IsPet() || c->IsTotem() || c->IsTrigger() ||
                c->IsCivilian() || c->GetReactState() == REACT_PASSIVE || !c->IsHostileTo(leader) ||
                !leader->IsValidAttackTarget(c))
                continue;
            if (!DungeonLeadKernel::EnemyOnLeaderFloor(c->GetPositionZ() - leader->GetPositionZ()))
                continue;  // another floor: it does not aggro the leader
            nearest = std::min(nearest, leader->GetExactDist(c));
        }
        return nearest;
    }
}

// The way from a member to the leader along the navmesh, by the member's own path search:
// -1 when it cannot be measured (no navmesh, an end off the mesh), kUnreachableYd when there is
// no way, the path's length otherwise (a partial path plus what is left to the leader).
float DungeonPartyState::WayToLeader(Player* member, Player* leader)
{
    PathGenerator path(member);
    path.CalculatePath(leader->GetPositionX(), leader->GetPositionY(), leader->GetPositionZ());
    PathType const type = path.GetPathType();
    if (type & (PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY))
        return -1.0f;
    if (type & PATHFIND_NOPATH)
        return DungeonLeadKernel::kUnreachableYd;
    if (type & PATHFIND_SHORTCUT)
        return -1.0f;
    float length = path.getPathLength();
    if (type & PATHFIND_INCOMPLETE)
    {
        G3D::Vector3 const& end = path.GetActualEndPosition();
        length += leader->GetExactDist(end.x, end.y, end.z);
    }
    return length;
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

bool DungeonPartyState::IsEatingOrDrinking(Player* member)
{
    return member->IsSitState() &&
           (member->HasAuraType(SPELL_AURA_MOD_REGEN) || member->HasAuraType(SPELL_AURA_MOD_POWER_REGEN));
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

    // Near an enemy the walk is held for a member that is cut off from the leader
    // (DungeonLeadKernel::ApproachOffender): look for the enemy; the hold's clock is below.
    DungeonLeadKernel::ReadinessPolicy const policy = Policy();
    if (st && f.leaderAlive && f.leaderInWorld && !f.selfInCombat)
    {
        uint32 const clock = getMSTime();
        uint32 const now = clock ? clock : 1;  // 0 means "never" in the session state
        if (!st->approachScanTs || getMSTimeDiff(st->approachScanTs, now) >= kEnemyScanMs)
        {
            st->approachScanTs = now;
            st->approachEnemyYd = NearestEnemy(bot, policy.approachRange);
        }
        f.enemyNearYd = st->approachEnemyYd;
    }
    bool const enemyNear = DungeonLeadKernel::EnemyNear(f, policy);
    // The session's player asked the party to wait for their mana (DungeonLead::StepPartyChat).
    f.playerRest = st && st->playerRest.on;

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
        // A member below the route's authored jump while the leader is above it - a bot revived there, or a real
        // player who has jumped - stays there: the party does not wait for it, does not count its distance and does
        // not try to bring it up (DungeonLeadKernel::MemberLeftOut)
        if (member && st && member != bot)
            if (DungeonRoute const* jr = st->lfgId ? sDungeonRouteMgr.GetByLfgId(st->lfgId) : nullptr)
                if (DungeonRouteStep const* js = jr->JumpStep())
                    if (DungeonLeadKernel::MemberLeftOut(member->IsAlive(), member->GetMap() == bot->GetMap(),
                                                         member->GetPositionZ(), bot->GetPositionZ(), js->dropZ) ||
                        DungeonLead::JumpAirborne(*st, member, getMSTime()))  // in its flight: 350 yd of air is no distance
                        continue;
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
            m.isBot = DungeonLead::IsBotActor(member);
            m.alive = member->IsAlive();  // a ghost is DeathState::Dead too
            m.online = member->IsInWorld() && member->GetSession();
            m.sameMap = member->GetMap() == bot->GetMap();
            m.inCombat = CombatWithEnemy(bot, member);
            // Sitting is a wait only while eating or drinking (a regeneration aura) - bots sit
            // only for that; a player who just sits down does not hold the party.
            m.sitting = IsEatingOrDrinking(member);
            m.manaPct = member->GetPowerPct(POWER_MANA);
            m.usesMana = member->GetMaxPower(POWER_MANA) > 0;
            m.healthPct = member->GetHealthPct();
            if (m.sameMap)
            {
                m.distance = bot->GetDistance(member);
                m.levelDiff = std::fabs(member->GetPositionZ() - bot->GetPositionZ());
            }
            // A bot walking back after its death, far from the party, is judged by its distance
            // alone (returningFar), and its fight there is not the party's to wait in combat for
            // (rejoiningFar, for a bounded time): the recovery waits for the member instead.
            m.returningFar = st && DungeonLeadKernel::RejoinerFightsApart(DungeonLead::RunBackReturning(*st, member),
                                                                          m.sameMap, m.distance,
                                                                          sDungeonLeadConfig.dungeonLeadPartyHardRange);
            m.rejoiningFar = st && DungeonLeadKernel::RejoinerFightsApart(DungeonLead::RunBackFightExempt(*st, member),
                                                                          m.sameMap, m.distance,
                                                                          sDungeonLeadConfig.dungeonLeadPartyHardRange);
            // healers only (a sight check per member and tick is not free); the others' sight is
            // looked at below, with the way along the navmesh it is about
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

    // Near an enemy: whether each member is coming closer, and the way along the navmesh to a
    // member that is near by the straight line but cannot see the leader (another level, behind a
    // wall).
    if (enemyNear)
    {
        uint32 const now = getMSTime();
        for (size_t i = 0; i < f.members.size(); ++i)
        {
            Player* member = snap.members[i];
            if (member && DungeonLeadKernel::CountsForApproach(f.members[i]))
            {
                auto track = std::find_if(st->approachTracks.begin(), st->approachTracks.end(),
                                          [&](auto const& t) { return t.guid == member->GetGUID(); });
                if (track == st->approachTracks.end())
                {
                    st->approachTracks.push_back({member->GetGUID(), now ? now : 1, f.members[i].distance, true});
                    track = std::prev(st->approachTracks.end());
                }
                else if (getMSTimeDiff(track->ts, now) >= kTrackMs)
                {
                    // a look much older than the interval says nothing about the way it moves now
                    track->closing = getMSTimeDiff(track->ts, now) > 3 * kTrackMs ||
                                     track->dist - f.members[i].distance >= DungeonLeadKernel::kClosingYd;
                    track->dist = f.members[i].distance;
                    track->ts = now ? now : 1;
                }
                f.members[i].closing = track->closing;
            }
            if (!member || !DungeonLeadKernel::CountsForApproach(f.members[i]) || f.members[i].distance > policy.softRange)
                continue;
            // inside the soft range: sight of the leader and, without it, the way along the navmesh -
            // both remembered for a second
            auto memo = std::find_if(st->approachPaths.begin(), st->approachPaths.end(),
                                     [&](auto const& p) { return p.guid == member->GetGUID(); });
            if (memo == st->approachPaths.end())
            {
                st->approachPaths.push_back({member->GetGUID(), 0, -1.0f, 0, true});
                memo = std::prev(st->approachPaths.end());
            }
            if (!f.members[i].isHealerBySpec)
            {
                if (!memo->sightTs || getMSTimeDiff(memo->sightTs, now) >= kWayMemoMs)
                {
                    memo->sightTs = now ? now : 1;
                    memo->sight = member->IsWithinLOSInMap(bot);
                }
                f.members[i].lineOfSight = memo->sight;
            }
            if (!DungeonLeadKernel::NeedsPathProbe(f.members[i], policy))
                continue;
            if (!memo->ts || getMSTimeDiff(memo->ts, now) >= kWayMemoMs)
            {
                memo->ts = now ? now : 1;
                memo->length = WayToLeader(member, bot);
            }
            f.members[i].pathDistance = memo->length;
        }
    }

    // The approach hold's own clock: from the first member that holds the walk, whatever state the
    // session is in, to a second after the last (DungeonLeadKernel::StepApproachHold).
    if (st)
    {
        uint32 const clock = getMSTime();
        DungeonLeadKernel::ApproachHoldStep const step = DungeonLeadKernel::StepApproachHold(
            st->approachHold,
            DungeonLeadKernel::ApproachHoldCounts(st->state) &&
                DungeonLeadKernel::ApproachOffender(f, policy, DungeonLeadKernel::ReadyPurpose::Walk) >= 0,
            st->paused, clock ? clock : 1);
        f.heldMs = step.heldMs;
        f.approachSuppressed = step.suppressed;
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
    p.approachRange = DungeonLeadKernel::ApproachRange(sDungeonLeadConfig.dungeonLeadPullRange);
    return p;
}

DungeonLeadKernel::Readiness DungeonPartyState::Readiness(DungeonPartySnapshot const& snap,
                                                          DungeonLeadKernel::ReadyPurpose purpose)
{
    return DungeonLeadKernel::EvaluateReadiness(snap.facts, Policy(), purpose);
}
