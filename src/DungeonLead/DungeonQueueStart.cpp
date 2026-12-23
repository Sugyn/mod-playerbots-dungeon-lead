/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonQueueStart.h"

#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteMgr.h"
#include "DungeonSimPlayer.h"
#include "DBCStores.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "GroupMgr.h"
#include "LFGMgr.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "Timer.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace
{
    constexpr uint32 kTickMs = 5000;

    struct Breakup
    {
        ObjectGuid group;
        ObjectGuid player;
        ObjectGuid tank;
        DungeonRunTag tag;
        uint32 sinceTs = 0;       // when it was scheduled
        uint32 routeEndTs = 0;    // when the route of the run ended
    };
    std::vector<Breakup> g_breakups;  // under g_breakupMtx: scheduled from bot AI (map threads)
    // A queue run whose route has ended and whose bots wait for the dungeon finder to report the
    // dungeon finished before they leave. The finder is read in the world update only.
    struct RunWatch
    {
        DungeonLead::QueueRunReport report;
        uint32 routeEndTs = 0;
        bool told = false;  // the party has been told how the run ended
    };
    std::vector<RunWatch> g_watches;  // under g_breakupMtx
    std::mutex g_breakupMtx;
    // Groups this tick has decided for already (a start, a player tank, an unsupported dungeon), with
    // the instance it decided in: the same group in another instance - or a new group that got a
    // freed group id - is a new run. Entries of groups that are gone are dropped. A session of any
    // origin counts as a decision too: once one has led the group in an instance, the queue start
    // never starts another there (a player who stopped it has said how they want to play).
    std::map<ObjectGuid, uint32> g_handled;
    std::mutex g_handledMtx;  // sessions start from the world update and from bot AI

    void MarkHandled(ObjectGuid group, uint32 instanceId)
    {
        std::lock_guard<std::mutex> lock(g_handledMtx);
        g_handled[group] = instanceId;
    }

    void ClearHandled(ObjectGuid group)
    {
        std::lock_guard<std::mutex> lock(g_handledMtx);
        g_handled.erase(group);
    }

    void PruneHandled()
    {
        std::lock_guard<std::mutex> lock(g_handledMtx);
        for (auto it = g_handled.begin(); it != g_handled.end();)
            if (!sGroupMgr->GetGroupByGUID(it->first.GetCounter()))
                it = g_handled.erase(it);
            else
                ++it;
    }

    bool Handled(Group* group, Player* player)
    {
        std::lock_guard<std::mutex> lock(g_handledMtx);
        auto it = g_handled.find(group->GetGUID());
        return it != g_handled.end() && it->second == player->GetInstanceId();
    }

    // The party's own message, said by one of its bots (the player sees it in party chat).
    void SayToParty(Group* group, Player* preferred, std::string const& text)
    {
        Player* speaker = preferred;
        if (!speaker || !GET_PLAYERBOT_AI(speaker))
        {
            speaker = nullptr;
            for (GroupReference* ref = group->GetFirstMember(); ref && !speaker; ref = ref->next())
                if (Player* m = ref->GetSource())
                    if (m->IsInWorld() && DungeonLead::IsBotActor(m) && GET_PLAYERBOT_AI(m))
                        speaker = m;
        }
        if (speaker)
            GET_PLAYERBOT_AI(speaker)->SayToParty(text);
    }

    bool IsPlayerLike(Player* p)
    {
        return p && !DungeonLead::IsBotActor(p);
    }

    char const* FinderStateName(lfg::LfgState state)
    {
        switch (state)
        {
            case lfg::LFG_STATE_NONE:             return "none";
            case lfg::LFG_STATE_ROLECHECK:        return "rolecheck";
            case lfg::LFG_STATE_QUEUED:           return "queued";
            case lfg::LFG_STATE_PROPOSAL:         return "proposal";
            case lfg::LFG_STATE_BOOT:             return "boot";
            case lfg::LFG_STATE_DUNGEON:          return "dungeon";
            case lfg::LFG_STATE_FINISHED_DUNGEON: return "finished_dungeon";
            case lfg::LFG_STATE_RAIDBROWSER:      return "raidbrowser";
        }
        return "?";
    }

    // The run's event after its session: the lineage of the run (event_seq included) comes from the
    // tag, which this advances.
    void RecordQueueEvent(ObjectGuid tank, DungeonRunTag& tag, char const* event, DungeonLeadKernel::JsonLine& payload)
    {
        DungeonLead::RecordRunEventAfterSession(tank, tag, event, payload.Done());
    }

    void RecordBreakupDropped(ObjectGuid tank, DungeonRunTag& tag, char const* reason, bool classified, uint32 sinceRouteEnd)
    {
        DungeonLeadKernel::JsonLine j;
        j.Str("phase", "dropped").Str("reason", reason).Bool("classified", classified).Num("since_route_end_ms", sinceRouteEnd);
        RecordQueueEvent(tank, tag, "queue_breakup", j);
    }

    // The same run's entries: its tank, run and group.
    bool SameRun(ObjectGuid tankA, DungeonRunTag const& tagA, ObjectGuid groupA, ObjectGuid tankB,
                 DungeonRunTag const& tagB, ObjectGuid groupB)
    {
        return tankA == tankB && tagA.runId == tagB.runId && groupA == groupB;
    }

    // Tells the party how a queue run's route ended, once the dungeon finder can be asked, records
    // that, and schedules the bots' leaving when the finder reports the dungeon finished. The lock
    // only guards the lists: the work (chat, telemetry, the finder) runs on copies outside it, and
    // its results are put back by run - an entry may have been refreshed meanwhile (the observer).
    void RunWatches(uint32 now)
    {
        std::vector<RunWatch> work;
        {
            std::lock_guard<std::mutex> lock(g_breakupMtx);
            work = g_watches;
        }
        std::vector<bool> remove(work.size(), false);
        std::vector<Breakup> scheduled;
        for (size_t n = 0; n < work.size(); ++n)
        {
            RunWatch& w = work[n];
            DungeonLead::QueueRunReport& r = w.report;
            uint32 const sinceEnd = getMSTimeDiff(w.routeEndTs, now);
            Group* group = sGroupMgr->GetGroupByGUID(r.group.GetCounter());
            // a party the player has left has no run to wait for
            if (!group || (!r.player.IsEmpty() && !group->IsMember(r.player)))
            {
                RecordBreakupDropped(r.tank, r.tag, group ? "player_left" : "group_gone", w.told, sinceEnd);
                remove[n] = true;
                continue;
            }
            lfg::LfgState const state = sLFGMgr->GetState(group->GetGUID());
            bool const finished = state == lfg::LFG_STATE_FINISHED_DUNGEON;
            bool const finishedAtEnd = finished && !w.told;  // the finder had it finished when the end was told
            if (!w.told)
            {
                w.told = true;
                DungeonLeadKernel::QueueRunEnd const kind =
                    DungeonLeadKernel::DecideQueueRunEnd(finished, r.routeComplete, r.fullScope);
                DungeonLeadKernel::JsonLine j;
                j.Str("branch", DungeonLeadKernel::ToString(kind))
                    .Str("finder_state", FinderStateName(state))
                    .Bool("finder_finished", finished)
                    .Bool("route_complete", r.routeComplete)
                    .Str("route_outcome", ToString(r.tag.outcome))
                    .Str("route_scope", r.scope)
                    .Num("unmodeled_parts", r.unmodeledParts)
                    .Bool("player_in_group", !r.player.IsEmpty())
                    .Num("since_route_end_ms", sinceEnd);
                RecordQueueEvent(r.tank, r.tag, "queue_run_end", j);
                switch (kind)
                {
                    case DungeonLeadKernel::QueueRunEnd::Finished:
                        SayToParty(group, nullptr, "Dungeon lead: the dungeon is done - the lead is yours and the bots leave the group in a moment. Thanks for the run!");
                        break;
                    case DungeonLeadKernel::QueueRunEnd::RouteDone:
                        SayToParty(group, nullptr, "Dungeon lead: the route is done but the dungeon finder does not show the "
                                                   "dungeon as finished - the lead is yours, the party stays with you");
                        break;
                    case DungeonLeadKernel::QueueRunEnd::ModelDone:
                        SayToParty(group, nullptr, "Dungeon lead: the modeled route is done, " + std::to_string(r.unmodeledParts) +
                                                   " part(s) of this dungeon are not modeled - the lead is yours, the party stays with you");
                        break;
                    case DungeonLeadKernel::QueueRunEnd::RouteEnded:
                        SayToParty(group, nullptr, "Dungeon lead: the route ends here - the lead is yours, the party stays with you");
                        break;
                }
            }
            else if (finished)
                SayToParty(group, nullptr, "Dungeon lead: the dungeon is done - the bots leave the group in a moment. Thanks for the run!");
            if (!finished)
                continue;
            Breakup b;
            b.group = r.group;
            b.player = r.player;
            b.tank = r.tank;
            b.tag = r.tag;
            b.sinceTs = now;
            b.routeEndTs = w.routeEndTs;
            DungeonLeadKernel::JsonLine j;
            j.Str("phase", "scheduled")
                .Num("delay_ms", DungeonLeadKernel::kQueueBreakupDelayMs)
                .Str("trigger", finishedAtEnd ? "route_end" : "finder_finished_later")
                .Num("since_route_end_ms", sinceEnd);
            RecordQueueEvent(b.tank, b.tag, "queue_breakup", j);
            scheduled.push_back(b);
            remove[n] = true;
        }
        std::lock_guard<std::mutex> lock(g_breakupMtx);
        for (size_t n = 0; n < work.size(); ++n)
        {
            RunWatch const& w = work[n];
            for (auto it = g_watches.begin(); it != g_watches.end(); ++it)
            {
                if (!SameRun(it->report.tank, it->report.tag, it->report.group, w.report.tank, w.report.tag, w.report.group))
                    continue;
                if (remove[n])
                    g_watches.erase(it);
                else
                {
                    // what was done to it; its event numbering never goes back past what was written
                    it->told = w.told;
                    it->report.tag.eventSeq = std::max(it->report.tag.eventSeq, w.report.tag.eventSeq);
                }
                break;
            }
        }
        for (Breakup const& b : scheduled)
            g_breakups.push_back(b);
    }

    // The lineage of a run whose session state has just been erased: its last event_seq.
    void OnQueueRunStateGone(ObjectGuid tank, DungeonRunTag const& gone)
    {
        auto refresh = [&](ObjectGuid t, DungeonRunTag& tag)
        {
            if (t != tank || tag.runId != gone.runId)
                return;
            uint32 const seq = std::max(tag.eventSeq, gone.eventSeq);
            tag = gone;
            tag.eventSeq = seq;
        };
        std::lock_guard<std::mutex> lock(g_breakupMtx);
        for (RunWatch& w : g_watches)
            refresh(w.report.tank, w.report.tag);
        for (Breakup& b : g_breakups)
            refresh(b.tank, b.tag);
    }

    // The due break-ups run on copies outside the lock (the group removal runs core hooks); each is
    // taken off the list once done, by run.
    void RunBreakups(uint32 now)
    {
        std::vector<Breakup> due;
        {
            std::lock_guard<std::mutex> lock(g_breakupMtx);
            for (Breakup const& b : g_breakups)
                if (getMSTimeDiff(b.sinceTs, now) >= DungeonLeadKernel::kQueueBreakupDelayMs)
                    due.push_back(b);
        }
        for (Breakup& b : due)
        {
            if (Group* group = sGroupMgr->GetGroupByGUID(b.group.GetCounter()))
            {
                // every bot of the group, offline ones too; the player's own characters stay
                std::vector<ObjectGuid> bots;
                for (Group::MemberSlot const& slot : group->GetMemberSlots())
                {
                    // only server bots leave (random and AddClass), never a player's own characters
                    Player* m = ObjectAccessor::FindConnectedPlayer(slot.guid);
                    bool const serverBot = (RandomPlayerbotMgr::instance().IsRandomBot(slot.guid.GetCounter()) ||
                                            RandomPlayerbotMgr::instance().IsAddclassBot(slot.guid.GetCounter())) &&
                                           (!m || DungeonLead::IsBotActor(m));
                    if (!serverBot)
                        continue;
                    bots.push_back(slot.guid);
                    // nobody of the group keeps the player as its master after it leaves
                    if (PlayerbotAI* ai = m ? GET_PLAYERBOT_AI(m) : nullptr)
                        if (Player* master = ai->GetMaster())
                            if (master->GetGUID() == b.player)
                                ai->SetMaster(nullptr);
                }
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue run done - {} bot(s) leave the group", bots.size());
                for (ObjectGuid const& g : bots)
                    if (Group* still = sGroupMgr->GetGroupByGUID(b.group.GetCounter()))
                        still->RemoveMember(g, GROUP_REMOVEMETHOD_LEAVE);
                // the player stays: the group is read again, as it may be gone with its last bot
                Group* after = sGroupMgr->GetGroupByGUID(b.group.GetCounter());
                bool const inPlace = after && !b.player.IsEmpty() && after->IsMember(b.player);
                DungeonLeadKernel::JsonLine j;
                j.Str("phase", "carried_out")
                    .Num("bots", uint32(bots.size()))
                    .Num("waited_ms", getMSTimeDiff(b.sinceTs, now))
                    .Num("since_route_end_ms", getMSTimeDiff(b.routeEndTs, now))
                    .Bool("player_in_place", inPlace)
                    .Num("members_left", after ? uint32(after->GetMembersCount()) : 0u);
                RecordQueueEvent(b.tank, b.tag, "queue_breakup", j);
            }
            else
                RecordBreakupDropped(b.tank, b.tag, "group_gone", true, getMSTimeDiff(b.routeEndTs, now));
        }
        if (due.empty())
            return;
        std::lock_guard<std::mutex> lock(g_breakupMtx);
        for (Breakup const& b : due)
            for (auto it = g_breakups.begin(); it != g_breakups.end(); ++it)
                if (SameRun(it->tank, it->tag, it->group, b.tank, b.tag, b.group))
                {
                    g_breakups.erase(it);
                    break;
                }
    }
}

void DungeonLead::WatchQueueRun(QueueRunReport const& report)
{
    RunWatch w;
    w.report = report;
    w.routeEndTs = getMSTime();
    std::lock_guard<std::mutex> lock(g_breakupMtx);
    g_watches.push_back(w);
}

void DungeonLead::NoteSessionStart(Group* group, uint32 instanceId)
{
    // only a dungeon-finder group in its dungeon is the queue start's business
    if (group && group->isLFGGroup() && instanceId)
        MarkHandled(group->GetGUID(), instanceId);
}

void DungeonLead::QueueStartTick()
{
    static uint32 lastTs = 0;
    uint32 const now = getMSTime();
    if (lastTs && getMSTimeDiff(lastTs, now) < kTickMs)
        return;
    lastTs = now;
    static bool observing = false;
    if (!observing)
    {
        observing = true;
        sDungeonRouteMgr.SetQueueRunObserver(OnQueueRunStateGone);
    }
    RunWatches(now);
    RunBreakups(now);
    PruneHandled();
    if (!sDungeonLeadConfig.dungeonLeadQueueAutoStart)
        return;

    // The players are collected under the holder's lock and acted on after it is released: starting a
    // session changes strategies, leadership and groups.
    std::vector<ObjectGuid> candidates;
    {
        std::shared_lock<std::shared_mutex> lock(*HashMapHolder<Player>::GetLock());
        for (auto const& kv : ObjectAccessor::GetPlayers())
            if (kv.second && kv.second->IsInWorld() && IsPlayerLike(kv.second))
                candidates.push_back(kv.first);
    }
    for (ObjectGuid const& candidate : candidates)
    {
        Player* player = ObjectAccessor::FindPlayer(candidate);
        if (!player || !player->IsInWorld() || !IsPlayerLike(player))
            continue;
        Group* group = player->GetGroup();
        if (!group || Handled(group, player))
            continue;

        DungeonLeadKernel::QueueStartFacts f;
        f.lfgGroup = group->isLFGGroup();
        if (!f.lfgGroup)
            continue;
        f.playerPresent = true;
        uint32 const lfgId = sLFGMgr->GetDungeon(group->GetGUID(), true);
        DungeonRoute const* route = lfgId ? sDungeonRouteMgr.GetByLfgId(lfgId) : nullptr;
        f.routeKnown = route != nullptr;
        LFGDungeonEntry const* entry = lfgId ? sLFGDungeonStore.LookupEntry(lfgId) : nullptr;
        f.inDungeon = entry ? player->GetMapId() == entry->MapID : player->GetMap()->IsDungeon();

        Player* tank = nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->GetSource();
            if (!m)
                continue;
            PlayerbotAI* ai = GET_PLAYERBOT_AI(m);
            if (ai && (DungeonLead::HasSession(ai) || DungeonLead::IsOn(ai)))
                f.sessionRunning = true;
            if (m->IsInCombat())
                f.inCombat = true;
            // the role it queued in; its spec only when the finder has none for it
            uint8 const queued = sLFGMgr->GetRoles(m->GetGUID()) &
                                 (lfg::PLAYER_ROLE_TANK | lfg::PLAYER_ROLE_HEALER | lfg::PLAYER_ROLE_DAMAGE);
            bool const isTank = queued ? (queued & lfg::PLAYER_ROLE_TANK) != 0 : PlayerbotAI::IsTank(m);
            if (!isTank)
                continue;
            if (IsPlayerLike(m))
                f.tankIsPlayer = true;
            else if (!tank && ai && m->IsInWorld() && m->IsAlive() && m->GetMapId() == player->GetMapId() &&
                     m->GetInstanceId() == player->GetInstanceId())
                tank = m;
        }
        f.tankBotReady = tank != nullptr;

        switch (DungeonLeadKernel::DecideQueueStart(f))
        {
            case DungeonLeadKernel::QueueStart::Nothing:
            case DungeonLeadKernel::QueueStart::Wait:
                break;
            case DungeonLeadKernel::QueueStart::SessionSeen:
            case DungeonLeadKernel::QueueStart::PlayerTanks:
                MarkHandled(group->GetGUID(), player->GetInstanceId());
                break;
            case DungeonLeadKernel::QueueStart::NotSupported:
                MarkHandled(group->GetGUID(), player->GetInstanceId());
                SayToParty(group, tank, "Dungeon lead: no route for this dungeon - the party plays it the usual way");
                break;
            case DungeonLeadKernel::QueueStart::Start:
            {
                MarkHandled(group->GetGUID(), player->GetInstanceId());
                PlayerbotAI* tankAI = GET_PLAYERBOT_AI(tank);
                tankAI->SetMaster(player);
                // a simulated player follows its leader, as in a party sent in directly
                if (DungeonLead::IsSimulatedPlayer(player))
                    if (PlayerbotAI* simAI = GET_PLAYERBOT_AI(player))
                        simAI->SetMaster(tank);
                // a simulated player's run is a validation run: it reports its result
                bool const ok = DungeonLead::StartSession(tankAI, group, DungeonLeadSessionOrigin::Queue, player,
                                                          /*testMode*/ DungeonLead::IsSimulatedPlayer(player));
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue group of {} in lfg {}: {} leads - StartSession={}",
                         player->GetName(), lfgId, tank->GetName(), ok);
                if (!ok)
                {
                    tankAI->SetMaster(nullptr);
                    // a party that does not fit its tier is recorded once and left alone: trying it again on the
                    // next tick would only write the same records again
                    if (!DungeonLead::LastStartWasSetupMismatch())
                        ClearHandled(group->GetGUID());
                }
                break;
            }
        }
    }
}
