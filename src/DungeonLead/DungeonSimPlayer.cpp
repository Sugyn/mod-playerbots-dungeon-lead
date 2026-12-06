/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonSimPlayer.h"

#include "Common.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonTestBotPool.h"
#include "DungeonLeadKernels.h"
#include "DungeonPartyChat.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "GroupMgr.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"
#include "PlayerbotMgr.h"
#include "RandomPlayerbotMgr.h"
#include "Timer.h"

#include <atomic>
#include <mutex>
#include <random>
#include <unordered_map>
#include <vector>

using DungeonLeadKernel::SimAction;

namespace
{
    constexpr uint32 kGlobalTickMs = 1000;
    // A logout that has not happened this long after its planned return did not happen at all.
    constexpr uint32 kLogoutGraceMs = 30 * IN_MILLISECONDS;

    struct SimState
    {
        uint32 seed = 0;
        std::mt19937 rng;
        ObjectGuid self;
        ObjectGuid leader;  // the leader of the session it last played in
        ObjectGuid group;   // its group when it logged out: a player's logout keeps the group
        uint32 backSeenTs = 0;  // first seen in the world after logging back in
        SimAction action = SimAction::Follow;
        uint32 actionSince = 0;
        uint32 actionMs = 0;
        uint32 lastDecideTs = 0;
        bool loggedOut = false;
        bool remark = false;  // logged back in: its own strategies and the masters to set again
        bool left = false;
        uint32 deadSince = 0;
        uint32 rezAfterMs = 0;
        bool relogin = false;     // a login was asked for and has not been seen in the world yet
        uint32 rezRoll = 0;       // the draw for the wait after a scripted death, taken with the action
        uint32 restRoll = 0;      // the draw for what it says and how little mana it has left, taken with a rest
        bool rezRollSet = false;
        std::string name;  // its character's name, kept for events written while it is offline
        // events the session could not take at their moment (see SimEvent), oldest first
        struct Held
        {
            SimAction action;
            std::string phase;
            uint32 ms;
            uint32 plannedMs;
            uint32 ts;
        };
        std::vector<Held> held;
    };
    // A simulated player released while its login was still on its way: taken out again when it lands.
    struct DeferredLogout
    {
        ObjectGuid guid;
        uint32 since = 0;
    };
    constexpr uint32 kDeferredLogoutLimitMs = 2 * MINUTE * IN_MILLISECONDS;
    std::vector<DeferredLogout> g_deferredLogouts;  // world thread only

    // Which characters are simulated players: read from every thread (the teleport hook, bot AI).
    std::mutex g_mtx;
    std::unordered_map<uint64, uint32> g_marked;  // guid -> seed
    std::atomic<size_t> g_markedCount{0};          // the fast path while none is marked
    // Teleports of simulated players waiting for the world update (any thread appends).
    struct TeleportRecord
    {
        ObjectGuid sim;
        std::string who;
        uint32 fromMap = 0;
        uint32 toMap = 0;
        float x = 0.f, y = 0.f, z = 0.f;
        bool byResurrection = false;
        uint32 ts = 0;
    };
    constexpr size_t kTeleportRecordMax = 64;
    std::mutex g_teleportMtx;
    std::vector<TeleportRecord> g_teleports;
    // The script state: world thread only (GuardActiveSessions, SimPlayersTick, the test pool).
    std::unordered_map<uint64, SimState> g_state;

    SimState& StateFor(ObjectGuid guid, uint32 seed)
    {
        auto it = g_state.find(guid.GetRawValue());
        if (it == g_state.end())
        {
            SimState s;
            s.seed = seed;
            s.rng.seed(seed);
            s.self = guid;
            it = g_state.emplace(guid.GetRawValue(), s).first;
        }
        return it->second;
    }

    // The leader whose session it plays in, while that session exists. Not tied to the leader's
    // strategies: an external reset (a bot's login resets the party's) takes them away for a moment
    // while the session goes on.
    PlayerbotAI* SessionLeaderAI(SimState const& s)
    {
        Player* leader = s.leader ? ObjectAccessor::FindPlayer(s.leader) : nullptr;
        PlayerbotAI* ai = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
        return ai && DungeonLead::HasSession(ai) ? ai : nullptr;
    }

    void WriteSimEvent(PlayerbotAI* leaderAI, std::string const& who, SimAction action, char const* phase, uint32 ms,
                       uint32 seed, uint32 plannedMs, uint32 delayedMs)
    {
        DungeonLeadKernel::JsonLine payload;
        payload.Str("who", who)
            .Str("action", DungeonLeadKernel::ToString(action))
            .Str("phase", phase)
            .Num("ms", ms)
            .Num("seed", seed);
        if (plannedMs)
            payload.Num("planned_ms", plannedMs);
        if (delayedMs)
            payload.Num("delayed_ms", delayedMs);
        DungeonLead::RecordEvent(leaderAI, "sim_player",
                                 who + " " + DungeonLeadKernel::ToString(action) + " " + phase, payload.Done());
    }

    // Written once the leader resolves: events held meanwhile, in order; one held past its bound is
    // only logged.
    void FlushHeld(SimState& s, PlayerbotAI* leaderAI, uint32 now)
    {
        if (s.held.empty())
            return;
        if (!leaderAI)
        {
            // still unresolved: what has waited past its bound is given up (logged)
            for (auto it = s.held.begin(); it != s.held.end();)
            {
                uint32 const waited = getMSTimeDiff(it->ts, now);
                if (DungeonLeadKernel::SimEventHoldExpired(waited))
                {
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] simulated player {} {} {} not recorded (held {} ms)",
                             s.name, DungeonLeadKernel::ToString(it->action), it->phase, waited);
                    it = s.held.erase(it);
                }
                else
                    ++it;
            }
            return;
        }
        for (SimState::Held const& h : s.held)
        {
            uint32 const delayed = getMSTimeDiff(h.ts, now);
            if (DungeonLeadKernel::SimEventHoldExpired(delayed))
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] simulated player {} {} {} not recorded (held {} ms)", s.name,
                         DungeonLeadKernel::ToString(h.action), h.phase, delayed);
            else
                WriteSimEvent(leaderAI, s.name, h.action, h.phase.c_str(), h.ms, s.seed, h.plannedMs, delayed ? delayed : 1);
        }
        s.held.clear();
    }

    // Recorded in the session it plays in (the event is written exactly once): at once when the leader
    // resolves, held and written when it does while the session still exists, only logged when there is
    // no session. `ms` is the time the phase is about (the planned duration at a start, the time
    // actually passed at an end); `plannedMs` the planned duration of the action it belongs to (0 = none).
    void SimEvent(SimState& s, PlayerbotAI* leaderAI, std::string const& who, SimAction action, char const* phase,
                  uint32 ms, uint32 plannedMs = 0)
    {
        uint32 const now = getMSTime();
        switch (DungeonLeadKernel::RouteSimEvent(leaderAI != nullptr, s.leader && sDungeonRouteMgr.HasState(s.leader)))
        {
            case DungeonLeadKernel::SimEventRoute::Write:
                FlushHeld(s, leaderAI, now);
                WriteSimEvent(leaderAI, who, action, phase, ms, s.seed, plannedMs, 0);
                return;
            case DungeonLeadKernel::SimEventRoute::Hold:
                if (s.held.size() >= DungeonLeadKernel::kSimEventHoldMax)
                    s.held.erase(s.held.begin());
                s.held.push_back({action, phase, ms, plannedMs, now});
                return;
            case DungeonLeadKernel::SimEventRoute::LogOnly:
                break;
        }
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] simulated player {} {} {} ({} ms of {} planned, no session)",
                 who, DungeonLeadKernel::ToString(action), phase, ms, plannedMs);
    }

    // The simulated player's own movement: its follow strategy, or standing (its AI, not the module).
    void SetStanding(Player* sim, bool stand)
    {
        if (PlayerbotAI* ai = GET_PLAYERBOT_AI(sim))
            ai->ChangeStrategy(stand ? "-follow,+stay" : "-stay,+follow", BOT_STATE_NON_COMBAT);
    }

    // A masterless bot login leaves its group (mod-playerbots' login check); a player who logs back
    // in is still in theirs. Give it back its group once its login has settled.
    constexpr uint32 kLoginSettleMs = 5 * IN_MILLISECONDS;
    // How long it keeps trying to be back in its group before it gives up (and records that).
    constexpr uint32 kRejoinLimitMs = 30 * IN_MILLISECONDS;
    // A resurrection offered and never taken stops holding back its own revive after this long.
    constexpr uint32 kRezRequestHoldMs = 60 * IN_MILLISECONDS;

    // Back in the world after a logout: its group again, its release waits for its script again, it
    // follows the leader again, and the leader's session has its player back.
    void Remark(SimState& s, Player* sim, uint32 now, PlayerbotAI* leaderAI)
    {
        PlayerbotAI* simAI = GET_PLAYERBOT_AI(sim);
        if (!simAI)
            return;
        if (!s.backSeenTs)
        {
            s.backSeenTs = now;
            if (s.relogin)
            {
                // in the world again: the absence as it was, from the logout to now
                s.relogin = false;
                SimEvent(s, leaderAI, sim->GetName(), SimAction::Logout, "online", getMSTimeDiff(s.actionSince, now),
                         s.actionMs);
            }
        }
        uint32 const back = getMSTimeDiff(s.backSeenTs, now);
        if (back < kLoginSettleMs)
            return;
        // its group again - checked on every pass until it holds (the login's own group handling
        // may still be on its way), and given up on after kRejoinLimitMs
        if (s.group && (!sim->GetGroup() || sim->GetGroup()->GetGUID() != s.group))
        {
            Group* own = sGroupMgr->GetGroupByGUID(s.group.GetCounter());
            if (!own || own->IsFull() || back >= kRejoinLimitMs)
            {
                SimEvent(s, leaderAI, sim->GetName(), SimAction::Logout, "rejoin_failed", back);
                s.group = ObjectGuid::Empty;
            }
            else
            {
                if (Group* other = sim->GetGroup())
                    other->RemoveMember(sim->GetGUID());
                own->AddMember(sim);
                return;  // the next pass checks it
            }
        }
        simAI->ChangeStrategy("+dungeon lead run back", BOT_STATE_DEAD);
        Player* leader = s.leader ? ObjectAccessor::FindPlayer(s.leader) : nullptr;
        Group* group = sim->GetGroup();
        if (leader && group && group->IsMember(leader->GetGUID()))
        {
            simAI->SetMaster(leader);
            // the leader's own AI: the parameter is the AI of the session leader, which may be gone
            if (PlayerbotAI* tankAI = GET_PLAYERBOT_AI(leader))
                if (DungeonLead::HasSession(tankAI) &&  // the state exists: State() creates none
                    sDungeonRouteMgr.State(leader->GetGUID()).masterGuid == sim->GetGUID())
                    tankAI->SetMaster(sim);
        }
        s.remark = false;
        s.backSeenTs = 0;
        s.group = ObjectGuid::Empty;
    }

    // What runs on time whether or not a session still runs: logging back in, being resurrected,
    // an action running out.
    void TimedStep(SimState& s, uint32 now)
    {
        PlayerbotAI* leaderAI = SessionLeaderAI(s);
        Player* sim = ObjectAccessor::FindPlayer(s.self);
        if (sim)
            s.name = sim->GetName();
        // an offline character is still named by what was seen of it
        std::string const name = !s.name.empty() ? s.name : std::to_string(s.self.GetCounter());
        FlushHeld(s, leaderAI, now);

        if (s.loggedOut)
        {
            uint32 const away = getMSTimeDiff(s.actionSince, now);
            if (sim)
            {
                if (away < s.actionMs + kLogoutGraceMs)
                    return;  // the logout is still on its way
                s.loggedOut = false;  // it never went
                s.action = SimAction::Follow;
                s.remark = true;
                s.group = ObjectGuid::Empty;  // it never left: nothing to rejoin
                SimEvent(s, leaderAI, name, SimAction::Logout, "failed", away, s.actionMs);
            }
            else
            {
                if (away < s.actionMs)
                    return;
                s.loggedOut = false;
                s.action = SimAction::Follow;
                s.remark = true;
                s.relogin = true;
                RandomPlayerbotMgr::instance().AddPlayerBot(s.self, 0);
                SimEvent(s, leaderAI, name, SimAction::Logout, "back", away, s.actionMs);
                return;
            }
        }
        if (!sim || !sim->IsInWorld())
            return;
        // The dungeon finder's accept resets a bot's AI: its release keeps waiting for the script.
        if (PlayerbotAI* ai = GET_PLAYERBOT_AI(sim))
            if (!ai->HasStrategy("dungeon lead run back", BOT_STATE_DEAD))
                ai->ChangeStrategy("+dungeon lead run back", BOT_STATE_DEAD);
        if (s.remark)
            Remark(s, sim, now, leaderAI);

        // dead: it waits, then accepts a resurrection (a party healer may bring it back earlier)
        if (!sim->IsAlive())
        {
            if (!s.deadSince)
            {
                s.deadSince = now;
                bool const scripted = s.rezRollSet;
                s.rezAfterMs = DungeonLeadKernel::SimActionMs(
                    SimAction::Die, scripted ? s.rezRoll : s.rng() % 1000, sDungeonLeadConfig.dungeonLeadValidationSimAbsenceScale);
                s.rezRollSet = false;
                if (!scripted)  // killed by the dungeon: its wait is planned here
                    SimEvent(s, leaderAI, name, SimAction::Die, "start", s.rezAfterMs, s.rezAfterMs);
            }
            // Like a player who ran back to the corpse: it revives there only when no fight is on
            // around it (a party resurrection may come any time).
            bool fightNear = false;
            if (Group* group = sim->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref && !fightNear; ref = ref->next())
                    if (Player* p = ref->GetSource())
                        fightNear = p->IsAlive() && p->IsInCombat() && p->GetMap() == sim->GetMap();
            uint32 const deadMs = getMSTimeDiff(s.deadSince, now);
            bool const rezOffered = sim->isResurrectRequested() && deadMs < s.rezAfterMs + kRezRequestHoldMs;
            if (deadMs >= s.rezAfterMs && !fightNear && !rezOffered)
            {
                sim->ResurrectPlayer(0.5f);
                sim->SpawnCorpseBones();
                SimEvent(s, leaderAI, name, SimAction::Die, "back", getMSTimeDiff(s.deadSince, now), s.rezAfterMs);
                s.deadSince = 0;
            }
            return;
        }
        if (s.deadSince)
        {
            SimEvent(s, leaderAI, name, SimAction::Die, "resurrected", getMSTimeDiff(s.deadSince, now), s.rezAfterMs);
            s.deadSince = 0;
        }

        // an action running out
        if (s.action != SimAction::Follow && getMSTimeDiff(s.actionSince, now) >= s.actionMs)
        {
            if (s.action == SimAction::Away)
                sim->RemovePlayerFlag(PLAYER_FLAGS_AFK);
            SetStanding(sim, false);
            // done drinking: it says so as a player does, in party chat
            if (s.action == SimAction::Rest)
                DungeonLead::SayInPartyChat(sim, DungeonLeadKernel::SimReadySay(s.restRoll >> 8));
            SimEvent(s, leaderAI, name, s.action, "end", getMSTimeDiff(s.actionSince, now), s.actionMs);
            s.action = SimAction::Follow;
        }
    }
}

void DungeonLead::MarkSimulatedPlayer(Player* player, uint32_t seed)
{
    if (!player)
        return;
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        g_marked[player->GetGUID().GetRawValue()] = seed;
        g_markedCount = g_marked.size();
    }
    // A fresh mark starts a fresh script: nothing of an earlier one (its random stream, a "leave" it
    // played, a logout in progress) carries over to the new seed.
    g_state.erase(player->GetGUID().GetRawValue());
    // Its release waits for its script, as a player decides when to release (see SimPlayerHoldsRelease).
    if (PlayerbotAI* ai = GET_PLAYERBOT_AI(player))
        ai->ChangeStrategy("+dungeon lead run back", BOT_STATE_DEAD);
}

void DungeonLead::UnmarkSimulatedPlayer(uint64_t guidRaw)
{
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        g_marked.erase(guidRaw);
        g_markedCount = g_marked.size();
    }
    auto it = g_state.find(guidRaw);
    if (it == g_state.end())
        return;
    // Released while it is logged out, or while a login it asked for is still on its way: it stays
    // out (a released test bot is an offline character), and a login that lands after the release
    // is taken out again, so it never stays in the world unleased.
    if (it->second.relogin)
    {
        ObjectGuid const guid(guidRaw);
        Player* p = ObjectAccessor::FindPlayer(guid);
        if (!p || !p->IsInWorld())
            g_deferredLogouts.push_back({guid, getMSTime()});
    }
    g_state.erase(it);
}

bool DungeonLead::IsSimulatedPlayer(Player* player)
{
    if (!player || !g_markedCount.load(std::memory_order_relaxed))
        return false;
    std::lock_guard<std::mutex> lock(g_mtx);
    return g_marked.count(player->GetGUID().GetRawValue()) != 0;
}

bool DungeonLead::IsSimulatedPlayerGuid(uint64_t guidRaw)
{
    if (!guidRaw || !g_markedCount.load(std::memory_order_relaxed))
        return false;
    std::lock_guard<std::mutex> lock(g_mtx);
    return g_marked.count(guidRaw) != 0;
}

bool DungeonLead::SimPlayerHoldsRelease(Player* player)
{
    return IsSimulatedPlayer(player);
}

void DungeonLead::SimPlayerTeleported(Player* player, uint32_t mapId, float x, float y, float z)
{
    if (!IsSimulatedPlayer(player))
        return;
    // The hook runs on whichever thread moves the character (its own map's, as a ghost on a
    // graveyard map): only the facts are taken here; the session's record is the world update's.
    TeleportRecord r;
    r.sim = player->GetGUID();
    r.who = player->GetName();
    r.fromMap = player->GetMapId();
    r.toMap = mapId;
    r.x = x;
    r.y = y;
    r.z = z;
    // Accepting a resurrection moves a player to where it was cast (the core teleports before it
    // revives, as for a client's accept) - the player's own step, not the module's.
    r.byResurrection = !player->IsAlive() && player->isResurrectRequested();
    r.ts = getMSTime();
    std::lock_guard<std::mutex> lock(g_teleportMtx);
    if (g_teleports.size() < kTeleportRecordMax)
        g_teleports.push_back(r);
}

namespace
{
    // Teleports of simulated players taken since the last pass, judged against their session: only
    // one during a session, after its start, is recorded (entering or leaving the dungeon is not).
    void DrainTeleports()
    {
        std::vector<TeleportRecord> records;
        {
            std::lock_guard<std::mutex> lock(g_teleportMtx);
            records.swap(g_teleports);
        }
        for (TeleportRecord const& r : records)
        {
            auto it = g_state.find(r.sim.GetRawValue());
            PlayerbotAI* leaderAI = it != g_state.end() ? SessionLeaderAI(it->second) : nullptr;
            if (!leaderAI)
                continue;  // no session of its own to record in
            DungeonLeadState const& st = sDungeonRouteMgr.State(it->second.leader);  // exists: it has a session
            bool const afterStart = st.sessionStartTs && getMSTimeDiff(st.sessionStartTs, r.ts) < 0x7fffffffu;
            if (!afterStart || !DungeonLeadKernel::IsActive(st.state))
                continue;
            if (r.byResurrection)
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] simulated player {} accepted a resurrection: map {} -> {}",
                         r.who, r.fromMap, r.toMap);
            else
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] simulated player {} teleported during a session: map {} -> {}",
                          r.who, r.fromMap, r.toMap);
            DungeonLead::RecordEvent(leaderAI, "sim_player", r.who + " teleported",
                                     DungeonLeadKernel::JsonLine()
                                         .Str("who", r.who)
                                         .Str("action", "teleported")
                                         .Str("phase", r.byResurrection ? "resurrection" : "observed")
                                         .Num("from_map", r.fromMap)
                                         .Num("to_map", r.toMap)
                                         .Num("to_x", r.x)
                                         .Num("to_y", r.y)
                                         .Num("to_z", r.z)
                                         .Done());
        }
    }
}

void DungeonLead::SimPlayersTick()
{
    if (g_state.empty() && g_deferredLogouts.empty())
    {
        if (g_markedCount.load(std::memory_order_relaxed))
        {
            std::lock_guard<std::mutex> lock(g_teleportMtx);
            g_teleports.clear();  // nobody to record them for
        }
        return;
    }
    static uint32 lastTs = 0;
    uint32 const now = getMSTime();
    if (lastTs && getMSTimeDiff(lastTs, now) < kGlobalTickMs)
        return;
    lastTs = now;
    DrainTeleports();
    for (auto it = g_deferredLogouts.begin(); it != g_deferredLogouts.end();)
    {
        Player* p = ObjectAccessor::FindPlayer(it->guid);
        bool done = false;
        if (p && p->IsInWorld())
        {
            // a character the pool has leased again since is somebody else's now
            if (!DungeonLead::IsTestBotLeased(it->guid))
            {
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] simulated player {} logged in after its release - logged out again",
                         p->GetName());
                RandomPlayerbotMgr::instance().LogoutPlayerBot(it->guid);
            }
            done = true;
        }
        else if (getMSTimeDiff(it->since, now) >= kDeferredLogoutLimitMs)
            done = true;
        it = done ? g_deferredLogouts.erase(it) : it + 1;
    }
    for (auto& kv : g_state)
        if (!kv.second.left)
            TimedStep(kv.second, now);
}

void DungeonLead::SimPlayerTick(PlayerbotAI* leaderAI, DungeonLeadState& st)
{
    if (!leaderAI || st.masterGuid.IsEmpty())
        return;
    uint32 seed = 0;
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto it = g_marked.find(st.masterGuid.GetRawValue());
        if (it == g_marked.end())
            return;
        seed = it->second;
    }
    SimState& s = StateFor(st.masterGuid, seed);
    Player* leader = leaderAI->GetBot();
    s.leader = leader->GetGUID();
    if (s.left || s.loggedOut || s.remark)
        return;
    Player* sim = ObjectAccessor::FindPlayer(st.masterGuid);
    if (!sim || !sim->IsInWorld() || !sim->IsAlive() || s.deadSince)
        return;  // SimPlayersTick() brings it back

    uint32 const now = getMSTime();
    if (s.action != SimAction::Follow || (s.lastDecideTs && getMSTimeDiff(s.lastDecideTs, now) < DungeonLeadKernel::kSimDecideMs))
        return;
    if (!s.lastDecideTs)
    {
        s.lastDecideTs = now;  // the first decision after a minute of playing along
        return;
    }
    s.lastDecideTs = now;

    bool partyInCombat = false;
    if (Group* group = leader->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* p = ref->GetSource())
                if (p->IsInCombat())
                    partyInCombat = true;
    SimAction const next = DungeonLeadKernel::ChooseSimAction(s.rng() % 1000, partyInCombat);
    if (next == SimAction::Follow)
        return;
    std::string const name = sim->GetName();
    s.name = name;
    if (next == SimAction::Logout && sim->GetGroup() && sim->GetGroup()->isLFGGroup())
    {
        // A bot's masterless login leaves its group, and leaving a dungeon-finder group takes it out
        // of the dungeon: a player's logout keeps both. Not played in a finder group.
        SimEvent(s, leaderAI, name, SimAction::Logout, "skipped", 0);
        return;
    }
    if (next == SimAction::Rest && sim->GetMaxPower(POWER_MANA) == 0)
    {
        // no mana pool, nothing to run out of
        SimEvent(s, leaderAI, name, SimAction::Rest, "skipped", 0);
        return;
    }
    s.action = next;
    s.actionSince = now;
    uint32 const scale = sDungeonLeadConfig.dungeonLeadValidationSimAbsenceScale;
    s.actionMs = DungeonLeadKernel::SimActionMs(next, s.rng() % 1000, scale);
    if (next == SimAction::Die)
    {
        // the wait after the death is drawn right after the action's own draw, as it always was; its
        // plan is what this start reports
        s.rezRoll = s.rng() % 1000;
        s.rezRollSet = true;
        s.actionMs = DungeonLeadKernel::SimActionMs(next, s.rezRoll, scale);
    }
    if (next == SimAction::Rest)
        s.restRoll = uint32(s.rng());
    SimEvent(s, leaderAI, name, next, "start", s.actionMs, s.actionMs);
    switch (next)
    {
        case SimAction::Rest:
            // Like Die and Away, scripted state: it has spent its mana, it stands where it is, and it
            // says so in party chat (the chat handler and the module's hook hear it as any player's
            // words). What it does next - drinking, if its class AI has a drink - is its own.
            SetStanding(sim, true);
            sim->SetPower(POWER_MANA, sim->GetMaxPower(POWER_MANA) * DungeonLeadKernel::SimRestManaPct(s.restRoll) / 100);
            DungeonLead::SayInPartyChat(sim, DungeonLeadKernel::SimRestSay(s.restRoll));
            break;
        case SimAction::Lag:
        case SimAction::Still:
            SetStanding(sim, true);
            break;
        case SimAction::Away:
            sim->SetPlayerFlag(PLAYER_FLAGS_AFK);
            SetStanding(sim, true);
            break;
        case SimAction::Die:
            sim->KillPlayer();
            s.action = SimAction::Follow;  // SimPlayersTick() brings it back
            break;
        case SimAction::Logout:
            // The leader's master would point at a deleted player: the session waits for its
            // player by st.masterGuid meanwhile, and gets it back when it logs in (Remark).
            s.loggedOut = true;
            s.group = sim->GetGroup() ? sim->GetGroup()->GetGUID() : ObjectGuid::Empty;
            leaderAI->SetMaster(nullptr);
            RandomPlayerbotMgr::instance().LogoutPlayerBot(st.masterGuid);
            break;
        case SimAction::Leave:
            s.left = true;
            if (Group* group = sim->GetGroup())
                group->RemoveMember(sim->GetGUID());
            break;
        default:
            break;
    }
}
