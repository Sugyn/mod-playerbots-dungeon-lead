/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonQueueFill.h
 *
 * The decisions of the solo dungeon finder fill (AiPlayerbot.DungeonLead.QueueFill, off by default): a player on
 * the accounts of QueueFillAccounts who queues alone for a dungeon the module has a route for gets the other seats of the
 * party filled with test pool bots that queue for the same dungeon, so that the finder forms an ordinary group
 * which the queue start (QueueAutoStart) hands to the bot tank. Dependency-free, so tests/ can exercise it;
 * DungeonQueueFillLive.cpp reads the finder and the pool and acts.
 */

#ifndef MOD_DUNGEONLEAD_QUEUEFILL_H
#define MOD_DUNGEONLEAD_QUEUEFILL_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace DungeonLeadKernel
{
    // The role bits of the dungeon finder (lfg::LfgRoles); the live side checks them against the core.
    constexpr uint8_t kFillRoleLeader = 1;
    constexpr uint8_t kFillRoleTank = 2;
    constexpr uint8_t kFillRoleHealer = 4;
    constexpr uint8_t kFillRoleDamage = 8;
    constexpr uint8_t kFillRoleMask = kFillRoleTank | kFillRoleHealer | kFillRoleDamage;

    // At most this many times the bots queue again after a proposal that failed.
    constexpr uint32_t kFillMaxRetries = 2;
    // The bots must have logged in and been prepared within this long.
    constexpr uint32_t kFillBotsReadyMs = 150000;
    // A queue that forms no group for this long ends the fill: the bots leave it, the player's own queue is left alone.
    constexpr uint32_t kFillQueueMaxMs = 10 * 60 * 1000;
    // The bots stay with a run's group at most this long; after that they go back to the pool.
    constexpr uint32_t kFillRunningMaxMs = 90 * 60 * 1000;
    // The level range the pool can prepare a bot for (a tank needs its talents and a pull tool from level 10).
    constexpr uint32_t kFillPoolMinLevel = 10;

    // The seats of a party of five: who the player is, and what the bots are to be.
    struct FillPlan
    {
        uint8_t playerRole = kFillRoleDamage;  // the one role the player's seat is counted as
        uint8_t tanks = 0, healers = 0, dps = 0;
        uint32_t Bots() const { return uint32_t(tanks) + healers + dps; }
    };

    // The roles the player queued with (the finder's mask, the leader bit allowed): with several the player is
    // counted as a tank before a healer before a damage dealer (the finder may still seat him in another of his
    // roles, the party has them all); none at all is a damage dealer. The bots fill the rest of 1 tank, 1 healer
    // and 3 damage dealers.
    inline FillPlan PlanFill(uint8_t queuedRoles)
    {
        FillPlan p;
        uint8_t const roles = queuedRoles & kFillRoleMask;
        p.playerRole = (roles & kFillRoleTank)     ? kFillRoleTank
                       : (roles & kFillRoleHealer) ? kFillRoleHealer
                                                   : kFillRoleDamage;
        p.tanks = p.playerRole == kFillRoleTank ? 0 : 1;
        p.healers = p.playerRole == kFillRoleHealer ? 0 : 1;
        p.dps = p.playerRole == kFillRoleDamage ? 2 : 3;
        return p;
    }

    // One bot to take: its role bit and, for a damage dealer, its class (SharedDefines.h; 0 = the pool's own choice).
    struct FillSeat
    {
        uint8_t role = kFillRoleDamage;
        uint8_t classId = 0;
    };

    // The seats in the order the bots are taken: tank, healer, then damage dealers of varied classes that every
    // faction has (mage, rogue, warrior; the first two can crowd-control).
    inline std::vector<FillSeat> FillSeats(FillPlan const& plan)
    {
        constexpr uint8_t kDpsClasses[3] = {8, 4, 1};
        std::vector<FillSeat> seats;
        for (uint8_t i = 0; i < plan.tanks; ++i)
            seats.push_back({kFillRoleTank, 0});
        for (uint8_t i = 0; i < plan.healers; ++i)
            seats.push_back({kFillRoleHealer, 0});
        for (uint8_t i = 0; i < plan.dps; ++i)
            seats.push_back({kFillRoleDamage, kDpsClasses[i % 3]});
        return seats;
    }

    // The level of the bots: the player's own, or the nearest level that the dungeon takes (the finder refuses a
    // player outside its range) and the pool can prepare a bot for.
    inline uint32_t FillLevel(uint32_t playerLevel, uint32_t dungeonMin, uint32_t dungeonMax, uint32_t poolMin,
                              uint32_t poolMax)
    {
        uint32_t lo = std::max(dungeonMin, poolMin);
        uint32_t hi = dungeonMax ? std::min(dungeonMax, poolMax) : poolMax;
        if (hi < lo)
            hi = lo;
        return std::min(std::max(playerLevel, lo), hi);
    }

    enum class FillVerdict : uint8_t
    {
        Start,
        Busy,          // a fill of this player is running
        AlreadyTried,  // a fill of this queue join failed: a new one needs the player to leave the queue and queue again
        NotQueued,     // the player is not waiting in the finder
        NotSolo,       // he is in a group
        NotOneDungeon, // he queued for several dungeons, or for a random one
        NoRoute,       // the module has no route for the dungeon
    };

    struct FillFacts
    {
        bool filling = false;
        bool failedThisJoin = false;   // a fill failed since he joined the queue (he has not left it since)
        bool queued = false;       // the finder's state of the player is "queued"
        bool inGroup = false;
        uint32_t dungeons = 0;     // dungeons he selected
        bool specificDungeon = false;  // the one is a dungeon or a heroic dungeon, not a random one
        bool routeKnown = false;
    };

    inline FillVerdict JudgeFill(FillFacts const& f)
    {
        if (f.filling)
            return FillVerdict::Busy;
        if (!f.queued)
            return FillVerdict::NotQueued;
        if (f.inGroup)
            return FillVerdict::NotSolo;
        if (f.dungeons != 1 || !f.specificDungeon)
            return FillVerdict::NotOneDungeon;
        if (!f.routeKnown)
            return FillVerdict::NoRoute;
        if (f.failedThisJoin)
            return FillVerdict::AlreadyTried;
        return FillVerdict::Start;
    }

    // What a fill that has its bots in the queue does next.
    enum class FillStep : uint8_t
    {
        Wait,
        Grouped,       // the finder made the group: the module takes it over, the bots that are not in it go
        PlayerLeft,    // the player left the queue (or the game): the bots leave it and go back to the pool
        Requeue,       // a proposal failed and bots are out of the queue: they queue again
        GiveUp,        // the proposal failed too often: the bots go back to the pool
        TimedOut,      // no group in kFillQueueMaxMs
    };

    struct FillQueueFacts
    {
        bool playerGone = false;       // not connected any more (logged out)
        bool playerTeleporting = false;  // connected, but between two maps: the finder's state is all that can be read
        bool playerQueued = false;     // finder state queued
        bool playerProposal = false;   // finder state proposal
        bool playerGrouped = false;    // in a finder group (the proposal was taken)
        uint32_t botsQueued = 0;       // of the bots, in the queue now or in the proposal
        uint32_t botsExpected = 0;
        uint32_t retries = 0;
        uint32_t queuedMs = 0;         // since the bots joined
    };

    inline FillStep JudgeFillQueue(FillQueueFacts const& f)
    {
        // (the group is read from the finder's own state, which holds while he is on his way into the dungeon)
        if (f.playerGrouped)
            return FillStep::Grouped;
        if (f.playerGone)
            return FillStep::PlayerLeft;
        // (before the wait: a player who stays "not in the world" must not hold the bots for ever)
        if (f.queuedMs >= kFillQueueMaxMs)
            return FillStep::TimedOut;
        if (f.playerTeleporting)
            return FillStep::Wait;  // between two maps nothing is known of him that the finder does not say
        if (!f.playerQueued && !f.playerProposal)
            return FillStep::PlayerLeft;
        // (a proposal in the making is left alone: whoever declines is out of the queue when it ends)
        if (!f.playerProposal && f.botsQueued < f.botsExpected)
            return f.retries >= kFillMaxRetries ? FillStep::GiveUp : FillStep::Requeue;
        return FillStep::Wait;
    }

    // A random bot of mod-playerbots that waits in the finder for the dungeon of a fill (alone, not in a group, and not of the
    // fill) is in the way of it: the finder fills a proposal with whoever has waited longest, and a bot of any level then
    // takes the place of a bot of the fill. It is taken out of the finder again.
    inline bool FillIntruder(bool ofFill, bool inFinder, bool wantsDungeon, bool grouped, bool randomBot)
    {
        return !ofFill && inFinder && wantsDungeon && !grouped && randomBot;
    }

    // Whether the bots of a run's group go back to the pool: the player is gone (logged out), the group is gone, he is no
    // longer in it, none of the bots is in it any more, or the run has lasted too long.
    struct FillRunningFacts
    {
        bool playerGone = false;
        bool groupGone = false;
        bool playerInGroup = true;
        uint32_t botsInGroup = 0;
        uint32_t runningMs = 0;
    };

    inline bool FillRunningDone(FillRunningFacts const& f)
    {
        return f.playerGone || f.groupGone || !f.playerInGroup || f.botsInGroup == 0 || f.runningMs >= kFillRunningMaxMs;
    }

    // How a fill ended, for the record.
    enum class FillResult : uint8_t { Grouped, PlayerLeft, PoolShort, BotsFailed, QueueRefused, ProposalFailed, TimedOut };

    inline char const* ToString(FillResult r)
    {
        switch (r)
        {
            case FillResult::Grouped:        return "grouped";
            case FillResult::PlayerLeft:     return "player_left";
            case FillResult::PoolShort:      return "pool_short";
            case FillResult::BotsFailed:     return "bots_failed";
            case FillResult::QueueRefused:   return "queue_refused";
            case FillResult::ProposalFailed: return "proposal_failed";
            case FillResult::TimedOut:       return "timed_out";
        }
        return "?";
    }

    // Whether a fill that ended this way failed (not his own leaving, not a group): no new fill for him until he leaves the
    // queue he is in and joins again.
    inline bool FillFailed(FillResult r) { return r != FillResult::Grouped && r != FillResult::PlayerLeft; }

    // "1001, 1002;1003" -> the account ids, in order, without a duplicate; an entry that is no number
    // (or is 0) is left out and counted in `bad`.
    inline std::vector<uint32_t> ParseAccountIdList(std::string_view text, uint32_t* bad = nullptr)
    {
        std::vector<uint32_t> ids;
        uint32_t skipped = 0;
        size_t i = 0;
        while (i < text.size())
        {
            while (i < text.size() && (text[i] == ',' || text[i] == ';' || text[i] == ' ' || text[i] == '\t'))
                ++i;
            if (i >= text.size())
                break;
            uint64_t v = 0;
            bool ok = true;
            size_t const start = i;
            while (i < text.size() && text[i] != ',' && text[i] != ';' && text[i] != ' ' && text[i] != '\t')
            {
                if (text[i] < '0' || text[i] > '9' || v > 0xFFFFFFFFull)
                    ok = false;
                else
                    v = v * 10 + uint64_t(text[i] - '0');
                ++i;
            }
            if (ok && i > start && v != 0 && v <= 0xFFFFFFFFull)
            {
                if (std::find(ids.begin(), ids.end(), uint32_t(v)) == ids.end())
                    ids.push_back(uint32_t(v));
            }
            else
                ++skipped;
        }
        if (bad)
            *bad = skipped;
        return ids;
    }
}

#endif
