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
#include "DungeonFleeGuard.h"
#include "DungeonLeadConfig.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "DungeonSimPlayer.h"
#include "Timer.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <list>

namespace
{
    // What the harmful periodic damage auras on a member take, in % of its maximum health per second: the
    // sum of every damage-over-time aura that is not a beneficial one, per its own tick (amount and
    // amplitude). The amount is what the aura took when it was applied or last recalculated.
    float HarmfulDotPctPerSec(Player* member)
    {
        uint32 const maxHealth = member->GetMaxHealth();
        if (!maxHealth)
            return 0.0f;
        float perSec = 0.0f;
        for (AuraType const type : {SPELL_AURA_PERIODIC_DAMAGE, SPELL_AURA_PERIODIC_DAMAGE_PERCENT})
            for (AuraEffect const* effect : member->GetAuraEffectsByType(type))
            {
                SpellInfo const* info = effect ? effect->GetSpellInfo() : nullptr;
                if (!info || info->IsPositive() || effect->GetAmplitude() <= 0)
                    continue;
                float amount = float(effect->GetAmount());
                if (type == SPELL_AURA_PERIODIC_DAMAGE_PERCENT)
                    amount = amount * float(maxHealth) / 100.0f;
                perSec += amount * 1000.0f / float(effect->GetAmplitude());
            }
        return 100.0f * perSec / float(maxHealth);
    }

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
            auto const ended = std::find_if(st.staleCombatEnded.begin(), st.staleCombatEnded.end(),
                                            [&](auto const& p) { return p.first == member->GetGUID(); });
            bool const before = ended != st.staleCombatEnded.end();
            uint32 const used = DungeonLeadKernel::StaleCombatGraceUsedMs(before, before ? GetMSTimeDiffToNow(ended->second) : 0);
            st.staleCombatSince.emplace_back(member->GetGUID(), getMSTime() - used);
            return DungeonLeadKernel::CombatCounts(inCombat, hasEnemy, used);
        }
        return DungeonLeadKernel::CombatCounts(inCombat, hasEnemy, GetMSTimeDiffToNow(it->second));
    }

    // How often the leader looks for an enemy near it, and how long a measured way to a member
    // holds: the party moves a few yards in that time, the walk reads the facts every tick.
    constexpr uint32 kEnemyScanMs = 500;
    constexpr uint32 kWayMemoMs = 1000;
    constexpr uint32 kTrackMs = 1000;

    // PlayerbotAI::IsHeal(member, bySpec) for a member of the session, worked out again only when the member's talents
    // (or class, level or active spec) are not what the last answer was worked out for: the same answer, without the walk
    // over its talents and the allocations of it on every pass.
    bool HealerBySpec(DungeonLeadState& st, Player* member)
    {
        uint64_t entrySum = 0;
        for (auto const& [spellId, talent] : member->GetTalentMap())
            entrySum += DungeonLeadKernel::TalentEntrySignature(spellId, talent ? talent->specMask : 0);
        uint64_t const signature = DungeonLeadKernel::TalentSignatureFinish(
            entrySum, uint32_t(member->getClass()), uint32_t(member->GetLevel()), uint32_t(member->GetActiveSpecMask()));
        uint64_t const guid = member->GetGUID().GetRawValue();
        auto it = std::find_if(st.healerSpecMemo.begin(), st.healerSpecMemo.end(),
                               [guid](DungeonLeadKernel::HealerSpecMemo const& m) { return m.guid == guid; });
        if (it != st.healerSpecMemo.end() && it->signature == signature)
            return it->healer;
        bool const healer = PlayerbotAI::IsHeal(member, /*bySpec*/ true);
        if (it == st.healerSpecMemo.end())
            st.healerSpecMemo.push_back({guid, signature, healer});
        else
        {
            it->signature = signature;
            it->healer = healer;
        }
        return healer;
    }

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

namespace
{
    // An enemy of a member's fight that is displaced: alive, hostile, in combat with the member (on its threat list) and under fear,
    // confusion or running for help - it has no victim then, so no attacker list shows it. `key` takes its guid and health.
    bool DisplacedOf(Player* leader, Player* member, DungeonLeadState const* st, uint64_t& key)
    {
        bool found = false;
        for (auto const& [guid, ref] : member->GetCombatManager().GetPvECombatRefs())
        {
            Unit* other = ref->GetOther(member);
            Creature* c = other ? other->ToCreature() : nullptr;
            if (!c || !c->IsInWorld() || !c->IsAlive() || c->IsPet() || c->IsTotem() || c->IsTrigger() || c->IsInEvadeMode() ||
                c->GetCreatureType() == CREATURE_TYPE_CRITTER || !c->IsHostileTo(leader) || c->GetMap() != member->GetMap() ||
                !(c->HasUnitState(UNIT_STATE_FLEEING | UNIT_STATE_CONFUSED) || c->HasAuraType(SPELL_AURA_MOD_FEAR) ||
                  c->HasAuraType(SPELL_AURA_MOD_CONFUSE) || DungeonLead::FleeGuard::RunningForHelp(c)) ||
                !DungeonLeadKernel::DisplacedCounts(true, member->GetDistance(c)))
                continue;
            if (st && DungeonLeadKernel::StuckIgnored(st->stuckIgnored, c->GetGUID().GetRawValue()))
                continue;
            found = true;
            key += c->GetGUID().GetRawValue() * 31u + uint64_t(c->GetHealthPct());
        }
        return found;
    }
}

bool DungeonPartyState::DisplacedEnemyAlive(Player* leader)
{
    Group* group = leader->GetGroup();
    if (!group)
        return false;
    DungeonLeadState const* st = sDungeonRouteMgr.HasState(leader->GetGUID()) ? &sDungeonRouteMgr.State(leader->GetGUID()) : nullptr;
    uint64_t key = 0;
    bool present = false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != leader->GetMap())
            continue;
        // a bot that walks back from afar fights apart: its enemies are not the party's to wait for
        if (st && m != leader &&
            DungeonLeadKernel::RejoinerFightsApart(DungeonLead::RunBackReturning(*st, m), true, leader->GetDistance(m),
                                                   sDungeonLeadConfig.dungeonLeadPartyHardRange))
            continue;
        present = DisplacedOf(leader, m, st, key) || present;
    }
    if (!st)
        return present;
    // bounded as the hold for an enemy on a member is: the same enemies at the same health for a minute are stale
    DungeonLeadState& mine = sDungeonRouteMgr.State(leader->GetGUID());
    uint32 const clock = getMSTime();
    return DungeonLeadKernel::EnemyOnPartyHolds(mine.displacedClock, present, key, clock ? clock : 1);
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
    bool const full = member->IsFullHealth() &&
                      (!member->GetMaxPower(POWER_MANA) || member->GetPower(POWER_MANA) >= member->GetMaxPower(POWER_MANA));
    return DungeonLeadKernel::EatsOrDrinks(
        member->IsSitState(), member->HasAuraType(SPELL_AURA_MOD_REGEN) || member->HasAuraType(SPELL_AURA_MOD_POWER_REGEN),
        member->HasAuraType(SPELL_AURA_OBS_MOD_HEALTH) || member->HasAuraType(SPELL_AURA_OBS_MOD_POWER), full);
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
        // A real player in the water out of reach: the party holds on the ground (DungeonLeadKernel::WaterHoldNext); never for a player
        // who is dead, on another map or a simulated one
        if (sDungeonLeadConfig.dungeonLeadDrownGuard && st && f.master.sameMap && f.master.alive &&
            !DungeonLead::IsSimulatedPlayer(master) && !DungeonLead::IsBotActor(master))
        {
            bool const inWater = master->IsInWater() || master->IsUnderWater();
            uint32 const clock = getMSTime();
            uint32 const nowMs = clock ? clock : 1;
            bool const hold = DungeonLeadKernel::WaterHoldSettled(
                DungeonLeadKernel::WaterHoldNext(st->waterHold, inWater, f.master.distance, policy.softRange), st->waterHold,
                st->waterHoldSinceTs != 0, st->waterHoldSinceTs ? getMSTimeDiff(st->waterHoldSinceTs, nowMs) : 0);
            f.waterHold = hold;
            if (hold != st->waterHold)
            {
                st->waterHold = hold;
                st->waterHoldSinceTs = nowMs;
                st->waterHoldExitTs = 0;
                DungeonLead::RecordEventV2(
                    leaderAI, "water_hold",
                    DungeonLeadKernel::JsonLine()
                        .Str("what", hold ? "start" : "end")
                        .Str("player", master->GetName())
                        .Num("distance", f.master.distance)
                        .Bool("player_under_water", master->IsUnderWater())
                        .Bool("leader_in_water", bot->IsInWater())
                        .Done());
            }
        }
        else if (st && st->waterHold)
        {
            st->waterHold = false;
            st->waterHoldSinceTs = 0;
            st->waterHoldExitTs = 0;
        }
        // A real player who has jumped down before the party did, with the leader still above the drop: he is not
        // "too far" - the party walks to the edge and follows him (DungeonLead::TickJumpStep)
        if (f.master.sameMap && f.master.alive && st && !DungeonLead::IsBotActor(master))
            if (DungeonRoute const* jr = st->lfgId ? sDungeonRouteMgr.GetByLfgId(st->lfgId) : nullptr)
                if (DungeonRouteStep const* js = jr->JumpStep())
                    if (DungeonLeadKernel::MemberStaysBelow(master->GetPositionZ(), bot->GetPositionZ(), js->dropZ))
                        f.master.distance = 0.0f;
        // A real player who is too far is waited for until he is back within the soft range
        // (DungeonLeadKernel::MasterWaitNext), not only inside the leash; never for a player who is dead or gone, whose
        // wait is its own
        if (st)
        {
            bool const was = st->masterWait;
            if (f.master.alive && f.master.online && f.master.inGroup)
            {
                uint32 const stillClock = getMSTime();
                uint32 const stillMs = DungeonLeadKernel::StepStill(
                    st->masterStill, was && f.master.sameMap, master->GetPositionX(), master->GetPositionY(),
                    master->GetPositionZ(), stillClock ? stillClock : 1);
                st->masterWait = DungeonLeadKernel::MasterWaitNext(was, f.master.sameMap, f.master.distance, policy, stillMs);
            }
            else
                st->masterWait = false;
            if (!st->masterWait)
                st->masterStill = DungeonLeadKernel::StillClock();
            // the wait begins: said once in party chat (the same throttle as the "waiting for you" of the walk)
            if (st->masterWait && !was)
            {
                uint32 const tellClock = getMSTime();
                uint32 const tellNow = tellClock ? tellClock : 1;
                if (DungeonLeadKernel::ThrottleOpen(st->farFromMasterTellTs != 0,
                                                    st->farFromMasterTellTs ? getMSTimeDiff(st->farFromMasterTellTs, tellNow) : 0,
                                                    DungeonLeadKernel::kFarTellMinMs))
                {
                    st->farFromMasterTellTs = tellNow;
                    leaderAI->TellMasterNoFacing("Dungeon lead: waiting for you to catch up");
                }
            }
            f.masterWaiting = st->masterWait;
        }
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
    if (st && !master)
        st->masterWait = false;  // no player to wait for, or his client is gone: that absence is its own wait

    if (!group)
        return snap;

    // An enemy with a party member as its victim: no walk on or pull while there is one (DungeonLeadKernel::PartyFacts::enemyOnParty).
    // Counted as the combat flag counts an enemy (EnemyCounts: on the member's map, within kStaleCombatFarYd of it), not for a
    // member that walks back from afar, and only while it is not stale (EnemyOnPartyHolds).
    {
        bool present = false;
        uint64_t key = 0;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != bot->GetMap())
                continue;
            if (st && m != bot &&
                DungeonLeadKernel::RejoinerFightsApart(DungeonLead::RunBackReturning(*st, m), true, bot->GetDistance(m),
                                                       sDungeonLeadConfig.dungeonLeadPartyHardRange))
                continue;
            for (Unit* a : m->getAttackers())
            {
                Creature* c = a ? a->ToCreature() : nullptr;
                if (!c || !c->IsInWorld() || !c->IsAlive() || c->IsPet() || c->IsTotem() || c->IsTrigger() ||
                    c->IsInEvadeMode() || (!c->IsHostileTo(bot) && c->GetVictim() != m) || c->GetMap() != m->GetMap() ||
                    !DungeonLeadKernel::EnemyCounts(true, m->GetDistance(c)))
                    continue;
                if (st && DungeonLeadKernel::StuckIgnored(st->stuckIgnored, c->GetGUID().GetRawValue()))
                    continue;
                present = true;
                key += c->GetGUID().GetRawValue() * 31u + uint64_t(c->GetHealthPct());
            }
            // a displaced enemy of the fight (feared, confused, running for help) holds as one on a member does
            present = DisplacedOf(bot, m, st, key) || present;
        }
        if (st)
        {
            uint32 const clock = getMSTime();
            f.enemyOnParty = DungeonLeadKernel::EnemyOnPartyHolds(st->enemyOnPartyClock, present, key, clock ? clock : 1);
        }
        else
            f.enemyOnParty = present;
    }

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
            m.isHealerBySpec = st ? HealerBySpec(*st, member) : PlayerbotAI::IsHeal(member, /*bySpec*/ true);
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
            // only a living member on the leader's map: another map's auras are not read from this thread
            m.dotPctPerSec = m.alive && m.sameMap ? HarmfulDotPctPerSec(member) : 0.0f;
            // the party's wait for a member's mana that has its way out: a bot damage dealer that does not drink (the clock
            // starts with the hold and ends when it sits, has its mana or is in a fight), a player who said `ready`
            if (st && !m.isSelf)
            {
                if (m.isBot)
                {
                    // given up on for this rest: the clock (below) ran out while the party waited for it
                    auto const it = st->dpsGateWaited.find(member->GetGUID().GetRawValue());
                    m.manaGateOff = it != st->dpsGateWaited.end() && DungeonLeadKernel::DpsDrinkGivenUp(it->second.first);
                }
                else if (st->playerManaReady)
                    m.manaGateOff = true;
            }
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

    // The give-up clock of a bot damage dealer that does not drink: it runs only while the party's wait is that bot's mana (the
    // readiness says LowDpsMana), not while a higher wait holds (a fight's end, a hurt member, a healer's mana) nor for a bot that
    // walks back from afar, and it ends when the bot sits, has its mana or is in a fight.
    if (st)
    {
        uint32 const raw = getMSTime();
        uint32 const now = raw ? raw : 1;
        bool const waitsForDps =
            DungeonLeadKernel::EvaluateReadiness(f, policy, DungeonLeadKernel::ReadyPurpose::Walk).status ==
            DungeonLeadKernel::ReadyStatus::LowDpsMana;
        std::map<uint64, std::pair<uint32, uint32>> kept;
        for (size_t i = 0; i < f.members.size() && i < snap.members.size(); ++i)
        {
            DungeonLeadKernel::PartyMemberFacts const& m = f.members[i];
            if (!snap.members[i] || !m.isBot || m.sitting || !DungeonLeadKernel::DpsManaLow(m, policy.dpsManaPct))
                continue;
            uint64 const key = snap.members[i]->GetGUID().GetRawValue();
            auto const old = st->dpsGateWaited.find(key);
            std::pair<uint32, uint32> entry = old != st->dpsGateWaited.end() ? old->second : std::make_pair(uint32(0), now);
            if (waitsForDps)
                entry.first = DungeonLeadKernel::DpsGateAdvance(entry.first, getMSTimeDiff(entry.second, now));
            entry.second = now;
            kept[key] = entry;
        }
        st->dpsGateWaited = std::move(kept);
    }

    // The player's `ready` for his own mana wait holds for this rest only: it ends when no real player is below a line any more
    // (or fights), so the next rest is waited for again.
    if (st && st->playerManaReady)
    {
        bool stillLow = false;
        for (DungeonLeadKernel::PartyMemberFacts const& m : f.members)
            if (!m.isBot && m.alive && m.sameMap && !m.inCombat && m.usesMana &&
                m.manaPct < (m.isHealerRole ? policy.playerHealerManaPct : policy.dpsManaPct))
                stillLow = true;
        if (!stillLow)
            st->playerManaReady = false;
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
    p.playerHealerManaPct = float(sDungeonLeadConfig.dungeonLeadPlayerHealerManaPct);
    p.dpsManaPct = float(sDungeonLeadConfig.dungeonLeadDpsManaPct);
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
