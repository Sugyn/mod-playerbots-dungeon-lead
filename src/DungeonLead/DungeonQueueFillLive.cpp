/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonQueueFillLive.h"

#include "DBCStores.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonQueueFill.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "DungeonTestBotPool.h"
#include "Group.h"
#include "GroupMgr.h"
#include "InstanceSaveMgr.h"
#include "LFGMgr.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "Timer.h"
#include "World.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

#include <algorithm>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>

// the finder's role bits are the ones the kernel decides with
static_assert(DungeonLeadKernel::kFillRoleLeader == uint8(lfg::PLAYER_ROLE_LEADER) &&
                  DungeonLeadKernel::kFillRoleTank == uint8(lfg::PLAYER_ROLE_TANK) &&
                  DungeonLeadKernel::kFillRoleHealer == uint8(lfg::PLAYER_ROLE_HEALER) &&
                  DungeonLeadKernel::kFillRoleDamage == uint8(lfg::PLAYER_ROLE_DAMAGE),
              "dungeon finder roles differ from the core");

namespace
{
    using namespace DungeonLeadKernel;

    struct FillBot
    {
        std::string name;
        ObjectGuid guid;
        uint8_t role = kFillRoleDamage;
        uint8_t classId = 0;
        uint32_t level = 0;
    };

    enum class Phase : uint8_t { Gathering, Queued, Running };

    struct Fill
    {
        ObjectGuid player;
        std::string playerName;
        uint32_t lfgId = 0;
        uint8_t playerRole = kFillRoleDamage;
        uint32_t level = 0;
        Phase phase = Phase::Gathering;
        std::vector<FillBot> bots;
        uint32_t startMs = 0;
        uint32_t queuedMs = 0;
        uint32_t proposalAfterMs = 0;  // from the join to the first proposal, 0 = none seen
        uint32_t groupedAfterMs = 0;
        uint32_t runningSince = 0;
        uint32_t retries = 0;
        ObjectGuid group;  // the finder group, once it is made
        uint32_t keptOut = 0;          // random bots taken out of the finder for this dungeon while the fill queued
        uint32_t foreignMembers = 0;   // members of the finder's group that are neither the player nor a bot of the fill
        bool recorded = false;
    };

    std::vector<Fill> g_fills;                      // world thread only
    std::set<uint64_t> g_failedJoin;                // players whose fill failed and who are still in the queue they joined

    char const* RoleText(uint8_t role)
    {
        return role == kFillRoleTank ? "tank" : role == kFillRoleHealer ? "healer" : "dps";
    }

    std::string UtcNow()
    {
        time_t const t = time(nullptr);
        struct tm tmBuf {};
        gmtime_r(&t, &tmBuf);
        char buf[32];
        strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tmBuf);
        return buf;
    }

    bool InFinder(ObjectGuid guid)
    {
        lfg::LfgState const s = sLFGMgr->GetState(guid);
        return s == lfg::LFG_STATE_QUEUED || s == lfg::LFG_STATE_PROPOSAL;
    }

    // The one record of a fill (DungeonLeadCampaigns.jsonl): the bots, the level, how long the finder took, how it ended.
    void Record(Fill& f, FillResult result)
    {
        if (f.recorded)
            return;
        f.recorded = true;
        std::string bots = "[";
        for (size_t i = 0; i < f.bots.size(); ++i)
        {
            FillBot const& b = f.bots[i];
            bots += (i ? "," : "") + JsonLine()
                                         .Str("name", b.name)
                                         .Num("class", uint32_t(b.classId))
                                         .Str("role", RoleText(b.role))
                                         .Num("level", b.level)
                                         .Done();
        }
        bots += "]";
        JsonLine j;
        j.Num("schema_version", uint32_t(kTelemetrySchemaVersion))
            .Str("record", "queue_fill")
            .Str("time", UtcNow())
            .Str("player", f.playerName)
            .Num("lfg_id", f.lfgId)
            .Str("player_role", RoleText(f.playerRole))
            .Num("level", f.level)
            .Raw("bots", bots)
            .Num("retries", f.retries)
            .Num("foreign_bots_kept_out", f.keptOut)
            .Num("foreign_members", f.foreignMembers)
            .Str("result", ToString(result));
        if (f.proposalAfterMs)
            j.Num("time_to_proposal_ms", f.proposalAfterMs);
        else
            j.Raw("time_to_proposal_ms", "");
        if (f.groupedAfterMs)
            j.Num("time_to_group_ms", f.groupedAfterMs);
        else
            j.Raw("time_to_group_ms", "");
        j.Num("total_ms", getMSTimeDiff(f.startMs, getMSTime()));
        DungeonLead::RecordCampaign(j.Done());
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {} (lfg {}): {} ({} bot(s), {} re-queue(s))",
                 f.playerName, f.lfgId, ToString(result), f.bots.size(), f.retries);
        if (FillFailed(result))
            g_failedJoin.insert(f.player.GetRawValue());
    }

    Group* GroupOf(Fill const& f)
    {
        return f.group.IsEmpty() ? nullptr : sGroupMgr->GetGroupByGUID(f.group.GetCounter());
    }

    // The bots go back to the pool; with `onlyOutsideGroup` those that are members of the run's group stay. Membership is read
    // from the group itself: a bot that is between two maps is a member all the same.
    void LeaveAndRelease(Fill& f, bool onlyOutsideGroup)
    {
        Group const* group = onlyOutsideGroup ? GroupOf(f) : nullptr;
        for (auto it = f.bots.begin(); it != f.bots.end();)
        {
            if (group && group->IsMember(it->guid))
            {
                ++it;
                continue;
            }
            if (InFinder(it->guid))
                sLFGMgr->LeaveLfg(it->guid);
            DungeonLead::ReleaseTestBot(it->name);
            it = f.bots.erase(it);
        }
    }

    // Ends the fill's gathering or queueing for good: the bots leave the finder and go back to the pool.
    void Abort(Fill& f, FillResult result)
    {
        Record(f, result);
        LeaveAndRelease(f, false);
    }

    // A bot that can be handed to the finder or asked about its group now: connected, in the world, not between two maps.
    Player* Ready(ObjectGuid guid)
    {
        Player* bot = ObjectAccessor::FindConnectedPlayer(guid);
        return bot && bot->IsInWorld() && !bot->IsBeingTeleported() ? bot : nullptr;
    }

    // The bots join the finder for the dungeon, each with its own role. False when one is refused.
    bool Join(Fill& f, std::vector<FillBot*> const& who)
    {
        DungeonRoute const* route = sDungeonRouteMgr.GetByLfgId(f.lfgId);
        for (FillBot* b : who)
        {
            Player* bot = Ready(b->guid);
            if (!bot)
                return false;
            if (route)
                for (uint8 diff = 0; diff < MAX_DIFFICULTY; ++diff)
                    sInstanceSaveMgr->PlayerUnbindInstance(bot->GetGUID(), route->mapId, Difficulty(diff),
                                                           /*deleteFromDB*/ true, bot);
            // alive and out of combat before the finder asks it: a bot that is dead or in combat declines the proposal
            DungeonLead::SettleTestBotForQueue(b->name);
            lfg::LfgDungeonSet dungeons;
            dungeons.insert(f.lfgId);
            sLFGMgr->JoinLfg(bot, b->role, dungeons, "");
            if (sLFGMgr->GetState(bot->GetGUID()) != lfg::LFG_STATE_QUEUED)
                return false;
            b->level = bot->GetLevel();
        }
        return true;
    }

    bool OneOfFill(Fill const& f, ObjectGuid guid)
    {
        return guid == f.player || std::any_of(f.bots.begin(), f.bots.end(), [&](FillBot const& b) { return b.guid == guid; });
    }

    // mod-playerbots' random bots join the finder by themselves, for a dungeon of their own choice, and the finder fills a
    // proposal with whoever has waited longest: a random bot of any level then takes the place of a bot of the fill, the
    // bot of the fill is sent back to the pool and the group is not the one the fill made (a party that does not fit its
    // level, no session). While a fill waits for the finder, a random bot that queues for the same dungeon is taken out of
    // it again (a bot in a proposal declines it, the proposal is made again without it). Grouped bots and the bots of
    // the pool are left alone.
    void KeepFinderClear(Fill& f)
    {
        for (auto const& [guid, bot] : sRandomPlayerbotMgr.GetAllBots())
        {
            if (!bot || OneOfFill(f, guid) || !InFinder(guid))
                continue;
            if (!FillIntruder(false, true, sLFGMgr->GetSelectedDungeons(guid).count(f.lfgId) > 0, bot->GetGroup() != nullptr,
                              sRandomPlayerbotMgr.IsRandomBot(bot)))
                continue;
            sLFGMgr->LeaveLfg(guid);
            ++f.keptOut;
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {} (lfg {}): random bot {} (level {}) taken out of the finder",
                     f.playerName, f.lfgId, bot->GetName(), bot->GetLevel());
        }
    }

    bool Gathering(Fill& f, Player* player, uint32_t now)
    {
        KeepFinderClear(f);
        // (a player between two maps is still there: only a logged-out one or one who left the queue ends the fill)
        if (!player || sLFGMgr->GetState(player->GetGUID()) != lfg::LFG_STATE_QUEUED)
        {
            Abort(f, FillResult::PlayerLeft);
            return true;
        }
        bool pending = false;
        for (FillBot& b : f.bots)
        {
            DungeonLead::TestBotReadiness const r = DungeonLead::TestBotLeaseReadiness(b.name, &b.guid);
            if (r == DungeonLead::TestBotReadiness::Failed || r == DungeonLead::TestBotReadiness::Unknown)
            {
                Abort(f, FillResult::BotsFailed);
                return true;
            }
            pending = pending || r == DungeonLead::TestBotReadiness::Pending;
        }
        if (pending)
        {
            if (getMSTimeDiff(f.startMs, now) < kFillBotsReadyMs)
                return false;
            Abort(f, FillResult::BotsFailed);
            return true;
        }
        std::vector<FillBot*> all;
        for (FillBot& b : f.bots)
        {
            if (!Ready(b.guid))
                return false;  // not in the world just now: the next pass
            all.push_back(&b);
        }
        for (FillBot* b : all)
            if (!DungeonLead::TakeTestBotForQueue(b->name))
            {
                Abort(f, FillResult::BotsFailed);
                return true;
            }
        if (!Join(f, all))
        {
            Abort(f, FillResult::QueueRefused);
            return true;
        }
        f.phase = Phase::Queued;
        f.queuedMs = now ? now : 1;
        return false;
    }

    bool Queued(Fill& f, Player* player, uint32_t now)
    {
        KeepFinderClear(f);
        FillQueueFacts q;
        q.playerGone = !player;
        q.playerTeleporting = player && (!player->IsInWorld() || player->IsBeingTeleported());
        lfg::LfgState const ps = q.playerGone ? lfg::LFG_STATE_NONE : sLFGMgr->GetState(f.player);
        q.playerQueued = ps == lfg::LFG_STATE_QUEUED;
        q.playerProposal = ps == lfg::LFG_STATE_PROPOSAL;
        // the finder's group of the player, read from the finder: it holds while he is on his way into the dungeon
        ObjectGuid const finderGroup = q.playerGone ? ObjectGuid::Empty : sLFGMgr->GetGroup(f.player);
        q.playerGrouped = !finderGroup.IsEmpty() && (ps == lfg::LFG_STATE_DUNGEON || ps == lfg::LFG_STATE_FINISHED_DUNGEON);
        for (FillBot const& b : f.bots)
        {
            q.botsQueued += InFinder(b.guid) ? 1 : 0;
            if (InFinder(b.guid))
                if (std::string const done = DungeonLead::SettleTestBotForQueue(b.name); !done.empty())
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {} (lfg {}): bot {} {} while it waits in the finder",
                             f.playerName, f.lfgId, b.name, done);
        }
        q.botsExpected = uint32_t(f.bots.size());
        q.retries = f.retries;
        q.queuedMs = getMSTimeDiff(f.queuedMs, now);
        if (q.playerProposal && !f.proposalAfterMs)
            f.proposalAfterMs = std::max<uint32_t>(1, q.queuedMs);
        switch (JudgeFillQueue(q))
        {
            case FillStep::Wait:
                return false;
            case FillStep::Grouped:
            {
                f.groupedAfterMs = q.queuedMs;
                f.group = finderGroup;
                if (Group const* made = GroupOf(f))
                    for (Group::MemberSlot const& slot : made->GetMemberSlots())
                        f.foreignMembers += OneOfFill(f, slot.guid) ? 0 : 1;
                if (f.foreignMembers)
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {} (lfg {}): the finder's group has {} member(s) that are not of the fill",
                             f.playerName, f.lfgId, f.foreignMembers);
                f.runningSince = now ? now : 1;
                Record(f, FillResult::Grouped);
                LeaveAndRelease(f, /*onlyOutsideGroup*/ true);  // a bot that did not make it into the group
                f.phase = Phase::Running;
                return f.bots.empty();
            }
            case FillStep::PlayerLeft:
                Abort(f, FillResult::PlayerLeft);
                return true;
            case FillStep::TimedOut:
                Abort(f, FillResult::TimedOut);
                return true;
            case FillStep::GiveUp:
                for (FillBot const& b : f.bots)
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {} (lfg {}): bot {} at the end: finder state {}, {}",
                             f.playerName, f.lfgId, b.name, uint32(sLFGMgr->GetState(b.guid)), DungeonLead::TestBotQueueState(b.name));
                Abort(f, FillResult::ProposalFailed);
                return true;
            case FillStep::Requeue:
            {
                std::vector<FillBot*> again;
                for (FillBot& b : f.bots)
                    if (!InFinder(b.guid))
                    {
                        if (!Ready(b.guid))
                            return false;  // between two maps: the next pass, not yet a try
                        again.push_back(&b);
                    }
                // why a bot left the finder (a decline of the proposal shows here): its place and state
                for (FillBot const* b : again)
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {} (lfg {}): bot {} is out of the finder (finder state {}, {}), queued again",
                             f.playerName, f.lfgId, b->name, uint32(sLFGMgr->GetState(b->guid)), DungeonLead::TestBotQueueState(b->name));
                ++f.retries;
                if (!Join(f, again))
                {
                    Abort(f, FillResult::QueueRefused);
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    // The run is on: the bots stay with the player's group until they have left it (the queue start's break-up after the
    // dungeon is done), the player has logged out or left it, or 90 minutes have passed; then they go back to the pool. The
    // group is read as a group (its members), so a member that is between two maps still counts.
    bool Running(Fill& f, Player* player, uint32_t now)
    {
        Group const* group = GroupOf(f);
        FillRunningFacts r;
        r.playerGone = !player;
        r.groupGone = !group;
        r.playerInGroup = group && group->IsMember(f.player);
        for (FillBot const& b : f.bots)
            r.botsInGroup += group && group->IsMember(b.guid) ? 1 : 0;
        r.runningMs = getMSTimeDiff(f.runningSince, now);
        if (!FillRunningDone(r))
            return false;
        LeaveAndRelease(f, false);
        return true;
    }

    bool Step(Fill& f, uint32_t now)
    {
        Player* player = ObjectAccessor::FindConnectedPlayer(f.player);
        switch (f.phase)
        {
            case Phase::Gathering:
                return Gathering(f, player, now);
            case Phase::Queued:
                return Queued(f, player, now);
            case Phase::Running:
                return Running(f, player, now);
        }
        return true;
    }

    void Start(Player* player, uint32_t lfgId, uint32_t now)
    {
        LFGDungeonEntry const* entry = sLFGDungeonStore.LookupEntry(lfgId);
        if (!entry)
            return;
        Fill f;
        f.player = player->GetGUID();
        f.playerName = player->GetName();
        f.lfgId = lfgId;
        f.startMs = now;
        FillPlan const plan = PlanFill(sLFGMgr->GetRoles(player->GetGUID()));
        f.playerRole = plan.playerRole;
        f.level = FillLevel(player->GetLevel(), entry->MinLevel, entry->MaxLevel, kFillPoolMinLevel,
                            sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL));
        int const team = int(player->GetTeamId());
        for (FillSeat const& seat : FillSeats(plan))
        {
            std::string message, name;
            bool ok = false;
            if (seat.role == kFillRoleTank)
                ok = DungeonLead::AcquireTestBot(DungeonLead::TestBotRole::Tank, f.level, message, &name, team);
            else if (seat.role == kFillRoleHealer)
                ok = DungeonLead::AcquireTestBot(DungeonLead::TestBotRole::Healer, f.level, message, &name, team);
            else
                ok = DungeonLead::AcquireDpsTestBot(seat.classId, f.level, message, &name, team);
            if (!ok)
            {
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {}: no bot for the {} seat ({})",
                         f.playerName, RoleText(seat.role), message);
                Abort(f, FillResult::PoolShort);
                return;
            }
            DungeonLead::ReserveTestBot(name);  // not for a validation party or the canary while it waits for the finder
            FillBot b;
            b.name = name;
            b.role = seat.role;
            b.classId = seat.classId;
            b.level = f.level;
            f.bots.push_back(b);
        }
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] queue fill for {} (lfg {}, as {}): {} bot(s) at level {}",
                 f.playerName, lfgId, RoleText(f.playerRole), f.bots.size(), f.level);
        g_fills.push_back(std::move(f));
    }
}

void DungeonLead::QueueFillTick()
{
    if (!sDungeonLeadConfig.dungeonLeadQueueFill)
        return;
    static uint32_t last = 0;
    uint32_t const now = getMSTime();
    if (last && getMSTimeDiff(last, now) < 1000)
        return;
    last = now;

    for (auto it = g_fills.begin(); it != g_fills.end();)
        it = Step(*it, now) ? g_fills.erase(it) : it + 1;

    for (uint32 const account : sDungeonLeadConfig.dungeonLeadQueueFillAccounts)
    {
        WorldSession* session = sWorldSessionMgr->FindSession(account);
        Player* player = session ? session->GetPlayer() : nullptr;
        if (!player || !player->IsInWorld() || !IsRealPlayer(player))
            continue;
        ObjectGuid const guid = player->GetGUID();
        FillFacts facts;
        facts.filling = std::any_of(g_fills.begin(), g_fills.end(), [&](Fill const& f) { return f.player == guid; });
        facts.queued = sLFGMgr->GetState(guid) == lfg::LFG_STATE_QUEUED;
        if (!facts.queued)
            g_failedJoin.erase(guid.GetRawValue());  // he has left the queue: his next join is a new one
        facts.failedThisJoin = g_failedJoin.count(guid.GetRawValue()) > 0;
        facts.inGroup = player->GetGroup() != nullptr;
        uint32_t lfgId = 0;
        if (facts.queued)
        {
            lfg::LfgDungeonSet const& selected = sLFGMgr->GetSelectedDungeons(guid);
            facts.dungeons = uint32_t(selected.size());
            if (selected.size() == 1)
            {
                lfgId = *selected.begin();
                LFGDungeonEntry const* entry = sLFGDungeonStore.LookupEntry(lfgId);
                facts.specificDungeon = entry && (entry->TypeID == uint32(lfg::LFG_TYPE_DUNGEON) || entry->TypeID == uint32(lfg::LFG_TYPE_HEROIC));
                facts.routeKnown = facts.specificDungeon && sDungeonRouteMgr.GetByLfgId(lfgId) != nullptr;
            }
        }
        if (JudgeFill(facts) == FillVerdict::Start)
            Start(player, lfgId, now);
    }
}

uint32_t DungeonLead::ActiveQueueFillCount()
{
    return uint32_t(g_fills.size());
}
