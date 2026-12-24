/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPullController.h"
#include "DungeonRouteMgr.h"
#include "DungeonEnemyCasts.h"

#include "Log.h"
#include "DatabaseEnv.h"
#include "QueryResult.h"  // Field/ResultSet are only forward-declared by DatabaseEnv.h

#include "ObjectMgr.h"
// Since the playerbots database moved from the core fork into mod-playerbots, DatabaseEnv.h no
// longer brings in PlayerbotsDatabase; older trees still ship it there.
#if __has_include("PlayerbotsDatabase.h")
#include "PlayerbotsDatabase.h"
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <utility>

void DungeonRouteMgr::Load()
{
    std::lock_guard<std::mutex> lock(mtx);
    routes.clear();

    QueryResult result = PlayerbotsDatabase.Query(
        "SELECT lfg_id, map_id, difficulty, name, step, kind, boss, IFNULL(entry, 0), IFNULL(x, 0), IFNULL(y, 0), "
        "IFNULL(z, 0), IFNULL(note, '') FROM playerbots_dungeon_route ORDER BY lfg_id, step");

    uint32 count = 0;
    uint32 unknownKinds = 0;
    uint64 digest = DungeonLeadKernel::Fnv1a64("");
    if (result)
    {
        do
        {
            Field* f = result->Fetch();
            uint32 lfgId = f[0].Get<uint32>();
            DungeonRoute& route = routes[lfgId];
            route.lfgId = lfgId;
            route.mapId = f[1].Get<uint32>();
            route.difficulty = f[2].Get<uint8>();
            route.name = f[3].Get<std::string>();

            DungeonRouteStep step;
            step.step = f[4].Get<uint32>();
            std::string kindStr = f[5].Get<std::string>();
            step.kind = ParseRouteKind(kindStr);
            step.boss = f[6].Get<std::string>();
            step.entry = f[7].Get<uint32>();
            step.x = f[8].Get<float>();
            step.y = f[9].Get<float>();
            step.z = f[10].Get<float>();
            step.note = f[11].Get<std::string>();

            // `stand=` is for boss, required, optional (not path anchors), event and heroic_only rows, `first=` for boss,
            // required and event rows (tools/validate_routes.py
            // rejects them elsewhere); a malformed token is no spot (DungeonLeadKernel::ParseStandNote)
            bool const fightRow = step.kind == DungeonRouteKind::Boss || step.kind == DungeonRouteKind::Required ||
                                  step.kind == DungeonRouteKind::Event;
            if (fightRow || step.kind == DungeonRouteKind::HeroicOnly ||
                (step.kind == DungeonRouteKind::Optional && step.entry > kPathAnchorEntry))
            {
                DungeonLeadKernel::StandNote const stand = DungeonLeadKernel::ParseStandNote(step.note);
                if (stand.kind == DungeonLeadKernel::StandNoteKind::Spot)
                {
                    step.hasStand = true;
                    step.standX = stand.x;
                    step.standY = stand.y;
                    step.standZ = stand.z;
                }
                else if (stand.kind == DungeonLeadKernel::StandNoteKind::Malformed)
                    LOG_ERROR("playerbots", "DungeonRouteMgr: malformed stand= in the note of lfg_id={} step={} '{}' - "
                              "ignored", lfgId, step.step, step.boss);
            }
            // `fight=spot` goes with a stand spot; anything else is no token
            DungeonLeadKernel::FightNoteKind const fight = DungeonLeadKernel::ParseFightNote(step.note);
            step.fightAtSpot = step.hasStand && fight == DungeonLeadKernel::FightNoteKind::Spot;
            anyFightAtSpot = anyFightAtSpot || step.fightAtSpot;
            if (fight != DungeonLeadKernel::FightNoteKind::None && !step.fightAtSpot)
                LOG_ERROR("playerbots", "DungeonRouteMgr: unusable fight= in the note of lfg_id={} step={} '{}' - "
                          "ignored", lfgId, step.step, step.boss);
            // `team=` is for rows with a creature or an object of one faction only; any other value is no token
            step.team = DungeonLeadKernel::ParseTeamNote(step.note);
            if (step.team == DungeonLeadKernel::TeamNoteKind::Malformed)
            {
                step.team = DungeonLeadKernel::TeamNoteKind::None;
                LOG_ERROR("playerbots", "DungeonRouteMgr: malformed team= in the note of lfg_id={} step={} '{}' - "
                          "ignored", lfgId, step.step, step.boss);
            }
            if (step.entry == kPathAnchorEntry)
            {
                // `near=` is for path anchor rows only: the one place the row is walked from
                DungeonLeadKernel::NearNote const zone = DungeonLeadKernel::ParseNearNote(step.note);
                if (zone.kind == DungeonLeadKernel::NearNoteKind::Zone)
                {
                    step.hasNear = true;
                    step.nearX = zone.x;
                    step.nearY = zone.y;
                    step.nearZ = zone.z;
                    step.nearR = zone.r;
                }
                else if (zone.kind == DungeonLeadKernel::NearNoteKind::Malformed)
                    LOG_ERROR("playerbots", "DungeonRouteMgr: malformed near= in the note of lfg_id={} step={} '{}' - "
                              "ignored", lfgId, step.step, step.boss);
            }
            // `drop=` is for a path anchor row: the landing of an authored jump (tools/validate_routes.py holds the same limits)
            if (step.IsPathAnchor())
            {
                DungeonLeadKernel::StandNote const drop = DungeonLeadKernel::ParseDropNote(step.note);
                if (drop.kind == DungeonLeadKernel::StandNoteKind::Spot &&
                    DungeonLeadKernel::CheckDropPlacement(step.x, step.y, step.z, drop.x, drop.y, drop.z) ==
                        DungeonLeadKernel::DropPlacement::Ok)
                {
                    step.hasDrop = true;
                    step.dropX = drop.x;
                    step.dropY = drop.y;
                    step.dropZ = drop.z;
                }
                else if (drop.kind != DungeonLeadKernel::StandNoteKind::None)
                    LOG_ERROR("playerbots", "DungeonRouteMgr: unusable drop= in the note of lfg_id={} step={} '{}' - "
                              "ignored", lfgId, step.step, step.boss);
            }
            if (fightRow)
            {
                // `first=` likewise: a token that is not a list of creature entries reorders nothing
                DungeonLeadKernel::FirstNote const first = DungeonLeadKernel::ParseFirstNote(step.note);
                if (first.kind == DungeonLeadKernel::FirstNoteKind::List)
                    step.killFirst = first.entries;
                else if (first.kind == DungeonLeadKernel::FirstNoteKind::Malformed)
                    LOG_ERROR("playerbots", "DungeonRouteMgr: malformed first= in the note of lfg_id={} step={} '{}' - "
                              "ignored", lfgId, step.step, step.boss);
            }

            // tools/validate_routes.py should already reject this before it ever reaches the
            // DB; a typo that slips through anyway is logged here instead of silently becoming a
            // non-walkable, non-mandatory step.
            if (step.kind == DungeonRouteKind::Unknown)
            {
                ++unknownKinds;
                LOG_ERROR("playerbots", "DungeonRouteMgr: unknown kind '{}' for lfg_id={} step={} '{}' - "
                          "treated as unwalkable/non-mandatory", kindStr, lfgId, step.step, step.boss);
            }

            // the note takes part: its tokens (encounter=, confirm=state, ...) change what a step does
            char coords[64];
            snprintf(coords, sizeof(coords), "%.2f|%.2f|%.2f", step.x, step.y, step.z);
            digest = DungeonLeadKernel::Fnv1a64(std::to_string(lfgId) + "|" + std::to_string(route.mapId) + "|" +
                                                    std::to_string(route.difficulty) + "|" + std::to_string(step.step) +
                                                    "|" + kindStr + "|" + step.boss + "|" + std::to_string(step.entry) +
                                                    "|" + coords + "|" + step.note + "\n",
                                                digest);
            route.steps.push_back(step);
            ++count;
        } while (result->NextRow());
    }

    // Each door row's world spawn (same entry and map, nearest within 10 yd of the row),
    // so a door that is not there can be checked against the instance's saved state for it. One
    // pass over the loaded gameobject spawns, at load time only.
    std::unordered_map<uint32, std::vector<DungeonRouteStep*>> doorsByEntry;
    std::unordered_map<DungeonRouteStep*, uint32> doorMap;
    for (auto& kv : routes)
        for (DungeonRouteStep& s : kv.second.steps)
            if (s.IsDoorObject() && s.HasPosition())
            {
                doorsByEntry[s.entry].push_back(&s);
                doorMap[&s] = kv.second.mapId;
            }
    uint32 doorsResolved = 0;
    if (!doorsByEntry.empty())
    {
        std::unordered_map<DungeonRouteStep*, float> bestDist2;
        for (auto const& kv : sObjectMgr->GetAllGOData())
        {
            auto it = doorsByEntry.find(kv.second.id);
            if (it == doorsByEntry.end())
                continue;
            for (DungeonRouteStep* s : it->second)
            {
                if (kv.second.mapid != doorMap[s])
                    continue;
                float const dx = kv.second.posX - s->x, dy = kv.second.posY - s->y, dz = kv.second.posZ - s->z;
                float const d2 = dx * dx + dy * dy + dz * dz;
                auto best = bestDist2.find(s);
                if (d2 < 100.0f && (best == bestDist2.end() || d2 < best->second))
                {
                    bestDist2[s] = d2;
                    s->doorSpawnId = kv.first;
                }
            }
        }
        doorsResolved = uint32(bestDist2.size());
    }

    // Every spawn point of each boss or optional row's creature on its map, for creatures with a
    // few spawn points at most: a pooled boss is alive at one of several points per instance and
    // the row names only one of them; an optional rare may not be spawned at all. One pass over
    // the loaded creature spawns, at load time only.
    constexpr size_t kMaxUniqueSpawnPoints = 4;
    std::unordered_map<uint32, std::vector<std::pair<DungeonRouteStep*, uint32>>> bossesByEntry;
    for (auto& kv : routes)
        for (DungeonRouteStep& s : kv.second.steps)
            if ((s.kind == DungeonRouteKind::Boss || s.kind == DungeonRouteKind::Optional) && s.HasPosition())
                bossesByEntry[s.entry].push_back({&s, kv.second.mapId});
    uint32 pooledBosses = 0;
    if (!bossesByEntry.empty())
    {
        for (auto const& kv : sObjectMgr->GetAllCreatureData())
        {
            auto it = bossesByEntry.find(kv.second.id);
            if (it == bossesByEntry.end())
                continue;
            for (auto const& [s, mapId] : it->second)
                if (kv.second.mapid == mapId)
                    s->spawnSpots.push_back({kv.first, kv.second.posX, kv.second.posY, kv.second.posZ});
        }
        for (auto& kv : bossesByEntry)
            for (auto const& [s, mapId] : kv.second)
            {
                // A boss needs them only when pooled (several points); an optional named mob (a
                // rare) also with one, to tell whether it is in the instance at all. More points
                // than that: a trash entry, the pack logic handles it.
                size_t const minPoints = s->kind == DungeonRouteKind::Boss ? 2 : 1;
                if (s->spawnSpots.size() < minPoints || s->spawnSpots.size() > kMaxUniqueSpawnPoints)
                {
                    s->spawnSpots.clear();
                    continue;
                }
                auto dist2 = [s = s](DungeonRouteStep::SpawnSpot const& p)
                {
                    float const dx = p.x - s->x, dy = p.y - s->y, dz = p.z - s->z;
                    return dx * dx + dy * dy + dz * dz;
                };
                std::sort(s->spawnSpots.begin(), s->spawnSpots.end(),
                          [&](DungeonRouteStep::SpawnSpot const& a, DungeonRouteStep::SpawnSpot const& b)
                          { return dist2(a) < dist2(b); });
                if (s->spawnSpots.size() > 1)
                    ++pooledBosses;
            }
    }

    // Boss rows: the encounter credited by the boss's death (instance_encounters through the
    // DungeonEncounter list of the row's map and difficulty) and the boss's static spawns, for the
    // instance's completed-encounter mask (DungeonLeadKernel::DecideBossState).
    uint32 bossesWithEncounter = 0;
    uint32 bossRows = 0;
    constexpr size_t kMaxBossSpawnIds = 8;
    std::unordered_map<uint32, std::vector<std::pair<DungeonRouteStep*, uint32>>> bossRowsByEntry;
    for (auto& kv : routes)
        for (DungeonRouteStep& s : kv.second.steps)
        {
            if (s.kind != DungeonRouteKind::Boss || !s.HasPosition())
                continue;
            ++bossRows;
            bossRowsByEntry[s.entry].push_back({&s, kv.second.mapId});
            uint32 const credit =
                DungeonLeadKernel::EncounterCreditEntry(DungeonLeadKernel::ParseEncounterNote(s.note), s.entry);
            if (!credit)
                continue;
            DungeonEncounterList const* encounters =
                sObjectMgr->GetDungeonEncounterList(kv.second.mapId, Difficulty(kv.second.difficulty));
            if (!encounters)
                continue;
            for (DungeonEncounter const* e : *encounters)
                if (e->creditType == ENCOUNTER_CREDIT_KILL_CREATURE && e->creditEntry == credit &&
                    e->dbcEntry->encounterIndex < uint32(DungeonLeadKernel::kEncounterBits))
                {
                    s.encounterBit = int8(e->dbcEntry->encounterIndex);
                    ++bossesWithEncounter;
                    break;
                }
        }
    if (!bossRowsByEntry.empty())
        for (auto const& kv : sObjectMgr->GetAllCreatureData())
        {
            auto it = bossRowsByEntry.find(kv.second.id);
            if (it == bossRowsByEntry.end())
                continue;
            for (auto const& [s, mapId] : it->second)
                if (s->encounterBit >= 0 && kv.second.mapid == mapId)
                    s->bossSpawnIds.push_back(kv.first);
        }
    for (auto& kv : routes)
        for (DungeonRouteStep& s : kv.second.steps)
            if (s.bossSpawnIds.size() > kMaxBossSpawnIds)
                s.bossSpawnIds.clear();  // a trash entry: its spawns say nothing about one boss

    routeRows = count;
    routeDigest = result ? DungeonLeadKernel::Hex64(digest) : std::string("unknown");
    LOG_INFO("playerbots", "Loaded {} dungeon route steps for {} LFD entries ({} unknown kind, {}/{} door spawns, "
             "{} bosses with several spawn points, {}/{} bosses with an instance encounter, digest {})", count,
             routes.size(), unknownKinds, doorsResolved, uint32(doorMap.size()), pooledBosses, bossesWithEncounter,
             bossRows, routeDigest);
}

void DungeonRouteMgr::EnsureLoaded()
{
    std::call_once(loadOnce, [this] { Load(); });
}

std::string DungeonRouteMgr::RouteDigest()
{
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(mtx);
    return routeDigest;
}

uint32 DungeonRouteMgr::RouteRows()
{
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(mtx);
    return routeRows;
}

bool DungeonRouteMgr::AnyFightAtSpot()
{
    EnsureLoaded();
    return anyFightAtSpot;
}

DungeonRoute const* DungeonRouteMgr::GetByLfgId(uint32 lfgId)
{
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(mtx);
    auto it = routes.find(lfgId);
    return it == routes.end() ? nullptr : &it->second;
}

std::vector<DungeonRoute const*> DungeonRouteMgr::GetByMap(uint32 mapId, uint32 difficulty)
{
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(mtx);
    std::vector<DungeonRoute const*> out;
    for (auto const& kv : routes)
        if (kv.second.mapId == mapId && kv.second.difficulty == difficulty)
            out.push_back(&kv.second);
    return out;
}

DungeonLeadState& DungeonRouteMgr::Begin(ObjectGuid guid)
{
    std::lock_guard<std::mutex> lock(mtx);
    DungeonLeadState& st = states[guid];
    st = DungeonLeadState();
    return st;
}

DungeonLeadState& DungeonRouteMgr::State(ObjectGuid guid)
{
    {
        std::lock_guard<std::mutex> lock(mtx);
        auto it = states.find(guid);
        if (it != states.end())
            return it->second;
    }
    // No session: nothing is created - an entry is a session, and only Begin() makes one. The
    // caller gets an empty state that is thrown away, in a state no session-driving code works on,
    // and the miss is logged: it is a caller that skipped its HasState() check.
    static std::atomic<uint32> misses{0};
    uint32 const n = ++misses;
    if (n <= 20 || n % 1000 == 0)
        LOG_ERROR("playerbots.dungeonlead",
                  "[DungeonLead] session state asked for guid {} which has no session ({} so far) - answered "
                  "with an empty state that is discarded", guid.GetCounter(), n);
    thread_local DungeonLeadState none;
    none = DungeonLeadState();
    none.state = DungeonLeadKernel::LeadState::Stopping;
    return none;
}

void DungeonRouteMgr::ResetState(ObjectGuid guid)
{
    RunEndObserver observer;
    DungeonRunTag tag;
    {
        std::lock_guard<std::mutex> lock(mtx);
        auto it = states.find(guid);
        if (it == states.end())
            return;
        if (queueRunObserver && it->second.origin == DungeonLeadSessionOrigin::Queue)
        {
            observer = queueRunObserver;
            tag = MakeRunTag(it->second);
        }
        states.erase(it);
    }
    DungeonPullController::ForgetLeader(guid);
    DungeonLead::EnemyCastsClose(guid.GetRawValue());
    if (observer)
        observer(guid, tag);
}

void DungeonRouteMgr::SetQueueRunObserver(RunEndObserver observer)
{
    std::lock_guard<std::mutex> lock(mtx);
    queueRunObserver = std::move(observer);
}

void DungeonRouteMgr::ResetRouteProgress(ObjectGuid guid)
{
    std::lock_guard<std::mutex> lock(mtx);
    auto it = states.find(guid);
    if (it != states.end())
        it->second.ResetRouteProgress();
}

bool DungeonRouteMgr::GetEntrance(DungeonRoute const& route, Entrance& out)
{
    {
        std::lock_guard<std::mutex> lock(mtx);
        auto it = entranceByLfg.find(route.lfgId);
        if (it != entranceByLfg.end())
        {
            out = it->second;
            return true;
        }
    }

    DungeonRouteStep const* first = route.RecoveryPoint();
    Entrance e;
    float bestDist = -1.f;
    // The teleport store is only reachable per trigger id; ids are small (WotLK < ~6000) and this
    // runs once per route, so a bounded scan is fine.
    for (uint32 id = 1; id < 20000; ++id)
    {
        AreaTriggerTeleport const* t = sObjectMgr->GetAreaTriggerTeleport(id);
        if (!t || t->target_mapId != route.mapId)
            continue;
        float const d = first ? std::hypot(t->target_X - first->x, t->target_Y - first->y) : 0.f;
        if (bestDist < 0.f || d < bestDist)
        {
            bestDist = d;
            e.x = t->target_X;
            e.y = t->target_Y;
            e.z = t->target_Z;
            e.o = t->target_Orientation;
            e.fromTrigger = true;
        }
    }
    if (!e.fromTrigger)
    {
        if (!first)
            return false;
        e.x = first->x;
        e.y = first->y;
        e.z = first->z;
    }
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] entrance for lfg {} ({}): ({:.1f},{:.1f},{:.1f}) from {}",
             route.lfgId, route.name, e.x, e.y, e.z, e.fromTrigger ? "entrance teleport" : "first route step");

    std::lock_guard<std::mutex> lock(mtx);
    entranceByLfg[route.lfgId] = e;
    out = e;
    return true;
}

bool DungeonRouteMgr::HasState(ObjectGuid guid)
{
    std::lock_guard<std::mutex> lock(mtx);
    return states.count(guid) != 0;
}

bool DungeonRouteMgr::LeadershipRequestCurrent(ObjectGuid guid, uint32 generation)
{
    std::lock_guard<std::mutex> lock(mtx);
    auto it = states.find(guid);
    if (it == states.end())
        return false;
    DungeonLeadState const& st = it->second;
    return generation && st.leadershipGeneration == generation &&
           (st.state == DungeonLeadKernel::LeadState::Starting || st.state == DungeonLeadKernel::LeadState::Stopping);
}

std::vector<ObjectGuid> DungeonRouteMgr::GetActiveSessionGuids()
{
    std::lock_guard<std::mutex> lock(mtx);
    std::vector<ObjectGuid> guids;
    guids.reserve(states.size());
    for (auto const& kv : states)
        guids.push_back(kv.first);
    return guids;
}

bool DungeonRouteMgr::IsStepKilled(uint32 instanceId, uint32 entry)
{
    std::lock_guard<std::mutex> lock(mtx);
    auto it = killedByInstance.find(instanceId);
    return it != killedByInstance.end() && it->second.count(entry) > 0;
}

void DungeonRouteMgr::MarkStepKilled(uint32 instanceId, uint32 entry)
{
    std::lock_guard<std::mutex> lock(mtx);
    killedByInstance[instanceId].insert(entry);
}

void DungeonRouteMgr::ClearStepKilled(uint32 instanceId, uint32 entry)
{
    std::lock_guard<std::mutex> lock(mtx);
    auto it = killedByInstance.find(instanceId);
    if (it != killedByInstance.end())
        it->second.erase(entry);
}

void DungeonRouteMgr::ClearInstance(uint32 instanceId)
{
    std::lock_guard<std::mutex> lock(mtx);
    killedByInstance.erase(instanceId);
    killsByInstance.erase(instanceId);
}

void DungeonRouteMgr::RememberKill(uint32 instanceId, uint32 entry, float x, float y, float z)
{
    // a 5-man instance has a few hundred creatures; the cap only guards against a runaway caller
    constexpr size_t kMaxKillsPerInstance = 2000;
    std::lock_guard<std::mutex> lock(mtx);
    std::vector<RememberedKill>& kills = killsByInstance[instanceId];
    if (kills.size() < kMaxKillsPerInstance)
        kills.push_back({entry, x, y, z});
}

bool DungeonRouteMgr::KilledNear(uint32 instanceId, uint32 entry, float x, float y, float z, float radius)
{
    std::lock_guard<std::mutex> lock(mtx);
    auto it = killsByInstance.find(instanceId);
    if (it == killsByInstance.end())
        return false;
    return KilledNearPoint(it->second, entry, x, y, z, radius);
}

char const* ToString(DungeonRunOutcome v)
{
    switch (v)
    {
        case DungeonRunOutcome::Running:  return "running";
        case DungeonRunOutcome::Complete: return "complete";
        case DungeonRunOutcome::Partial:  return "partial";
        case DungeonRunOutcome::Blocked:  return "blocked";
        case DungeonRunOutcome::Failed:   return "failed";
        case DungeonRunOutcome::Aborted:  return "aborted";
    }
    return "unknown";
}

char const* ToString(DungeonFailureDomain v)
{
    switch (v)
    {
        case DungeonFailureDomain::None:            return "none";
        case DungeonFailureDomain::Navigation:       return "navigation";
        case DungeonFailureDomain::PartyCoordination: return "party_coordination";
        case DungeonFailureDomain::PullPlanning:     return "pull_planning";
        case DungeonFailureDomain::Combat:           return "combat";
        case DungeonFailureDomain::Encounter:        return "encounter";
        case DungeonFailureDomain::Recovery:         return "recovery";
        case DungeonFailureDomain::Infrastructure:   return "infrastructure";
    }
    return "unknown";
}

char const* ToString(DungeonFailureReason v)
{
    switch (v)
    {
        case DungeonFailureReason::None:             return "none";
        case DungeonFailureReason::PathFailed:        return "path_failed";
        case DungeonFailureReason::ObjectiveTimeout:  return "objective_timeout";
        case DungeonFailureReason::BossEvade:         return "boss_evade";
        case DungeonFailureReason::PartyWipe:         return "party_wipe";
        case DungeonFailureReason::PlayerMissing:     return "player_missing";
        case DungeonFailureReason::UnsupportedEvent:  return "unsupported_event";
        case DungeonFailureReason::InternalInvariant: return "internal_invariant";
        case DungeonFailureReason::RouteDataInvalid:  return "route_data_invalid";
        case DungeonFailureReason::SessionStalled:    return "session_stalled";
        case DungeonFailureReason::LeaderDisconnected: return "leader_disconnected";
        case DungeonFailureReason::StragglerLimit:    return "straggler_limit";
        case DungeonFailureReason::RecoveryTimeout:   return "recovery_timeout";
        case DungeonFailureReason::DifficultyMismatch: return "difficulty_mismatch";
        case DungeonFailureReason::InstanceReset:     return "instance_reset";
        case DungeonFailureReason::TeleportRepeated:  return "teleport_repeated";
        case DungeonFailureReason::SetupMismatch:     return "setup_mismatch";
    }
    return "unknown";
}

char const* ToString(DungeonLeadSessionOrigin v)
{
    switch (v)
    {
        case DungeonLeadSessionOrigin::Manual:     return "manual";
        case DungeonLeadSessionOrigin::AutoCanary: return "auto_canary";
        case DungeonLeadSessionOrigin::Queue:      return "queue";
    }
    return "unknown";
}
