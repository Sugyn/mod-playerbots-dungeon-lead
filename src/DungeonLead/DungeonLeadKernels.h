/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonLeadKernels.h
 *
 * Pure decision functions: plain data in, decision out, no AzerothCore/mod-playerbots types. The
 * game-facing code gathers the facts and acts on the result; these decide. Kept header-only and
 * dependency-free so tests/ can compile and run them without a worldserver.
 */

#ifndef MOD_DUNGEONLEAD_KERNELS_H
#define MOD_DUNGEONLEAD_KERNELS_H

#include "DungeonRouteTypes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace DungeonLeadKernel
{
    // ---------------------------------------------------------------------------------------
    // Leadership transfer (acquire at session start, return at session stop)
    // ---------------------------------------------------------------------------------------
    //
    // Queueing a GroupSetLeaderOperation is not success - it runs later on the world thread and
    // can be dropped (queue full) or overtaken by someone else changing the leader first. The
    // only success signal is observing group->GetLeaderGUID() == the expected leader.

    enum class LeadershipStep : uint8_t
    {
        Confirmed,  // expected leader observed
        Wait,       // request still within its timeout
        Retry,      // timed out, attempts left - request again
        GiveUp,     // timed out, no attempts left
        Abandon,    // can no longer succeed (target gone, or a third party took the lead)
    };

    struct LeadershipObservation
    {
        bool targetIsLeader = false;       // GetLeaderGUID() == expected leader
        bool targetEligible = true;        // expected leader still exists and is in the group
        bool thirdPartyIsLeader = false;   // leader is neither the expected one nor the one we're moving away from
        uint32_t msSinceRequest = 0;       // since the last request was sent
        uint8_t attempts = 0;              // requests sent so far, including the first
    };

    struct LeadershipPolicy
    {
        uint32_t timeoutMs = 5000;  // per attempt
        uint8_t maxAttempts = 3;
    };

    inline LeadershipStep DecideLeadership(LeadershipObservation const& o, LeadershipPolicy const& p)
    {
        if (o.targetIsLeader)
            return LeadershipStep::Confirmed;
        if (!o.targetEligible || o.thirdPartyIsLeader)
            return LeadershipStep::Abandon;
        if (o.msSinceRequest < p.timeoutMs)
            return LeadershipStep::Wait;
        if (o.attempts < p.maxAttempts)
            return LeadershipStep::Retry;
        return LeadershipStep::GiveUp;
    }

    // A queued leader change is checked again when the world thread runs it - the
    // request can outlive the session that asked for it (start cancelled, a new session, the bot
    // in another group, a player who took the lead meanwhile). It applies only if it is still the
    // session's current request and the group is the one it was made for, with the leader it was
    // made against.
    enum class QueuedLeaderChange : uint8_t
    {
        Apply,
        AlreadyDone,       // the target already leads: nothing to change
        RejectSuperseded,  // no session, or not its current request (cancelled/restarted/stopped)
        RejectGroup,       // the bot is in no group or another group
        RejectTarget,      // the target is not a member of that group
        RejectLeader,      // someone else changed the leader since the request
    };

    struct QueuedLeaderFacts
    {
        bool requestCurrent = false;   // session exists, in Starting/Stopping, same generation
        bool sameGroup = false;        // bot's group GUID == the one at request time
        bool targetMember = false;
        bool targetIsLeader = false;
        bool leaderAsExpected = false; // leader == the one the request moves away from
    };

    inline QueuedLeaderChange DecideQueuedLeaderChange(QueuedLeaderFacts const& f)
    {
        if (!f.requestCurrent)
            return QueuedLeaderChange::RejectSuperseded;
        if (!f.sameGroup)
            return QueuedLeaderChange::RejectGroup;
        if (!f.targetMember)
            return QueuedLeaderChange::RejectTarget;
        if (f.targetIsLeader)
            return QueuedLeaderChange::AlreadyDone;
        if (!f.leaderAsExpected)
            return QueuedLeaderChange::RejectLeader;
        return QueuedLeaderChange::Apply;
    }

    inline char const* ToString(QueuedLeaderChange c)
    {
        switch (c)
        {
            case QueuedLeaderChange::Apply:            return "apply";
            case QueuedLeaderChange::AlreadyDone:      return "already_done";
            case QueuedLeaderChange::RejectSuperseded: return "superseded";
            case QueuedLeaderChange::RejectGroup:      return "group_changed";
            case QueuedLeaderChange::RejectTarget:     return "target_not_member";
            case QueuedLeaderChange::RejectLeader:     return "leader_changed";
        }
        return "unknown";
    }

    // ---------------------------------------------------------------------------------------
    // Healer availability
    // ---------------------------------------------------------------------------------------
    //
    // Distinct from low mana (ReadyStatus::LowHealerMana): a dead/ghost healer or one on another map cannot
    // support the next pull at all. A party with no healer role is not blocked - it advances
    // opportunistically.

    enum class HealerAvailability : uint8_t
    {
        NoHealerRole,
        Available,
        Unavailable,
    };

    struct MemberFacts
    {
        bool isHealer = false;
        bool alive = false;    // false for dead and ghost alike (both are DeathState::Dead in AC)
        bool sameMap = false;  // same map object as the leader
    };

    inline HealerAvailability EvaluateHealer(std::vector<MemberFacts> const& members)
    {
        bool healerInRoster = false;
        for (MemberFacts const& m : members)
        {
            if (!m.isHealer)
                continue;
            healerInRoster = true;
            if (m.alive && m.sameMap)
                return HealerAvailability::Available;
        }
        return healerInRoster ? HealerAvailability::Unavailable : HealerAvailability::NoHealerRole;
    }

    // ---------------------------------------------------------------------------------------
    // Party readiness (the one place that decides whether the leader may walk on or pull)
    // ---------------------------------------------------------------------------------------
    //
    // DungeonPartyState gathers these facts from the live group; EvaluateReadiness decides.

    struct PartyMemberFacts
    {
        bool isSelf = false;          // the leader itself
        bool isMaster = false;        // the real player the leader belongs to
        bool isBot = true;            // a party bot (false: a real player, whether the master or not)
        bool isHealerBySpec = false;  // talent spec says healer (availability check)
        bool isHealerRole = false;    // mod-playerbots' default healer test (mana check)
        bool gameMaster = false;
        bool alive = false;           // false for dead and ghost alike
        bool online = true;           // in world with a session
        bool sameMap = false;         // same map object as the leader
        bool inCombat = false;
        // A bot walking back after its death, farther from the leader than the hard range: it is
        // judged by its distance alone, not by its mana, meals or health (RejoinerFightsApart).
        bool returningFar = false;
        // ... and its fight is its own and does not hold the party in combat - for a bounded time
        // (kRejoinFightApartMaxMs); `returningFar` goes on after that.
        bool rejoiningFar = false;
        bool sitting = false;         // sitting with a food/drink regeneration aura
        bool lineOfSight = true;      // line of sight to the leader: healers always, the others while an enemy is near
        float manaPct = 100.0f;
        bool usesMana = true;         // has a mana pool (a warrior or a rogue has none: manaPct reads 0)
        float healthPct = 100.0f;
        float distance = 0.0f;        // to the leader (straight line), only meaningful when sameMap
        // The way to the leader along the navmesh, measured only for a member inside the soft range
        // that has no line of sight to the leader (another level, behind a wall) while an enemy is
        // near: < 0 = not measured, kUnreachableYd = no way there.
        float pathDistance = -1.0f;
        float levelDiff = 0.0f;   // height difference to the leader (absolute), only meaningful when sameMap
        // Coming closer to the leader (measured while an enemy is near): false for a member that
        // stands still or moves away. Unknown counts as coming.
        bool closing = true;
    };

    constexpr float kUnreachableYd = 1.0e9f;
    constexpr float kNoEnemyNear = 1.0e9f;

    struct MasterFacts
    {
        bool assigned = false;  // a real player owns this leader (not a bot-only/canary run)
        bool online = false;    // in world with a session
        bool alive = false;
        bool inGroup = true;    // still a member (true when the leader has no group at all)
        bool sameMap = false;
        float distance = 0.0f;
        bool away = false;  // marked away (AFK)
    };

    struct PartyFacts
    {
        bool hasGroup = false;
        bool selfInCombat = false;  // used when there is no group
        MasterFacts master;
        // The session's player asked the party to wait for their mana ("oom" in party chat, see
        // PlayerRestHold): holds the walk and the pull until the hold ends.
        bool playerRest = false;
        // Where the leader stands, for what the master's position is measured against: alive, in the
        // world and on the dungeon's map (the leader's own run back after a wipe is none of these
        // until it is in the dungeon again).
        bool leaderAlive = true;
        bool leaderInWorld = true;
        bool leaderOnDungeonMap = true;
        // Distance to the nearest enemy the walk could run into (an unengaged hostile creature, seen
        // or not), kNoEnemyNear when none is within the approach range or it was not looked for.
        float enemyNearYd = kNoEnemyNear;
        // How long the approach hold has lasted (StepApproachHold) - bounds it - and whether a new
        // one is not started yet, because the last one has only just ended.
        uint32_t heldMs = 0;
        bool approachSuppressed = false;
        std::vector<PartyMemberFacts> members;  // whole group, leader included
    };

    // The leader is the reference for "the player is too far" only when it can be the party's
    // position: alive (a corpse is no party, even one beside the player), in the world and on the
    // dungeon's map.
    inline bool LeaderIsReference(PartyFacts const& f)
    {
        return f.leaderAlive && f.leaderInWorld && f.leaderOnDungeonMap;
    }

    struct ReadinessPolicy
    {
        float healerManaPct = 20.0f;
        float leash = 60.0f;          // master farther than this (or off-map) -> wait
        float softRange = 40.0f;      // a member farther than this -> no new pull (PartySoftRange)
        float hardRange = 90.0f;      // a member farther than this -> stop walking too (PartyHardRange)
        float minHealthPct = 50.0f;   // out of combat, anyone below this -> wait (0 = off)
        float healReach = 40.0f;      // a healer farther than this from the leader can't heal it
        float approachRange = 40.0f;  // an enemy this close: the walk needs the party together as a pull does
    };

    enum class ReadyPurpose : uint8_t
    {
        Walk,  // advance along the route
        Pull,  // open a new fight; being in combat already is the class AI's business
    };

    // In evaluation order - the first one that applies is reported.
    enum class ReadyStatus : uint8_t
    {
        Ready,
        MasterUnavailable,  // dead, offline or left the group
        HealerUnavailable,  // every healer dead/ghost or on another map
        MemberDead,         // another party member dead
        PartyInCombat,      // walk only
        Drinking,           // someone (not the leader) sitting
        LowHealth,          // someone (leader included) below minHealthPct, out of combat
        LowHealerMana,
        PlayerResting,      // the session's player asked for time to get their mana back (party chat)
        MemberLost,         // a living member not on the leader's map, or offline
        MasterTooFar,       // off-map or beyond leash
        Fragmented,         // a member beyond PartyHardRange
        PartySpread,        // a member beyond PartySoftRange - pulls only
        HealerOutOfReach,   // pulls only: no living healer in sight of the leader within healReach
        PartyApart,         // walk only, an enemy near: a member beyond the soft range and cut off (another level)
    };

    inline char const* ToString(ReadyStatus s)
    {
        switch (s)
        {
            case ReadyStatus::Ready:             return "ready";
            case ReadyStatus::MasterUnavailable: return "master dead/disconnected/left the party";
            case ReadyStatus::HealerUnavailable: return "healer dead or not in the instance";
            case ReadyStatus::MemberDead:        return "party member dead";
            case ReadyStatus::PartyInCombat:     return "group in combat";
            case ReadyStatus::Drinking:          return "someone is eating/drinking";
            case ReadyStatus::LowHealth:         return "someone is low on health";
            case ReadyStatus::LowHealerMana:     return "healer low on mana";
            case ReadyStatus::PlayerResting:     return "waiting for you to get your mana back";
            case ReadyStatus::MasterTooFar:      return "waiting for you, master too far";
            case ReadyStatus::MemberLost:        return "party member lost (other map or offline)";
            case ReadyStatus::Fragmented:        return "group too spread";
            case ReadyStatus::PartySpread:       return "group spread out, holding the pull";
            case ReadyStatus::HealerOutOfReach:  return "healer out of sight or range of the tank, holding the pull";
            case ReadyStatus::PartyApart:        return "party cut off from the leader near an enemy, holding the walk";
        }
        return "unknown";
    }

    struct Readiness
    {
        ReadyStatus status = ReadyStatus::Ready;
        int offender = -1;  // index into PartyFacts::members for MemberDead/MemberLost/Fragmented/PartySpread/PartyApart
    };

    // Whether the leader's master is someone the party waits for: a real player (or a player's
    // self-bot) who asked for the session. mod-playerbots can make another bot of the group a
    // bot's master (it picks a new master when it thinks the old one left); that bot is party,
    // not master, and a session nobody asked for (validation, canary) has no master at all.
    inline bool MasterGatesParty(bool sessionRequestedByPlayer, bool masterIsBot)
    {
        return sessionRequestedByPlayer && !masterIsBot;
    }

    // Only a session the AutoBot Canary started on its own has nobody to wait for; every other
    // origin (the chat command and any later way a player starts a run) keeps its real master.
    // Readiness evaluated outside a session counts as requested by a player.
    inline bool SessionRequestedByPlayer(bool hasSession, bool autoCanary)
    {
        return !hasSession || !autoCanary;
    }

    // Validation campaign refill: when the queue runs empty, the dungeon list is queued again while
    // passes remain (repeat 0 = until the campaign is stopped or the server restarts). Slots that
    // finish a run take the next queued dungeon, so the server stays at the campaign's parallelism.
    inline bool ValidationRefills(uint32_t passesQueued, uint32_t repeat)
    {
        return repeat == 0 || passesQueued < repeat;
    }

    inline bool MasterUnavailable(PartyFacts const& f)
    {
        MasterFacts const& m = f.master;
        return m.assigned && (!m.online || !m.alive || !m.inGroup);
    }

    inline bool MasterTooFar(PartyFacts const& f, ReadinessPolicy const& p)
    {
        MasterFacts const& m = f.master;
        if (!m.assigned || !m.alive)
            return false;
        return !m.sameMap || m.distance > p.leash;
    }

    // A session a player started waits for its player - dead (after a wipe the run back from the
    // graveyard takes minutes), offline (a reconnect) or too far - instead of ending after the
    // recovery windows. Bounded by kPlayerWaitMaxMs of one absence of the player, not by the
    // recovery windows or the episode cap, and not shortened by the module's own wipe recovery
    // running meanwhile.
    constexpr uint32_t kPlayerWaitMaxMs = 15u * 60u * 1000u;

    // Liveness does not watch a session that waits for its real player, for as long as the wait is
    // bounded: a session a player started (not an AutoBot Canary one) whose master is dead,
    // offline, out of the group or too far (beyond the leash or on another map) is exempt while
    // that absence (`absentMs`, the player's absence clock) is under kPlayerWaitMaxMs; one whose
    // master is present but marked away is exempt while the mark has been up (`afkMs`) for less
    // than that. While the exemption lasts the liveness clocks restart, so a stall shows
    // kSessionStallMs after it ends. A session without a real master stays watched.
    inline bool LivenessWaitsForPlayer(bool sessionRequestedByPlayer, PartyFacts const& f, ReadinessPolicy const& p,
                                       uint32_t absentMs = 0, uint32_t afkMs = 0)
    {
        if (!sessionRequestedByPlayer || !f.master.assigned || !f.master.inGroup)
            return false;  // a player who left the group is not waited for
        // A master too far from a leader that is not the party's position is not waited for: the
        // leader's own run back is, and it is watched (it moves, or it stalls).
        if (MasterUnavailable(f) || (MasterTooFar(f, p) && LeaderIsReference(f)))
            return absentMs < kPlayerWaitMaxMs;
        return f.master.away && afkMs < kPlayerWaitMaxMs;
    }

    // The session's player is dead and still near: the party holds where it stands. Not the
    // absence wait of a player who is far away, offline or running back from the graveyard - that is
    // PlayerAbsence / DecidePlayerWait, which this does not change - but the minutes in which the
    // corpse lies within the leash, with the party's own mod-playerbots follow strategy still
    // walking the leader on towards it: into the next pack, or the boss that stands beside it.
    // While it holds, the leader opens no pull and takes no step along the route (the readiness
    // already says so, MasterUnavailable) and does not follow (the strategy's follow action is gated);
    // a fight that is running goes on. Bounded by the player's absence clock: the hold ends when the
    // player is up again, or at kPlayerWaitMaxMs of the absence, where the recovery gives up.
    // Never in a session nobody asked for (validation without a simulated player, the AutoBot
    // Canary): there is no master to wait for there. A validation party with a simulated player is a
    // session a player asked for, and holds for it.
    // A hold that is on lasts until the corpse is kHoldLeashMarginYd beyond the leash, so a distance
    // that jitters at the edge does not start and end it every pass.
    constexpr float kHoldLeashMarginYd = 5.0f;
    inline bool HoldForDeadPlayer(bool sessionRequestedByPlayer, PartyFacts const& f, ReadinessPolicy const& p,
                                  uint32_t absentMs, bool holding = false)
    {
        MasterFacts const& m = f.master;
        if (!sessionRequestedByPlayer || !m.assigned || !m.inGroup || !m.online || m.alive)
            return false;  // nobody to wait for, or not dead (offline, left, alive)
        if (!LeaderIsReference(f) || !m.sameMap || m.distance > p.leash + (holding ? kHoldLeashMarginYd : 0.0f))
            return false;  // too far to hold for: the absence wait's business
        return absentMs < kPlayerWaitMaxMs;
    }

    // What a hold does to the leader: the follow action (mod-playerbots') does not run, and a leader
    // already walking is stopped - both only out of combat (a fight that is running goes on) and not
    // in the air (a jump is never cut short).
    inline bool HoldBlocksFollow(bool holding, bool inCombat) { return holding && !inCombat; }
    inline bool HoldStopsLeader(bool holding, bool inCombat, bool moving, bool jumping)
    {
        return HoldBlocksFollow(holding, inCombat) && moving && !jumping;
    }

    // The party says why it waits once per hold, and not again within this time after a hold that
    // ended and began again (a player who dies repeatedly).
    constexpr uint32_t kPlayerHoldTellMs = 60 * 1000;
    inline bool TellPlayerHold(bool toldThisHold, uint32_t msSinceLastTell, bool everTold)
    {
        return !toldThisHold && (!everTold || msSinceLastTell >= kPlayerHoldTellMs);
    }

    // ---------------------------------------------------------------------------------------
    // Party chat of the session's player: "oom" asks for time, "ready" ends it
    // ---------------------------------------------------------------------------------------
    //
    // The player types one word in party chat. `oom`, `mana` or `drinking` makes the party wait, for
    // the walk and for the pull alike (EvaluateReadiness: PlayerResting), until the player is back
    // at kPlayerRestManaPct and standing, or for kPlayerRestMaxMs; `ready` ends it at once.
    // The player's own mana is the measure, not HealerManaPct: that is the lowest mana a healer bot
    // fights with, which is a poor point to send a player into a fight at.

    enum class ChatWord : uint8_t
    {
        None,   // anything else a player says: none of the module's business
        Rest,   // oom, mana, drinking
        Ready,  // ready (not `go`: mod-playerbots reads a bare `go` as an order to walk to the nearest NPC or player)
    };

    struct ParsedChat
    {
        ChatWord kind = ChatWord::None;
        char const* word = "";  // the word, lower case
    };

    // The whole message is one of the words, in any case, with spaces around it and a run of full
    // stops or exclamation marks after it ("OOM!!", "ready."). A question mark is not one ("ready?" asks
    // the party), nor is a word inside a sentence. ASCII only, no locale.
    inline ParsedChat ParseChatWord(std::string_view msg)
    {
        size_t begin = 0, end = msg.size();
        auto const blank = [](char c) { return c == ' ' || c == '\t'; };
        while (begin < end && blank(msg[begin]))
            ++begin;
        while (end > begin && blank(msg[end - 1]))
            --end;
        while (end > begin && (msg[end - 1] == '.' || msg[end - 1] == '!'))
            --end;
        std::string_view const text = msg.substr(begin, end - begin);
        if (text.size() < 2 || text.size() > 8)
            return {};
        char lower[9] = {};
        for (size_t i = 0; i < text.size(); ++i)
            lower[i] = (text[i] >= 'A' && text[i] <= 'Z') ? char(text[i] + ('a' - 'A')) : text[i];
        struct Entry
        {
            char const* word;
            ChatWord kind;
        };
        static constexpr Entry kWords[] = {{"oom", ChatWord::Rest},     {"mana", ChatWord::Rest},
                                           {"drinking", ChatWord::Rest}, {"ready", ChatWord::Ready}};
        for (Entry const& e : kWords)
            if (std::string_view(lower) == e.word)
                return {e.kind, e.word};
        return {};
    }

    // Party chat is `CHAT_MSG_PARTY` (0x02) or `CHAT_MSG_PARTY_LEADER` (0x33); raid chat, battleground
    // chat and addon traffic are not it.
    inline bool IsPartyChatType(uint32_t chatType, bool addonTraffic)
    {
        return !addonTraffic && (chatType == 0x02 || chatType == 0x33);
    }

    // What the module knows about a word and who said it.
    struct ChatWordFacts
    {
        ChatWord word = ChatWord::None;
        bool featureOn = true;               // AiPlayerbot.DungeonLead.PartyChat
        bool senderIsBot = false;            // a bot of the party (the simulated player is none)
        bool senderIsSessionPlayer = false;  // the player the session was started for
        bool sessionHasPlayer = false;       // a session nobody asked for (the canary) has no one to listen to
        bool senderAlive = true;
        bool holdOn = false;                 // a hold of this kind is on
        bool alreadyRecovered = false;       // the player has their mana back and is standing already
    };

    enum class ChatWhy : uint8_t
    {
        Accepted,
        Recovered,         // an "oom" from a player who has their mana back and stands: heard, nothing to wait for
        FeatureOff,
        Bot,
        OtherPlayer,       // a real player of the group that the session does not belong to
        NoSessionPlayer,
        PlayerDead,        // a dead player drinks nothing; the hold for a dead player is its own
        AlreadyHolding,    // a second "oom" does not start the bound over
        NoHold,            // "ready" with nothing to release
        NotAWord,
    };

    inline char const* ToString(ChatWhy w)
    {
        switch (w)
        {
            case ChatWhy::Accepted:        return "accepted";
            case ChatWhy::Recovered:       return "recovered";
            case ChatWhy::FeatureOff:      return "feature_off";
            case ChatWhy::Bot:             return "bot";
            case ChatWhy::OtherPlayer:     return "other_player";
            case ChatWhy::NoSessionPlayer: return "no_session_player";
            case ChatWhy::PlayerDead:      return "player_dead";
            case ChatWhy::AlreadyHolding:  return "already_holding";
            case ChatWhy::NoHold:          return "no_hold";
            case ChatWhy::NotAWord:        return "not_a_word";
        }
        return "?";
    }

    // Who may command the party: only the session's own player, never a bot, never another real
    // player of the group. The verdict is "accepted" or the first reason it is not.
    inline ChatWhy DecideChatWord(ChatWordFacts const& f)
    {
        if (f.word == ChatWord::None)
            return ChatWhy::NotAWord;
        if (!f.featureOn)
            return ChatWhy::FeatureOff;
        if (f.senderIsBot)
            return ChatWhy::Bot;
        if (!f.sessionHasPlayer)
            return ChatWhy::NoSessionPlayer;
        if (!f.senderIsSessionPlayer)
            return ChatWhy::OtherPlayer;
        if (f.word == ChatWord::Rest)
        {
            if (!f.senderAlive)
                return ChatWhy::PlayerDead;
            if (f.holdOn)
                return ChatWhy::AlreadyHolding;
            return f.alreadyRecovered ? ChatWhy::Recovered : ChatWhy::Accepted;
        }
        return f.holdOn ? ChatWhy::Accepted : ChatWhy::NoHold;
    }

    // A word that was heard is accepted when it changed or answered something.
    inline bool ChatAccepted(ChatWhy w) { return w == ChatWhy::Accepted || w == ChatWhy::Recovered; }

    // Refused words are recorded at most once a minute for each word and reason in a session, so a
    // player or a bot that repeats one does not fill the record; accepted words are always recorded.
    constexpr uint32_t kChatRejectGapMs = 60 * 1000;
    inline bool ChatRejectDue(bool recordedBefore, uint32_t msSinceLast)
    {
        return !recordedBefore || msSinceLast >= kChatRejectGapMs;
    }

    // The hold itself. It counts only the time the party is out of a fight - a fight that is running
    // is not affected, and is no part of the wait - and ends when the player is back or at the bound.
    constexpr float kPlayerRestManaPct = 80.0f;
    constexpr uint32_t kPlayerRestMaxMs = 90u * 1000u;

    struct PlayerRestHold
    {
        bool on = false;
        uint32_t totalMs = 0;  // since the word
        uint32_t heldMs = 0;   // of that, out of a fight: what the bound counts
    };

    struct PlayerRestFacts
    {
        bool partyInCombat = false;
        bool playerPresent = true;  // alive, online, in the group
        bool usesMana = true;
        float manaPct = 100.0f;
        bool sitting = false;       // eating or drinking (a regeneration aura), as the readiness reads it
    };

    enum class PlayerRestEnd : uint8_t
    {
        None,        // still holding (or nothing to hold)
        Recovered,   // mana back and standing
        Timeout,     // kPlayerRestMaxMs of waiting: the party goes on
        PlayerGone,  // dead, offline or left: the waits for an absent player take over
        Released,    // "ready"
    };

    inline char const* ToString(PlayerRestEnd e)
    {
        switch (e)
        {
            case PlayerRestEnd::None:       return "none";
            case PlayerRestEnd::Recovered:  return "recovered";
            case PlayerRestEnd::Timeout:    return "timeout";
            case PlayerRestEnd::PlayerGone: return "player_gone";
            case PlayerRestEnd::Released:   return "ready_word";
        }
        return "?";
    }

    // A player without a mana pool has nothing to wait for but standing up.
    inline bool PlayerRestRecovered(PlayerRestFacts const& f)
    {
        return !f.sitting && (!f.usesMana || f.manaPct >= kPlayerRestManaPct);
    }

    inline void StartPlayerRest(PlayerRestHold& h)
    {
        h = PlayerRestHold{};
        h.on = true;
    }

    inline PlayerRestEnd ReleasePlayerRest(PlayerRestHold& h)
    {
        if (!h.on)
            return PlayerRestEnd::None;
        h.on = false;
        return PlayerRestEnd::Released;
    }

    // One pass of the guard (`dtMs` since the last).
    inline PlayerRestEnd StepPlayerRest(PlayerRestHold& h, PlayerRestFacts const& f, uint32_t dtMs)
    {
        if (!h.on)
            return PlayerRestEnd::None;
        h.totalMs += dtMs;
        if (!f.playerPresent)
        {
            h.on = false;
            return PlayerRestEnd::PlayerGone;
        }
        if (f.partyInCombat)
            return PlayerRestEnd::None;
        h.heldMs += dtMs;
        if (PlayerRestRecovered(f))
        {
            h.on = false;
            return PlayerRestEnd::Recovered;
        }
        if (h.heldMs >= kPlayerRestMaxMs)
        {
            h.on = false;
            return PlayerRestEnd::Timeout;
        }
        return PlayerRestEnd::None;
    }

    // What the party says: when a hold starts, once; when the bound passes, once.
    constexpr uint32_t kPlayerRestTellMs = 60 * 1000;
    inline bool TellPlayerRest(bool everTold, uint32_t msSinceLastTell)
    {
        return !everTold || msSinceLastTell >= kPlayerRestTellMs;
    }

    // ---- the healer that is drinking ------------------------------------------------------
    // A bot healer the leader waits for says once that it is drinking - once per wait, at most once
    // a minute, and only when somebody is there to read it. A wait shorter than a few seconds is a
    // blip, not a wait.
    constexpr uint32_t kHealerDrinkTellMs = 60 * 1000;
    constexpr uint32_t kHealerDrinkMinWaitMs = 4000;

    // The healer the wait is about: a healer bot of the party that is sitting with a regeneration
    // aura while the readiness says someone drinks or the healer lacks mana. -1 when it is somebody
    // else (a damage dealer drinking, the player, a healer that stands without a drink to take).
    inline int HealerDrinkSpeaker(PartyFacts const& f, ReadyStatus status)
    {
        if (status != ReadyStatus::Drinking && status != ReadyStatus::LowHealerMana)
            return -1;
        for (size_t i = 0; i < f.members.size(); ++i)
        {
            PartyMemberFacts const& m = f.members[i];
            if (m.isSelf || m.isMaster || !m.isBot || m.gameMaster || !m.isHealerRole || !m.alive || !m.sameMap ||
                !m.sitting)
                continue;
            return int(i);
        }
        return -1;
    }

    struct HealerDrinkWait
    {
        uint32_t waitedMs = 0;  // how long the healer has been the wait
        bool told = false;      // ... and whether it said so in this wait
    };

    // One pass: whether the healer says it now. `speakerFound` is a healer drinking that the leader
    // waits for; a pass without one ends the wait.
    inline bool StepHealerDrink(HealerDrinkWait& w, bool speakerFound, uint32_t dtMs, bool somebodyToTell, bool everTold,
                                uint32_t msSinceLastTell)
    {
        if (!speakerFound)
        {
            w = HealerDrinkWait{};
            return false;
        }
        w.waitedMs += dtMs;
        if (w.told || !somebodyToTell || w.waitedMs < kHealerDrinkMinWaitMs)
            return false;
        if (everTold && msSinceLastTell < kHealerDrinkTellMs)
            return false;
        w.told = true;
        return true;
    }

    // ---------------------------------------------------------------------------------------
    // Party cohesion: how far apart the party is, as one semantic level
    // ---------------------------------------------------------------------------------------

    enum class Cohesion : uint8_t
    {
        Ok,
        SoftWarning,  // someone beyond softRange: finish what we're doing, don't open a new pull
        HardStop,     // someone beyond hardRange: stop advancing
        LostMember,   // a living member not on our map / offline: needs a regroup
    };

    inline char const* ToString(Cohesion c)
    {
        switch (c)
        {
            case Cohesion::Ok:          return "ok";
            case Cohesion::SoftWarning: return "soft_warning";
            case Cohesion::HardStop:    return "hard_stop";
            case Cohesion::LostMember:  return "lost_member";
        }
        return "unknown";
    }

    struct CohesionResult
    {
        Cohesion level = Cohesion::Ok;
        int offender = -1;  // the member that sets the level (farthest one for soft/hard)
    };

    // The master's own distance/presence is judged by MasterTooFar/MasterUnavailable; it still
    // counts toward soft/hard spread like everyone else.
    inline CohesionResult EvaluateCohesion(PartyFacts const& f, ReadinessPolicy const& p)
    {
        CohesionResult r;
        float worstDist = 0.0f;
        for (size_t i = 0; i < f.members.size(); ++i)
        {
            PartyMemberFacts const& m = f.members[i];
            if (m.isSelf || !m.alive)
                continue;
            if (!m.isMaster && (!m.online || !m.sameMap))
                return {Cohesion::LostMember, int(i)};
            if (!m.sameMap)
                continue;
            Cohesion const level = m.distance > p.hardRange ? Cohesion::HardStop
                                 : m.distance > p.softRange ? Cohesion::SoftWarning
                                                            : Cohesion::Ok;
            if (level > r.level || (level == r.level && level != Cohesion::Ok && m.distance > worstDist))
            {
                r.level = level;
                r.offender = int(i);
                worstDist = m.distance;
            }
        }
        return r;
    }

    // Farthest member (not the leader) past hardRange, or -1 - named in the "waiting for X" chat line.
    inline int FindSpreadMember(PartyFacts const& f, ReadinessPolicy const& p)
    {
        int worst = -1;
        float worstDist = p.hardRange;
        for (size_t i = 0; i < f.members.size(); ++i)
        {
            PartyMemberFacts const& m = f.members[i];
            if (m.isSelf || !m.alive || !m.sameMap)
                continue;
            if (m.distance > worstDist)
            {
                worstDist = m.distance;
                worst = int(i);
            }
        }
        return worst;
    }

    // A combat flag with no enemy behind it - nobody attacking the member, no target of its own -
    // stops counting after kStaleCombatMs: mobs left far away with the member on their threat list
    // (e.g. after a wipe) would otherwise keep the whole party "in combat" and the route walk would
    // never resume. Whatever is still out there is met on the way.
    constexpr uint32_t kStaleCombatMs = 20000;

    // An attacker or the member's own victim counts as an enemy behind the combat flag only on the
    // member's map and within kStaleCombatFarYd of it. Dungeon mobs do not leash by distance: a
    // boss that keeps a revived member on its threat list from the far end of the instance, and
    // never comes, is no fight to wait for. One that does come is an enemy again once it is this
    // close, and the stale clock starts over.
    constexpr float kStaleCombatFarYd = 60.0f;
    inline bool EnemyCounts(bool sameMap, float distance)
    {
        return sameMap && distance <= kStaleCombatFarYd;
    }

    // Diagnostics: the brain says Travelling, the leader stands outside any bounded wait, and its
    // combat flag has no enemy behind it. Reported once it lasts kWalkBlockedReportMs, then again
    // every kWalkBlockedRepeatMs while it lasts.
    constexpr uint32_t kWalkBlockedReportMs = 30 * 1000;
    constexpr uint32_t kWalkBlockedRepeatMs = 5 * 60 * 1000;
    inline bool ReportWalkBlocked(uint32_t msBlocked, bool reportedBefore, uint32_t msSinceReport)
    {
        if (msBlocked < kWalkBlockedReportMs)
            return false;
        return !reportedBefore || msSinceReport >= kWalkBlockedRepeatMs;
    }

    inline bool CombatCounts(bool inCombat, bool hasEnemy, uint32_t msWithoutEnemy)
    {
        return inCombat && (hasEnemy || msWithoutEnemy < kStaleCombatMs);
    }

    // A bot that died and walks back alone passes mobs the party left behind, off its route, and a
    // fight it picks there is nothing the party can end: holding the party in combat for it only
    // stops the party, while a recovery about a far-away member waits for it within its own
    // bounds. Within the hard range the party is close enough to be part of the fight.
    inline bool RejoinerFightsApart(bool returningAfterDeath, bool sameMap, float distanceToLeader, float hardRange)
    {
        return returningAfterDeath && sameMap && distanceToLeader > hardRange;
    }

    // The time the party's combat is not held for such fights, from the first of them on one walk
    // back: past it the fight is the party's again (and the fight watch bounds it).
    constexpr uint32_t kRejoinFightApartMaxMs = 5u * 60u * 1000u;
    inline bool FightApartExpired(uint32_t msSinceFirst) { return msSinceFirst >= kRejoinFightApartMaxMs; }

    // A living member's combat counts for the party unless the member fights apart.
    inline bool MemberHoldsFight(PartyMemberFacts const& m)
    {
        return m.alive && m.sameMap && m.inCombat && !m.rejoiningFar;
    }

    inline bool AnyInCombat(PartyFacts const& f)
    {
        if (!f.hasGroup)
            return f.selfInCombat;
        for (PartyMemberFacts const& m : f.members)
            if (MemberHoldsFight(m))
                return true;
        return false;
    }

    // A member other than the leader is dead (a ghost included), wherever it is.
    inline bool AnyMemberDead(PartyFacts const& f)
    {
        for (PartyMemberFacts const& m : f.members)
            if (!m.isSelf && !m.alive)
                return true;
        return false;
    }

    // ---------------------------------------------------------------------------------------
    // Together for a fight: a member cut off from the leader near an enemy
    // ---------------------------------------------------------------------------------------
    //
    // Some ways only the leader takes: a two-point path up a steep slope is walked by the leader's
    // spline, while the followers' own path search finds no way up (or a very long one) and they
    // stay where they are. A fight there is lost at the tank - the healer cannot reach it - and
    // enemies aggro by proximity, so the walk has to stop before the leader is in their reach.
    // Near an enemy, a member that is beyond the soft range AND cut off from the leader - on
    // another level (a drop or rise of kSplitLevelYd or more), or with a way along the navmesh
    // much longer than the straight line - holds the walk. A member that merely lags, in sight on
    // the leader's level, does not: it catches up on its own. The real player is not held by this
    // (the leash is theirs), and members that are dead, offline or on another map have their own
    // readiness statuses.

    // The height difference from which a member beyond the soft range counts as on another level.
    // Ordinary followers beyond the soft range are within 20 yd of the leader's height in all but
    // a few hundredths of the samples; the split places have followers 22-55 yd below.
    constexpr float kSplitLevelYd = 20.0f;
    // A way along the navmesh this many times the straight line is no way for a party to follow.
    constexpr float kSplitWayRatio = 2.0f;
    // The way is judged only for a member this far from the leader, as a fraction of the soft range
    // (the distance a walk order has to bring it under, CutOffWalkDone): a member nearer than that
    // is at the leader's side whatever a pillar or a wall makes of the way - behind it a few yards
    // away it is back in a moment, and standing on the leader (a way found for neither of them) it
    // is not cut off at all.
    constexpr float kSplitWayMinFraction = 0.5f;
    // A cut-off member this much closer than a second ago is coming; anything else (standing, or
    // moving away) is not going to come by itself.
    constexpr float kClosingYd = 2.0f;

    // How long the walk is held for this at most before the wait is handed to the regroup
    // recovery (the same bound as a pull's wait for the party, kPullHoldStillMaxMs) - and how long
    // when a cut-off member is not coming: the recovery's walk order (steep ground included) is
    // what brings it, so it goes out before the leader is in aggro range.
    constexpr uint32_t kApproachHoldMaxMs = 20u * 1000u;
    constexpr uint32_t kSplitHandoffMs = 3u * 1000u;

    // The approach range: the pull range plus the yards the leader covers before a hold takes
    // effect (a tick of the walk and the stop itself).
    constexpr float kApproachMarginYd = 10.0f;
    inline float ApproachRange(float pullRange)
    {
        return pullRange + kApproachMarginYd;
    }

    inline bool EnemyNear(PartyFacts const& f, ReadinessPolicy const& p)
    {
        return f.enemyNearYd <= p.approachRange;
    }

    // A member's reach to the leader as a fight needs it: the straight line, or the way along the
    // navmesh when that is longer.
    inline float ApproachReach(PartyMemberFacts const& m)
    {
        return m.pathDistance > m.distance ? m.pathDistance : m.distance;
    }

    // The members a fight counts on: alive, here, and a bot - not the leader, a real player (the
    // master or any other: the leash and the player's own judgement are theirs) or a GM.
    inline bool CountsForApproach(PartyMemberFacts const& m)
    {
        return !m.isSelf && !m.isMaster && m.isBot && !m.gameMaster && m.alive && m.online && m.sameMap;
    }

    // Whether the way along the navmesh is worth measuring for this member: inside the soft range
    // (outside it the straight line already says apart) but without sight of the leader.
    inline bool NeedsPathProbe(PartyMemberFacts const& m, ReadinessPolicy const& p)
    {
        return CountsForApproach(m) && !m.lineOfSight && m.distance > p.softRange * kSplitWayMinFraction &&
               m.distance <= p.softRange;
    }

    // Beyond the soft range and cut off from the leader: on another level, or by a way much longer
    // than the straight line (a measured one - kUnreachableYd counts).
    inline bool CutOff(PartyMemberFacts const& m, ReadinessPolicy const& p)
    {
        if (!CountsForApproach(m) || ApproachReach(m) <= p.softRange)
            return false;
        bool const otherLevel = m.levelDiff >= kSplitLevelYd;
        bool const longWay = m.distance > p.softRange * kSplitWayMinFraction && m.pathDistance >= 0.0f &&
                             m.pathDistance >= kSplitWayRatio * std::max(m.distance, 10.0f);
        return otherLevel || longWay;
    }

    // The farthest cut-off member, or -1. A walk is only judged with an enemy near; a pull always
    // is (facts that were not measured fall back to the straight line and the height).
    inline int ApproachOffender(PartyFacts const& f, ReadinessPolicy const& p, ReadyPurpose purpose)
    {
        if (!f.hasGroup || (purpose == ReadyPurpose::Walk && (f.approachSuppressed || !EnemyNear(f, p))))
            return -1;
        int offender = -1;
        float worst = 0.0f;
        for (size_t i = 0; i < f.members.size(); ++i)
            if (CutOff(f.members[i], p) && ApproachReach(f.members[i]) > worst)
            {
                worst = ApproachReach(f.members[i]);
                offender = int(i);
            }
        return offender;
    }

    // The hold becomes the regroup recovery's when it has gone on for the bound, or - much sooner
    // - when a cut-off member stands still or moves away: the party will not come by itself.
    inline bool ApproachHandoffDue(PartyFacts const& f, ReadinessPolicy const& p)
    {
        if (f.heldMs >= kApproachHoldMaxMs)
            return true;
        if (f.heldMs < kSplitHandoffMs)
            return false;
        for (PartyMemberFacts const& m : f.members)
            if (CutOff(m, p) && !m.closing)
                return true;
        return false;
    }

    // The members the regroup recovery orders to walk to the leader: every cut-off bot, at once -
    // none of them comes by itself, and an order per escalation window would leave the leader
    // standing for minutes.
    inline std::vector<size_t> CutOffOrderTargets(PartyFacts const& f, ReadinessPolicy const& p)
    {
        std::vector<size_t> out;
        for (size_t i = 0; i < f.members.size(); ++i)
            if (CutOff(f.members[i], p))
                out.push_back(i);
        return out;
    }

    // A walk order given for a cut-off member ends when it is no longer cut off, with room to
    // spare: back on the leader's level (under half the split height) and within half the soft
    // range. The way along the navmesh counts only where it was the reason for the cut-off - a
    // member without sight of the leader - and only when measured (`way`: -1 not measured). In
    // sight the way is not looked at: the member's own search leaves out steep ground, so standing
    // beside the leader on the slope it climbed it finds none. Out of sight with no way found the
    // member stays cut off, as in CutOff, and its walk goes on to the walk's own fallback. The ordinary rejoin (within the
    // soft range) would end the walk where it started for a member that is near by the straight
    // line, or still a level below. Done implies not cut off.
    inline bool CutOffWalkDone(float distance, float levelDiff, float way, bool sight, ReadinessPolicy const& p)
    {
        if (levelDiff >= kSplitLevelYd / 2.0f || distance > p.softRange / 2.0f)
            return false;
        if (!sight && way >= 0.0f && way >= kSplitWayRatio * std::max(distance, 10.0f))
            return false;
        return true;
    }

    // The hold's own clock (the state a session keeps): when the approach offender first held, when
    // it was last there, when the last hold ended. It is counted from the first offender whatever
    // state the session is in (a fight just over, a drink), cleared after kHoldClearMs without
    // one, and no new hold starts within kReholdGapMs of an end (a member hovering at the edge does
    // not stop and start the walk).
    constexpr uint32_t kHoldClearMs = 1000;
    constexpr uint32_t kReholdGapMs = 2000;

    struct ApproachHoldClock
    {
        uint32_t since = 0;  // 0 = no hold
        uint32_t seen = 0;
        uint32_t ended = 0;
    };

    struct ApproachHoldStep
    {
        uint32_t heldMs = 0;
        bool suppressed = false;  // the offender is not held for now
        bool started = false;     // this step began a hold
    };

    // `now` is never 0. A paused session holds for nothing.
    inline ApproachHoldStep StepApproachHold(ApproachHoldClock& c, bool offender, bool paused, uint32_t now)
    {
        ApproachHoldStep r;
        if (paused)
        {
            c = ApproachHoldClock();
            return r;
        }
        r.suppressed = !c.since && c.ended && uint32_t(now - c.ended) < kReholdGapMs;
        if (offender && !r.suppressed)
        {
            if (!c.since)
            {
                c.since = now;
                r.started = true;
            }
            c.seen = now;
        }
        else if (c.since && uint32_t(now - c.seen) >= kHoldClearMs)
        {
            c.since = 0;
            c.ended = c.seen;
        }
        r.heldMs = c.since ? uint32_t(now - c.since) : 0;
        return r;
    }

    // Enemies this far above or below the leader are on another floor: they do not aggro it, and
    // do not count as near. Not less than a climb's top: the enemy at the head of a ramp is 15 yd
    // above the leader only a few yards from it, too late to hold in front of it.
    constexpr float kEnemyFloorYd = 25.0f;
    inline bool EnemyOnLeaderFloor(float heightDiff) { return std::fabs(heightDiff) <= kEnemyFloorYd; }

    inline Readiness EvaluateReadiness(PartyFacts const& f, ReadinessPolicy const& p, ReadyPurpose purpose)
    {
        if (MasterUnavailable(f))
            return {ReadyStatus::MasterUnavailable, -1};
        if (!f.hasGroup)
            return {purpose == ReadyPurpose::Walk && f.selfInCombat ? ReadyStatus::PartyInCombat : ReadyStatus::Ready, -1};

        std::vector<MemberFacts> healerFacts;
        for (PartyMemberFacts const& m : f.members)
        {
            MemberFacts h;
            h.isHealer = m.isHealerBySpec;
            h.alive = m.alive;
            h.sameMap = m.sameMap;
            healerFacts.push_back(h);
        }
        if (EvaluateHealer(healerFacts) == HealerAvailability::Unavailable)
            return {ReadyStatus::HealerUnavailable, -1};

        for (size_t i = 0; i < f.members.size(); ++i)
        {
            PartyMemberFacts const& m = f.members[i];
            if (!m.isSelf && !m.isMaster && !m.alive)
                return {ReadyStatus::MemberDead, int(i)};  // leader's own death and the master's are handled elsewhere
        }

        CohesionResult const cohesion = EvaluateCohesion(f, p);
        if (cohesion.level == Cohesion::LostMember)
            return {ReadyStatus::MemberLost, cohesion.offender};

        if (purpose == ReadyPurpose::Walk && AnyInCombat(f))
        {
            // who is fighting - a fight nobody can see the end of has to be traceable to a member
            for (size_t i = 0; i < f.members.size(); ++i)
                if (MemberHoldsFight(f.members[i]))
                    return {ReadyStatus::PartyInCombat, int(i)};
            return {ReadyStatus::PartyInCombat, -1};
        }

        float lowestHealerMana = 100.0f;
        for (PartyMemberFacts const& m : f.members)
        {
            // A far rejoiner is judged by its distance alone: its mana and meals are no wait of
            // the party's (a resource wait aborts after the recovery windows; the walk back has
            // its own bounds).
            if (m.isSelf || !m.alive || m.returningFar)
                continue;
            if (m.sitting && m.sameMap)
                return {ReadyStatus::Drinking, -1};
            if (m.isHealerRole && !m.gameMaster && m.manaPct < lowestHealerMana)
                lowestHealerMana = m.manaPct;
        }
        for (size_t i = 0; i < f.members.size(); ++i)
        {
            PartyMemberFacts const& m = f.members[i];
            if (m.alive && m.sameMap && !m.inCombat && !m.returningFar && m.healthPct < p.minHealthPct)
                return {ReadyStatus::LowHealth, int(i)};
        }
        if (lowestHealerMana < p.healerManaPct)
            return {ReadyStatus::LowHealerMana, -1};
        if (f.playerRest)
        {
            for (size_t i = 0; i < f.members.size(); ++i)
                if (f.members[i].isMaster)
                    return {ReadyStatus::PlayerResting, int(i)};
            return {ReadyStatus::PlayerResting, -1};
        }

        if (MasterTooFar(f, p))
            return {ReadyStatus::MasterTooFar, -1};
        if (cohesion.level == Cohesion::HardStop)
            return {ReadyStatus::Fragmented, cohesion.offender};
        if (cohesion.level == Cohesion::SoftWarning && purpose == ReadyPurpose::Pull)
            return {ReadyStatus::PartySpread, cohesion.offender};
        // A new pull needs a healer that can heal the tank - in sight and in range. A party
        // without a healer is not held here (that has its own policy).
        if (purpose == ReadyPurpose::Pull)
        {
            bool anyHealer = false, healerInReach = false;
            int offender = -1;
            for (size_t i = 0; i < f.members.size(); ++i)
            {
                PartyMemberFacts const& m = f.members[i];
                if (m.isSelf || !m.isHealerBySpec || !m.alive || !m.sameMap || m.gameMaster)
                    continue;
                anyHealer = true;
                if (m.lineOfSight && m.distance <= p.healReach)
                    healerInReach = true;
                else if (offender < 0)
                    offender = int(i);
            }
            if (anyHealer && !healerInReach)
                return {ReadyStatus::HealerOutOfReach, offender};
        }
        // Together, as a fight needs it (see above). A pull keeps its own statuses; the walk's hold
        // turns into the regroup recovery's "too spread" once it is due (ApproachHandoffDue).
        int const apart = ApproachOffender(f, p, purpose);
        if (apart >= 0)
        {
            if (purpose == ReadyPurpose::Pull)
                return {ReadyStatus::PartySpread, apart};
            return {ApproachHandoffDue(f, p) ? ReadyStatus::Fragmented : ReadyStatus::PartyApart, apart};
        }
        return {};
    }

    // ---------------------------------------------------------------------------------------
    // Leader state machine (DungeonLeadBrain) - the one authoritative state of a session
    // ---------------------------------------------------------------------------------------

    enum class LeadState : uint8_t
    {
        Starting,      // leadership requested, not yet observed; nothing applied
        WaitingReady,  // party not ready (or paused) - hold position, no new pulls
        Travelling,    // party ready, walking the route
        PrePull,       // in range of the pack, preparing the pull (marking)
        Pulling,       // attack ordered, fight not established yet
        BossPrep,      // the current pack is a boss: preparing / opening the pull
        Combat,        // someone in the party is fighting
        BossCombat,    // fighting the current boss (its own anchor and leash)
        PostCombat,    // fight over, party not ready yet
        WipeRecovery,  // leader dead - waiting for the run back (resurrection in place or the walk back)
        Recovery,      // a bounded recovery is running (DungeonRecoveryController)
        Completing,    // route finished, session held until stopped
        Stopping,      // strategies restored, leader handback not yet observed
    };

    inline char const* ToString(LeadState s)
    {
        switch (s)
        {
            case LeadState::Starting:     return "starting";
            case LeadState::WaitingReady: return "waiting_ready";
            case LeadState::Travelling:   return "travelling";
            case LeadState::PrePull:      return "pre_pull";
            case LeadState::Pulling:      return "pulling";
            case LeadState::BossPrep:     return "boss_prep";
            case LeadState::Combat:       return "combat";
            case LeadState::BossCombat:   return "boss_combat";
            case LeadState::PostCombat:   return "post_combat";
            case LeadState::WipeRecovery: return "wipe_recovery";
            case LeadState::Recovery:     return "recovery";
            case LeadState::Completing:   return "completing";
            case LeadState::Stopping:     return "stopping";
        }
        return "unknown";
    }

    // Starting and Stopping are driven by the leadership reconciliation, everything else by
    // DecideActive below.
    inline bool IsActive(LeadState s) { return s != LeadState::Starting && s != LeadState::Stopping; }

    // Liveness: a session whose leader neither moved nor produced a progress event for this long is
    // stuck where no other rule sees it; it ends as session_stalled instead of running into an
    // outside timeout. Exempt: what is bounded on its own - wipe recovery, a recovery, a wait at a
    // door or for a step's event (`boundedWait`) - a pause, a finished route held for its player,
    // and a session waiting for its real player (`waitsForPlayer`, LivenessWaitsForPlayer). A
    // fight is watched by its own, longer limit (kFightStallMs, FightWatchApplies below).
    constexpr uint32_t kSessionStallMs = 5 * 60 * 1000;
    // Movement for this watch is displacement: the leader has moved when it stands kLivenessMoveYd
    // or more from where the movement clock was last restarted. Turning or circling in place (around a
    // unit that evades, along a wall) does not leave that spot and does not restart the clock.
    constexpr float kLivenessMoveYd = 5.0f;
    struct LivenessMark
    {
        uint32_t ts = 0;  // when the movement clock was last restarted (0 = never)
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };
    inline bool LeftSpot(LivenessMark const& m, float x, float y, float z)
    {
        float const dx = x - m.x, dy = y - m.y, dz = z - m.z;
        return dx * dx + dy * dy + dz * dz >= kLivenessMoveYd * kLivenessMoveYd;
    }
    // The movement clock of one pass: restarted at the leader's position while nothing is watched,
    // the first time, and when it left its spot. Returns the time since the restart.
    inline uint32_t LivenessSinceMove(LivenessMark& m, bool watching, float x, float y, float z, uint32_t now)
    {
        if (!watching || !m.ts || LeftSpot(m, x, y, z))
        {
            m.ts = now;
            m.x = x;
            m.y = y;
            m.z = z;
        }
        return now - m.ts;
    }
    // Walk ticks of a step's event wait closer than this belong to one wait (a talk step asks every
    // 5 s); a longer gap was a fight or a recovery.
    constexpr uint32_t kEventWaitGapMs = 15000;
    // Events a session writes over and over while it only waits, holds or flaps between two
    // readings, whatever it is stuck on: the wait report (every 10 s while the party is not ready),
    // a pack or pull that flips between two states, a hold, a target plan or a crowd control mark
    // renewed for an enemy that keeps evading or reappearing (and the report of the evade itself),
    // the guard repairing the strategies.
    // None of them moves the route on, so none of them keeps a stuck session alive. The waits that
    // are bounded on their own stay exempt from the watch by other means (LivenessBoundedWait,
    // LivenessApplies), not by these events: a door (DoorWaitSeconds), a step's event
    // (EventWaitSeconds), a bot's run back, a recovery. The pull's own timeouts (the initiate and
    // establish timeouts of PullPolicy, kPullHoldStillMaxMs) are far shorter than the watch. A wait
    // without a bound of its own - the party in combat as a member reports it, a party spread out, a
    // healer out of reach - is watched like any other state.
    inline bool LivenessRepeatEvent(std::string_view event)
    {
        return event == "waiting" || event == "pack_state" || event == "pack_resolution" || event == "pull_state" ||
               event == "leash_hold" || event == "pickup_hold" || event == "pickup_hold_end" ||
               event == "target_plan" || event == "mark_moon" ||
               event == "combat_unit_joined" || event == "mob_fleeing" || event == "cc_outcome" ||
               event == "cc_landed" || event == "cc_released" ||
               event == "dead_member_state" || event == "strategy_restored" || event == "pull_gate" ||
               event == "boss_state" || event == "boss_state_conflict" || event == "unit_evaded" ||
               event == "recovery_clock_restart" || event == "fight_opener" || event == "first_hit" ||
               event == "mark_hold" || event == "boss_open" || event == "boss_fight_sample" || event == "boss_phase" ||
               event == "fall_rescue" || event == "rest_hold" || event == "cone_dodge" || event == "enemy_casts";
    }
    // Events that say nothing has moved on do not count as progress: diagnostics, position samples
    // and path decisions of a leader that stands (or re-paths) in place, the player's comings and
    // goings, and what the test tool's simulated player and the queue start write on their own
    // clocks. Movement counts on its own.
    inline bool LivenessCountsEvent(std::string_view event)
    {
        return event != "walk_blocked" && event != "position_sample" && event != "path_decision" &&
               event != "player_absence_start" && event != "player_absence_end" && event != "stuck_enemy" &&
               event != "sim_player" && event != "queue_run_end" && event != "queue_breakup" && event != "player_hold" &&
               event != "player_chat" &&
               !LivenessRepeatEvent(event);
    }
    // A wait that is bounded on its own: an interaction in progress or issued, or a step's event
    // wait that ticked within kEventWaitGapMs.
    inline bool LivenessBoundedWait(bool interactionActive, bool interactionIssued, bool eventWaitTicked,
                                    uint32_t msSinceEventWaitTick)
    {
        return interactionActive || interactionIssued || (eventWaitTicked && msSinceEventWaitTick < kEventWaitGapMs);
    }
    inline bool LivenessApplies(LeadState s, bool paused, bool boundedWait, bool waitsForPlayer = false)
    {
        if (paused || boundedWait || waitsForPlayer)
            return false;
        switch (s)
        {
            case LeadState::WaitingReady:
            case LeadState::Travelling:
            case LeadState::PrePull:
            case LeadState::Pulling:
            case LeadState::PostCombat:
            case LeadState::BossPrep:
                return true;
            default:
                return false;
        }
    }
    inline bool SessionStalled(uint32_t msSinceEvent, uint32_t msSinceMove, uint32_t limitMs = kSessionStallMs)
    {
        return msSinceEvent >= limitMs && msSinceMove >= limitMs;
    }

    // ---- fights ----
    //
    // Nothing else ends a fight that never ends: the brain keeps the combat state while any living
    // member of the party has the combat flag with an enemy within reach, and one enemy that cannot
    // be reached, hurt or shaken off (evading, unattackable, out of the tank's sight) holds it
    // for ever. A fight is therefore watched like any other state, with its own limit and its own
    // idea of progress:
    //  - a kill: `mob_died` / `boss_killed` - an enemy of the fight is gone for good. Nothing else
    //    that is written during a fight counts: a target plan, a crowd control mark, a join, a
    //    pack or pull change, a death or revival of a member all repeat when an enemy keeps evading,
    //    fleeing or reappearing, and would hold a fight open for ever;
    //  - damage: the health of the enemies holding the fight going down for good (FightDamageProgress)
    //    - a long fight whose only change is health bars is progress, and not a stall;
    //  - the leader's movement does not count: a tank chasing an enemy that keeps running home moves
    //    without the fight moving.
    // Limit: 10 minutes without either - twice the stall limit of the other states and well past
    // an ordinary fight, which ends within a few minutes of its start; a fight that is really being
    // fought deals damage or kills something all the while.
    constexpr uint32_t kFightStallMs = 10 * 60 * 1000;
    inline bool FightCountsEvent(std::string_view event)
    {
        return event == "mob_died" || event == "boss_killed";
    }
    // The fight states are watched, outside a pause and outside the wait for the session's real
    // player (the same exemption, for the same bounded time, as any watched state).
    inline bool FightWatchApplies(LeadState s, bool paused, bool waitsForPlayer)
    {
        return !paused && !waitsForPlayer && (s == LeadState::Combat || s == LeadState::BossCombat);
    }
    // The enemies holding a fight as one number, independent of their order: the sum of a mix of
    // each unit's id. It changes when an enemy joins or leaves - and must tell sets apart whose ids
    // merely add up the same.
    inline uint64_t FightEnemyMix(uint64_t id)
    {
        uint64_t z = id + 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    // The lowest total health the enemies holding the fight have had since the set last changed.
    // Damage counts when the total falls by at least a hundredth of its maximum below that mark -
    // only a new low counts, so an enemy that heals up and is hurt again by the same amount (or one
    // that flickers in and out of reach) is no progress; a changed set (one joined, one died or left
    // reach: deaths are events of their own) starts the mark over without counting.
    constexpr uint64_t kFightDamageDivisor = 100;
    struct FightHealthMark
    {
        bool set = false;
        uint64_t signature = 0;
        uint64_t low = 0;
    };
    inline bool FightDamageProgress(FightHealthMark& mark, uint64_t signature, uint64_t health, uint64_t maxHealth)
    {
        if (!mark.set || mark.signature != signature)
        {
            mark.set = true;
            mark.signature = signature;
            mark.low = health;
            return false;
        }
        uint64_t const step = std::max<uint64_t>(1, maxHealth / kFightDamageDivisor);
        if (health + step > mark.low)
            return false;
        mark.low = health;
        return true;
    }
    inline bool FightStalled(uint32_t msSinceEvent, uint32_t msSinceDamage, uint32_t limitMs = kFightStallMs)
    {
        return msSinceEvent >= limitMs && msSinceDamage >= limitMs;
    }

    // ---- an enemy that holds a fight and cannot be hurt ----
    //
    // The fight watch above ends a session after ten minutes. Most of what holds a fight that long is
    // one enemy the party cannot damage at all: a creature that cannot path to its target takes no
    // damage from anything while it stays so (the core turns every hit into an evade), and a stranger
    // case is an enemy that is plainly attackable and still loses no health. Such an enemy is found
    // early, per unit, by its own health clock, and then either shaken (it is made the skull target
    // again) or - when it is no part of what the route asks for - left out of the module's combat rule
    // so the party walks on. A unit the route needs ends the objective through its failure policy, and
    // only on the evidence that the core lets no damage through.
    //
    // A unit counts as stuck only when it is the last one standing: no kill for kStuckLoneMs, and
    // every other enemy has gone as long without taking damage. The unit's own clock restarts for as
    // long as another enemy is still being fought, so a unit that merely waited its turn never counts.
    // An excused unit (crowd controlled, shielded, ...) counts as still active for the others: while
    // one is held, nothing else in the fight is judged. Health that goes down between two passes is
    // damage; excused time does not count.
    constexpr uint32_t kStuckLoneMs = 20 * 1000;             // alone this long before a unit is judged
    constexpr uint32_t kStuckUnreachableMs = 45 * 1000;      // cannot reach its target and takes no damage
    constexpr uint32_t kStuckNoDamageMs = 120 * 1000;        // attackable, reachable, and takes no damage
    constexpr uint32_t kStuckRequiredMs = 180 * 1000;        // the same, cannot reach, for a unit the route needs
    constexpr uint32_t kStuckUnreachableGapMs = 15 * 1000;   // the flag may drop for a tick when the core retries
    constexpr uint32_t kStuckTrackerGraceMs = 10 * 1000;     // a unit out of the scan this long is forgotten
    constexpr float kStuckClosingYd = 3.0f;                  // the party got this much closer ...
    constexpr uint32_t kStuckClosingMs = 20 * 1000;          // ... within this long: still approaching
    constexpr uint32_t kStuckRetargetAttempts = 2;
    constexpr uint32_t kStuckRetargetWaitMs = 20 * 1000;
    constexpr uint32_t kStuckIgnoreMaxMs = 10 * 60 * 1000;   // a unit left out comes back after this
    constexpr uint32_t kStuckRestoreGraceMs = 6 * 1000;      // the party is released from it for this long first
    constexpr uint8_t kStuckMaxRestores = 2;                 // it is left out at most this often, then it is the watch's
    constexpr float kStuckIgnoreChaseYd = 6.0f;              // it moved this far from where it was left: it chases
    constexpr uint32_t kStuckSwingExcuseMs = 180 * 1000;     // a swing at a unit that loses nothing holds its clock this long
    constexpr uint32_t kStuckSwingGapMs = 10 * 1000;         // swings this far apart are one run of swings (instant casts leave gaps)
    constexpr float kStuckMeleeYd = 6.0f;                    // a member swings only from this close ...
    constexpr float kStuckCastYd = 40.0f;                    // ... and casts from this far, in sight
    constexpr size_t kStuckMaxUnits = 8;
    constexpr uint8_t kStuckMaxReports = 5;                  // snapshots per unit, however often it flips

    enum class StuckRung : uint8_t
    {
        None,
        Detected,
        Retarget,
        Ignored,
        Failed,
    };

    inline char const* ToString(StuckRung r)
    {
        switch (r)
        {
            case StuckRung::None:     return "none";
            case StuckRung::Detected: return "detected";
            case StuckRung::Retarget: return "retarget";
            case StuckRung::Ignored:  return "ignored";
            case StuckRung::Failed:   return "objective_failed";
        }
        return "unknown";
    }

    // What the game-facing code reads of one enemy of the fight in one pass.
    struct StuckEnemySample
    {
        uint64_t health = 0;
        uint64_t maxHealth = 0;
        bool attackable = true;
        bool evading = false;
        bool unreachable = false;        // the core says it cannot path to its target
        bool crowdControlled = false;
        bool immuneFlag = false;
        bool fleeing = false;            // running away or running for help
        bool damageImmune = false;       // immune to physical and magic damage by aura
        bool shielded = false;           // an absorb shield is up
        bool partyAttacking = false;     // a party member that can reach it swings or casts at it
        float nearestPartyYd = 0.0f;     // the closest living party member
    };

    // Why a unit's clock is held, for the report.
    enum class StuckExcuse : uint8_t
    {
        None,
        NotAttackable,
        Evading,
        CrowdControlled,
        ImmuneFlag,
        Fleeing,
        DamageImmune,
        Shielded,
        PartyAttacking,
    };

    inline char const* ToString(StuckExcuse e)
    {
        switch (e)
        {
            case StuckExcuse::None:            return "";
            case StuckExcuse::NotAttackable:   return "not_attackable";
            case StuckExcuse::Evading:         return "evading";
            case StuckExcuse::CrowdControlled: return "crowd_controlled";
            case StuckExcuse::ImmuneFlag:      return "immune_flag";
            case StuckExcuse::Fleeing:         return "fleeing";
            case StuckExcuse::DamageImmune:    return "damage_immune";
            case StuckExcuse::Shielded:        return "shielded";
            case StuckExcuse::PartyAttacking:  return "party_attacking";
        }
        return "";
    }

    // Swinging at a unit that loses no health says nothing of a unit the core lets no hit through; for
    // any other it says the unit is healed or shielded, which is a fight and not a stall.
    inline StuckExcuse StuckExcuseOf(StuckEnemySample const& s)
    {
        if (!s.attackable)
            return StuckExcuse::NotAttackable;
        if (s.evading)
            return StuckExcuse::Evading;
        if (s.crowdControlled)
            return StuckExcuse::CrowdControlled;
        if (s.immuneFlag)
            return StuckExcuse::ImmuneFlag;
        if (s.fleeing)
            return StuckExcuse::Fleeing;
        if (s.damageImmune)
            return StuckExcuse::DamageImmune;
        if (s.shielded)
            return StuckExcuse::Shielded;
        if (s.partyAttacking && !s.unreachable)
            return StuckExcuse::PartyAttacking;
        return StuckExcuse::None;
    }
    inline bool StuckExcused(StuckEnemySample const& s) { return StuckExcuseOf(s) != StuckExcuse::None; }

    // One enemy's own clocks, kept between passes.
    struct StuckEnemyTracker
    {
        uint64_t id = 0;
        bool set = false;
        uint32_t seenTs = 0;             // first pass it was in the scan
        uint32_t lastSeenTs = 0;
        uint32_t damageTs = 0;           // last pass its health went down, or it was excused
        uint32_t busyTs = 0;             // last pass another enemy was still being fought
        uint64_t lastHealth = 0;
        uint64_t lowHealth = 0;          // the lowest health since the unit last was not cut off from its target
        bool unreachableOn = false;
        uint32_t unreachableSinceTs = 0;
        uint32_t unreachableSeenTs = 0;
        float bestYd = 0.0f;             // the closest the party has been
        uint32_t closeTs = 0;            // last time the party got kStuckClosingYd closer
        bool swinging = false;           // the party has swung at it since swingSinceTs, without it losing health
        uint32_t swingSinceTs = 0;
        uint32_t lastSwingTs = 0;        // the last pass a member swung at it
        bool swingExpired = false;       // ... for longer than kStuckSwingExcuseMs: the swings no longer excuse it
        StuckRung rung = StuckRung::None;
        uint32_t rungTs = 0;
        uint8_t attempts = 0;
        uint8_t reports = 0;             // snapshots written for it
        bool required = false;           // the route needed it at some pass (it stays so: a step reset must not undo it)
        bool stepLatched = false;        // it belonged to a step ...
        uint32_t latchedStep = 0;        // ... this one
        StuckExcuse excuse = StuckExcuse::None;
    };

    // Records one pass of an enemy: any drop in health is damage, an excuse holds the clock. Swings of
    // the party excuse a unit that loses nothing only for kStuckSwingExcuseMs; then it is judged from
    // the start of the swings, and no longer counts as active for the others.
    //
    // A unit that cannot reach its target is hit now and then, when its path search flickers for a
    // moment, and the core heals it back to full while it stays so: its health goes down and up
    // again for as long as the fight lasts, and no hit ever hurts it. There only a new low counts as
    // damage - health below the lowest it has had since it last was not cut off from its target (the
    // flag may drop for a tick, kStuckUnreachableGapMs) - the way the fight watch counts it.
    inline void ObserveStuckEnemy(StuckEnemyTracker& t, uint32_t now, StuckEnemySample const& s)
    {
        if (!t.set)
        {
            t.set = true;
            t.seenTs = t.damageTs = t.swingSinceTs = now;
            t.lastHealth = t.lowHealth = s.health;
            t.bestYd = s.nearestPartyYd;
            t.closeTs = 0;
        }
        else
        {
            bool const cutOff = s.unreachable || (t.unreachableOn && now - t.unreachableSeenTs <= kStuckUnreachableGapMs);
            bool const damaged = cutOff ? s.health < t.lowHealth : s.health < t.lastHealth;
            if (damaged)
                t.damageTs = t.swingSinceTs = now;
            t.lowHealth = cutOff ? std::min(t.lowHealth, s.health) : s.health;
            t.lastHealth = s.health;
            if (s.nearestPartyYd + kStuckClosingYd < t.bestYd)
            {
                t.bestYd = s.nearestPartyYd;
                t.closeTs = now;
            }
        }
        t.lastSeenTs = now;
        StuckEnemySample without = s;
        without.partyAttacking = false;
        t.excuse = StuckExcuseOf(without);
        bool const swingNow = t.excuse == StuckExcuse::None && s.partyAttacking && !s.unreachable;
        if (swingNow)
        {
            if (!t.swinging)
            {
                t.swinging = true;
                t.swingSinceTs = now;
            }
            t.lastSwingTs = now;
        }
        // a pass without a swing does not end the run of swings: a caster has gaps between its casts
        if (t.swinging && t.excuse == StuckExcuse::None && !s.unreachable && now - t.lastSwingTs <= kStuckSwingGapMs)
        {
            t.swingExpired = now - t.swingSinceTs >= kStuckSwingExcuseMs;
            if (!t.swingExpired)
                t.excuse = StuckExcuse::PartyAttacking;
            else if (int32_t(t.damageTs - t.swingSinceTs) > 0)
                t.damageTs = t.swingSinceTs;
        }
        else
        {
            t.swinging = false;
            t.swingExpired = false;
        }
        if (t.excuse != StuckExcuse::None)
            t.damageTs = now;
        if (s.unreachable)
        {
            if (!t.unreachableOn || now - t.unreachableSeenTs > kStuckUnreachableGapMs)
                t.unreachableSinceTs = now;
            t.unreachableOn = true;
            t.unreachableSeenTs = now;
        }
    }

    // The clocks run from the last of: its own last damage or excuse, and the last pass another enemy
    // was still being fought - a unit that waited its turn has not been waiting for damage.
    inline uint32_t StuckNoDamageMs(StuckEnemyTracker const& t, uint32_t now)
    {
        if (!t.set)
            return 0;
        uint32_t const since = int32_t(t.busyTs - t.damageTs) > 0 ? t.busyTs : t.damageTs;
        return now - since;
    }
    inline uint32_t StuckUnreachableFor(StuckEnemyTracker const& t, uint32_t now)
    {
        if (!t.unreachableOn || now - t.unreachableSeenTs > kStuckUnreachableGapMs)
            return 0;
        uint32_t const since = int32_t(t.busyTs - t.unreachableSinceTs) > 0 ? t.busyTs : t.unreachableSinceTs;
        return now - since;
    }
    inline bool StuckPartyClosing(StuckEnemyTracker const& t, uint32_t now)
    {
        return t.closeTs && now - t.closeTs < kStuckClosingMs;
    }

    struct StuckEnemyFacts
    {
        bool fightWatched = false;       // FightWatchApplies
        bool partyInFight = false;       // a living party member holds this fight
        uint32_t msSinceKill = 0;        // no kill in the fight for this long (or the watch just began)
        uint32_t othersActive = 0;       // other enemies that are still changing: new, held, or hurt in the last kStuckLoneMs
        uint32_t msNoDamage = 0;
        uint32_t msUnreachable = 0;
        bool partyClosing = false;
        bool required = false;           // the route needs this unit (boss, pack member, creature of the step)
        StuckEnemySample sample;
    };

    enum class StuckVerdict : uint8_t { None, Detected };

    // A unit the route needs is judged on one thing only: the core's own answer that it cannot reach its
    // target (so it takes no damage), for as long as kStuckRequiredMs. Anything else about it - a long
    // fight, a boss that heals - is the fight watch's.
    inline StuckVerdict EvaluateStuckEnemy(StuckEnemyFacts const& f)
    {
        if (!f.fightWatched || !f.partyInFight || StuckExcused(f.sample) || f.partyClosing || f.othersActive > 0 ||
            f.msSinceKill < kStuckLoneMs || f.msNoDamage < kStuckLoneMs)
            return StuckVerdict::None;
        if (f.required)
            return f.sample.unreachable && f.msUnreachable >= kStuckRequiredMs && f.msNoDamage >= kStuckRequiredMs
                       ? StuckVerdict::Detected
                       : StuckVerdict::None;
        if (f.sample.unreachable && f.msUnreachable >= kStuckUnreachableMs && f.msNoDamage >= kStuckUnreachableMs)
            return StuckVerdict::Detected;
        return f.msNoDamage >= kStuckNoDamageMs ? StuckVerdict::Detected : StuckVerdict::None;
    }

    enum class StuckAction : uint8_t
    {
        None,
        Detect,        // the ladder starts (and, within the cap, the snapshot is written)
        Retarget,      // skull on it, attack order
        Quarantine,    // leave it out of the module's combat rule
        FailObjective, // the objective failure policy
        Clear,         // it is no longer stuck
    };

    struct StuckLadderFacts
    {
        StuckVerdict verdict = StuckVerdict::None;
        StuckRung rung = StuckRung::None;
        uint8_t attempts = 0;
        uint32_t msInRung = 0;
        bool required = false;
        bool actOnStep = false;          // the unit belongs to the step that is current now
        bool victimIsRealPlayer = false; // a real player is what it fights: not for the module to leave
        bool budgetLeft = true;          // it has been left out and come back fewer than kStuckMaxRestores times
        bool damageImmune = false;       // it cannot path to its target now: the core ignores every hit
        bool damagedSinceRung = false;
    };

    inline StuckAction DecideStuckLadder(StuckLadderFacts const& f)
    {
        auto const terminal = [&f]() {
            // a unit the route needs of this step goes to the objective policy; one it no longer needs (the
            // step was skipped, or it is another step's) is left out when the core lets no hit through it -
            // one that can be hurt stays with the fight watch
            if (f.required && f.actOnStep)
                return StuckAction::FailObjective;
            if (f.required && !f.damageImmune)
                return StuckAction::None;
            return f.victimIsRealPlayer || !f.budgetLeft ? StuckAction::None : StuckAction::Quarantine;
        };
        auto const next = [&f, &terminal]() {
            // a unit that takes no damage at all is not shaken by a new target
            if (!f.damageImmune && !f.required && f.attempts < kStuckRetargetAttempts)
                return StuckAction::Retarget;
            return terminal();
        };
        switch (f.rung)
        {
            case StuckRung::None:
                return f.verdict == StuckVerdict::Detected ? StuckAction::Detect : StuckAction::None;
            case StuckRung::Detected:
                return f.verdict == StuckVerdict::None ? StuckAction::Clear : next();
            case StuckRung::Retarget:
                if (f.damagedSinceRung || f.verdict == StuckVerdict::None)
                    return StuckAction::Clear;
                return f.msInRung >= kStuckRetargetWaitMs ? next() : StuckAction::None;
            case StuckRung::Failed:
                // the objective policy gave the unit another round (or the step is another now): judge it afresh
                return !f.actOnStep || f.msInRung >= kStuckRequiredMs ? StuckAction::Clear : StuckAction::None;
            case StuckRung::Ignored:
                break;
        }
        return StuckAction::None;
    }

    // One enemy of the fight in one pass, as the game-facing code reads it.
    struct StuckUnitInput
    {
        uint64_t id = 0;
        StuckEnemySample sample;
        bool required = false;
        bool belongsToStep = false;      // a locked member of the current pack, or the creature the current step is about
        bool victimIsRealPlayer = false;
        uint8_t restores = 0;            // how often it was left out and came back
    };

    struct StuckPassInput
    {
        uint32_t now = 0;
        bool fightWatched = false;
        uint32_t msSinceKill = 0;
        uint32_t stepIndex = 0;
        std::vector<StuckUnitInput> units;
    };

    struct StuckDecision
    {
        uint64_t id = 0;
        StuckAction action = StuckAction::None;
        bool snapshot = false;           // Detect: within the cap of snapshots
        uint8_t attempt = 0;             // Retarget: which one
        char const* why = "";            // Clear: why
        uint32_t msNoDamage = 0;
        uint32_t msUnreachable = 0;
        uint32_t othersActive = 0;
        bool required = false;
    };

    // One pass over the enemies of a fight: the trackers, the verdicts, the ladder and its state. The
    // caller carries out each decision; a unit left out (Quarantine) is dropped from the trackers. A
    // pass that is not a watched fight forgets everything. At most one unit is given the skull per pass.
    inline std::vector<StuckDecision> StuckPass(std::vector<StuckEnemyTracker>& trackers, StuckPassInput const& in)
    {
        std::vector<StuckDecision> out;
        uint32_t const now = in.now;
        if (!in.fightWatched)
        {
            trackers.clear();
            return out;
        }
        trackers.erase(std::remove_if(trackers.begin(), trackers.end(),
                                      [now](StuckEnemyTracker const& t) { return now - t.lastSeenTs > kStuckTrackerGraceMs; }),
                       trackers.end());
        trackers.reserve(kStuckMaxUnits);

        // the trackers of this pass; a unit beyond the cap is not tracked and counts as still active
        std::vector<StuckEnemyTracker*> mine(in.units.size(), nullptr);
        uint32_t untracked = 0;
        for (size_t i = 0; i < in.units.size(); ++i)
        {
            uint64_t const id = in.units[i].id;
            auto it = std::find_if(trackers.begin(), trackers.end(), [id](StuckEnemyTracker const& t) { return t.id == id; });
            if (it == trackers.end())
            {
                if (trackers.size() >= kStuckMaxUnits)
                {
                    ++untracked;
                    continue;
                }
                trackers.emplace_back();
                trackers.back().id = id;
                it = trackers.end() - 1;
            }
            ObserveStuckEnemy(*it, now, in.units[i].sample);
            if (in.units[i].required)
                it->required = true;
            if (in.units[i].belongsToStep && !it->stepLatched)
            {
                it->stepLatched = true;
                it->latchedStep = in.stepIndex;
            }
            mine[i] = &*it;
        }
        // the pointers are stable: nothing is added or removed from here on until the end

        // who else is still being fought, judged before any clock is restarted
        std::vector<uint32_t> others(in.units.size(), 0);
        for (size_t i = 0; i < in.units.size(); ++i)
        {
            if (!mine[i])
                continue;
            others[i] = untracked;
            for (size_t j = 0; j < in.units.size(); ++j)
                if (j != i && mine[j] && now - mine[j]->damageTs < kStuckLoneMs)
                    ++others[i];
        }
        // a unit that waits while others are fought has not been waiting for damage: its clocks start over
        for (size_t i = 0; i < in.units.size(); ++i)
            if (mine[i] && others[i] > 0)
                mine[i]->busyTs = now;

        bool skullTaken = false;
        std::vector<uint64_t> gone;
        for (size_t i = 0; i < in.units.size(); ++i)
        {
            StuckEnemyTracker* t = mine[i];
            if (!t)
                continue;
            StuckUnitInput const& u = in.units[i];
            StuckEnemyFacts f;
            f.fightWatched = true;
            f.partyInFight = true;
            f.msSinceKill = in.msSinceKill;
            f.othersActive = others[i];
            f.msNoDamage = StuckNoDamageMs(*t, now);
            f.msUnreachable = StuckUnreachableFor(*t, now);
            f.partyClosing = StuckPartyClosing(*t, now);
            f.required = t->required;
            f.sample = u.sample;
            f.sample.partyAttacking = t->excuse == StuckExcuse::PartyAttacking;

            StuckLadderFacts lf;
            lf.verdict = EvaluateStuckEnemy(f);
            lf.rung = t->rung;
            lf.attempts = t->attempts;
            lf.msInRung = now - t->rungTs;
            lf.required = t->required;
            lf.actOnStep = t->stepLatched && t->latchedStep == in.stepIndex;
            lf.victimIsRealPlayer = u.victimIsRealPlayer;
            lf.budgetLeft = u.restores < kStuckMaxRestores;
            lf.damageImmune = u.sample.unreachable || f.msUnreachable > 0;
            lf.damagedSinceRung = int32_t(t->damageTs - t->rungTs) > 0 && t->excuse == StuckExcuse::None;
            StuckAction action = DecideStuckLadder(lf);
            if (action == StuckAction::Retarget && skullTaken)
                action = StuckAction::None;  // one unit at a time: the next pass gives it its turn

            StuckDecision d;
            d.id = u.id;
            d.action = action;
            d.msNoDamage = f.msNoDamage;
            d.msUnreachable = f.msUnreachable;
            d.othersActive = f.othersActive;
            d.required = t->required;
            switch (action)
            {
                case StuckAction::None:
                    break;
                case StuckAction::Detect:
                    t->rung = StuckRung::Detected;
                    t->rungTs = now;
                    d.snapshot = t->reports < kStuckMaxReports;
                    if (d.snapshot)
                        ++t->reports;
                    break;
                case StuckAction::Retarget:
                    skullTaken = true;
                    ++t->attempts;
                    t->rung = StuckRung::Retarget;
                    t->rungTs = now;
                    d.attempt = t->attempts;
                    break;
                case StuckAction::Quarantine:
                    gone.push_back(u.id);
                    break;
                case StuckAction::FailObjective:
                    t->rung = StuckRung::Failed;
                    t->rungTs = now;
                    break;
                case StuckAction::Clear:
                    d.why = t->rung == StuckRung::Failed ? "rearmed"
                            : t->excuse != StuckExcuse::None ? "excused"
                            : f.othersActive > 0 || in.msSinceKill < kStuckLoneMs ? "fight_changed"
                            : lf.damagedSinceRung ? "damage"
                                                  : "gone";
                    t->rung = StuckRung::None;
                    t->rungTs = now;
                    t->attempts = 0;
                    break;
            }
            if (action != StuckAction::None)
                out.push_back(d);
        }
        if (!gone.empty())
            trackers.erase(std::remove_if(trackers.begin(), trackers.end(),
                                          [&gone](StuckEnemyTracker const& t) {
                                              return std::find(gone.begin(), gone.end(), t.id) != gone.end();
                                          }),
                           trackers.end());
        return out;
    }

    // A unit left out of the module's combat rule, where it was left and how long ago.
    struct StuckIgnoreEntry
    {
        uint64_t id = 0;
        bool active = false;
        uint32_t sinceTs = 0;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        uint8_t restores = 0;
        uint32_t unreachableSeenTs = 0;  // last pass it could not path to its target
        uint64_t lastHealth = 0;         // the lowest health it has had since it was left
        uint64_t victimId = 0;           // whom it fought when it was left
        uint64_t victimHealth = 0;       // and how much health that one had
    };

    inline StuckIgnoreEntry* FindStuckIgnore(std::vector<StuckIgnoreEntry>& v, uint64_t id)
    {
        for (StuckIgnoreEntry& e : v)
            if (e.id == id)
                return &e;
        return nullptr;
    }
    inline bool StuckIgnored(std::vector<StuckIgnoreEntry> const& v, uint64_t id)
    {
        for (StuckIgnoreEntry const& e : v)
            if (e.id == id)
                return e.active;
        return false;
    }

    // The flag that says a creature cannot path to its target drops for a tick whenever the core
    // retries; it counts as set while it was seen within kStuckUnreachableGapMs.
    inline bool StuckIgnoreUnreachable(StuckIgnoreEntry const& e, uint32_t now)
    {
        return e.unreachableSeenTs && now - e.unreachableSeenTs <= kStuckUnreachableGapMs;
    }

    struct StuckIgnoreFacts
    {
        uint32_t msIgnored = 0;
        bool damageImmune = false;       // cannot path to its target: it hurts nobody and nobody hurts it
        float movedYd = 0.0f;            // from where it was left
        bool victimIsParty = false;      // it fights a member of the party again
        bool unitDamaged = false;        // it lost health since it was left
        bool victimHarmed = false;       // the one it fought when it was left lost health or died
    };

    enum class StuckRestore : uint8_t { None, Damaged, Harmed, Victim, Moved, Time };

    inline char const* ToString(StuckRestore r)
    {
        switch (r)
        {
            case StuckRestore::None:    return "";
            case StuckRestore::Damaged: return "damaged";
            case StuckRestore::Harmed:  return "harmed";
            case StuckRestore::Victim:  return "victim";
            case StuckRestore::Moved:   return "moved";
            case StuckRestore::Time:    return "time";
        }
        return "";
    }

    // Whether a unit left out comes back into the combat rule, and why: it hurt somebody or somebody hurt
    // it, it fights the party again once the party was released from it, it moves, or after a long while.
    // The party's own bots are taken out of its fight when it is left out, so a victim that reappears
    // is a unit that is after the party.
    inline StuckRestore DecideStuckRestore(StuckIgnoreFacts const& f)
    {
        if (f.unitDamaged)
            return StuckRestore::Damaged;
        if (f.victimHarmed)
            return StuckRestore::Harmed;
        if (f.victimIsParty && f.msIgnored >= kStuckRestoreGraceMs)
            return StuckRestore::Victim;
        if (!f.damageImmune && f.movedYd >= kStuckIgnoreChaseYd)
            return StuckRestore::Moved;
        if (f.msIgnored >= kStuckIgnoreMaxMs)
            return StuckRestore::Time;
        return StuckRestore::None;
    }

    // After a unit was left out: whether the party has walked on yet, and when to say it has not.
    constexpr uint32_t kStuckHeldReportMs = 60 * 1000;
    constexpr uint32_t kStuckWalkWatchMs = 10 * 60 * 1000;

    // Whether the brain's current state allows a fight to be opened (grind's opportunistic pulls
    // and the pull controller's own): only while working the route or already fighting - never
    // while waiting, recovering, after a wipe, done, or outside an active session.
    inline bool StateAllowsNewPull(LeadState s)
    {
        switch (s)
        {
            case LeadState::Travelling:
            case LeadState::PrePull:
            case LeadState::Pulling:
            case LeadState::BossPrep:
            case LeadState::Combat:
            case LeadState::BossCombat:
                return true;
            default:
                return false;
        }
    }

    // The hold gates the walk, and a fight is not a walk: the clock is not started or kept while the
    // leader is in a fight, so a member that lags during it does not hand the party to the regroup
    // recovery the moment the fight is over - the post-combat wait looks at it afresh.
    inline bool ApproachHoldCounts(LeadState s)
    {
        return s != LeadState::Combat && s != LeadState::BossCombat;
    }

    // ---- units that evade ----
    //
    // A creature the core's script sends into evade mode (a boss that evades when its pre-requisite
    // encounter is not done, a unit that cannot reach its target) is no target for a pull for as long
    // as it evades, and one that evaded right after the party engaged it is left out of the leader's
    // own pulls for a while: the leader pulls it again and again otherwise, the unit evades every time,
    // and the walk never gets on. A unit that beats a member of the party is never judged by this.
    constexpr uint32_t kEvadeLeftOutMs = 60000;          // how long a unit that evaded is left out of own pulls
    constexpr uint32_t kEvadeForgetMs = 10 * 60 * 1000;  // an evade older than this is forgotten
    constexpr std::size_t kEvadeBookMax = 32;
    constexpr uint32_t kEvadeNever = 0xFFFFFFFFu;         // no evade known

    enum class EvadeVerdict : uint8_t
    {
        Fine,     // nothing known against it
        Evading,  // in evade mode now
        LeftOut,  // evaded within kEvadeLeftOutMs
    };

    struct EvadeFacts
    {
        bool evading = false;       // the unit is in evade mode now
        bool attacksParty = false;  // its victim is the leader or a player of its group
        uint32_t msSinceEvade = kEvadeNever;  // since the unit last went into evade mode
    };

    inline EvadeVerdict JudgeEvade(EvadeFacts const& f)
    {
        if (f.attacksParty)
            return EvadeVerdict::Fine;
        if (f.evading)
            return EvadeVerdict::Evading;
        return f.msSinceEvade < kEvadeLeftOutMs ? EvadeVerdict::LeftOut : EvadeVerdict::Fine;
    }

    // The first candidate, in order of preference, that is not evading now (-1: every one evades, the
    // pull waits). A unit that evaded a while ago stays a target here: the route may need it.
    inline int FirstNotEvading(std::vector<EvadeVerdict> const& verdicts)
    {
        for (std::size_t i = 0; i < verdicts.size(); ++i)
            if (verdicts[i] != EvadeVerdict::Evading)
                return int(i);
        return -1;
    }

    // The session's memory of the units that evaded: when the last time was, how often, and the fight
    // the evade was last reported for (an evade is reported once per unit and fight).
    struct EvadeEntry
    {
        uint64_t id = 0;
        uint32_t ts = 0;
        uint32_t count = 0;
        uint32_t reportedFight = 0xFFFFFFFFu;
    };

    // Returns whether this evade is to be reported (the first of the unit in this fight).
    inline bool NoteEvade(std::vector<EvadeEntry>& book, uint64_t id, uint32_t now, uint32_t fightId)
    {
        book.erase(std::remove_if(book.begin(), book.end(),
                                  [&](EvadeEntry const& e) { return e.id != id && now - e.ts >= kEvadeForgetMs; }),
                   book.end());
        auto it = std::find_if(book.begin(), book.end(), [&](EvadeEntry const& e) { return e.id == id; });
        if (it == book.end())
        {
            if (book.size() >= kEvadeBookMax)
                book.erase(book.begin());  // the oldest
            book.push_back(EvadeEntry());
            it = book.end() - 1;
            it->id = id;
        }
        it->ts = now;
        ++it->count;
        bool const report = it->reportedFight != fightId;
        it->reportedFight = fightId;
        return report;
    }

    inline uint32_t MsSinceEvade(std::vector<EvadeEntry> const& book, uint64_t id, uint32_t now)
    {
        for (EvadeEntry const& e : book)
            if (e.id == id)
                return now - e.ts;
        return kEvadeNever;
    }

    inline uint32_t EvadeCount(std::vector<EvadeEntry> const& book, uint64_t id)
    {
        for (EvadeEntry const& e : book)
            if (e.id == id)
                return e.count;
        return 0;
    }

    // The core's evade reasons (CreatureAI::EvadeReason) as written in the event.
    inline char const* EvadeReasonName(uint8_t reason)
    {
        switch (reason)
        {
            case 0: return "no_hostiles";
            case 1: return "boundary";
            case 2: return "sequence_break";
            case 3: return "no_path";
            default: return "other";
        }
    }

    // The leader's own pulls: the grind strategy's "attack anything" walks the leader to a hostile
    // creature it sees - chosen by its distance to the nearest member of the party, so it can stand a
    // hundred yards from the leader - and opens a fight there. On a ship or across a cove that is a
    // detour off the route (and a path from there that may not lead back), and beside a talk NPC whose
    // event runs on the instance's own clock it is a tour of the area's stragglers while the clock
    // runs out. Such a pull is gated by the target's distance from the leader: it is taken only within
    // the pull range, and not while the step is a talk step whose NPC stands within kTalkNpcHoldYd -
    // the party waits for the NPC there. A creature that already attacks the party is no pull: the
    // tank engages it wherever it is, the gate never holds that. The route's own packs are pulled by
    // the pull controller.
    //
    // While the current step names a stand spot (`stand=` in the note) the leader pulls nothing by
    // itself either: the fight of that step is opened from the spot, by the pull controller's pull,
    // and a creature the leader picks on the way (Novos from 6-10 yd instead of from the spot 27 yd
    // away) opens it from where the leader happens to stand - in the unit's field. This holds for
    // the whole step, at the spot and before it; a creature that attacks the party is still engaged.
    constexpr float kTalkNpcHoldYd = 45.0f;

    enum class OwnPull : uint8_t
    {
        Allowed,
        TooFar,   // the target is beyond the reach of an opportunistic pull
        TalkNpc,  // the party is at the NPC of a talk step
        Evading,  // the target is in evade mode right now
        LeftOut,  // the target went into evade mode right after the party engaged it, a short while ago
        StandSpot,  // the current step names a stand spot: its fight is opened from the spot, not by the leader's own pull
    };

    inline char const* ToString(OwnPull p)
    {
        switch (p)
        {
            case OwnPull::Allowed: return "allowed";
            case OwnPull::TooFar:  return "too_far";
            case OwnPull::TalkNpc: return "talk_npc";
            case OwnPull::Evading: return "evading";
            case OwnPull::LeftOut: return "evaded";
            case OwnPull::StandSpot: return "stand_spot";
        }
        return "unknown";
    }

    struct OwnPullFacts
    {
        float targetYd = -1.0f;      // the chosen target's distance from the leader, -1 = no target
        float reachYd = 0.0f;        // how far an opportunistic pull may reach (the pull range)
        bool talkNpcNear = false;    // the step is a talk step and its NPC is alive within kTalkNpcHoldYd
        bool standStep = false;      // the current step names a stand spot (ParseStandNote), reached or not
        bool attacksParty = false;   // the target's victim is the leader or a player of its group
        EvadeVerdict evade = EvadeVerdict::Fine;  // JudgeEvade of the target
    };

    inline OwnPull DecideOwnPull(OwnPullFacts const& f)
    {
        if (f.targetYd < 0.0f || f.attacksParty)
            return OwnPull::Allowed;
        if (f.evade == EvadeVerdict::Evading)
            return OwnPull::Evading;
        if (f.evade == EvadeVerdict::LeftOut)
            return OwnPull::LeftOut;
        if (f.talkNpcNear)
            return OwnPull::TalkNpc;
        if (f.standStep)
            return OwnPull::StandSpot;
        return f.targetYd > f.reachYd ? OwnPull::TooFar : OwnPull::Allowed;
    }

    enum class TransitionReason : uint8_t
    {
        SessionStart,
        LeadershipConfirmed,
        StopRequested,
        Paused,
        PartyNotReady,
        PartyReady,
        CombatStarted,
        CombatEnded,
        LeaderDied,
        LeaderRecovered,
        RouteComplete,
        PullPreparing,
        PullStarted,
        RecoveryNeeded,
        BossEngaged,
    };

    inline char const* ToString(TransitionReason r)
    {
        switch (r)
        {
            case TransitionReason::SessionStart:        return "session_start";
            case TransitionReason::LeadershipConfirmed: return "leadership_confirmed";
            case TransitionReason::StopRequested:       return "stop_requested";
            case TransitionReason::Paused:              return "paused";
            case TransitionReason::PartyNotReady:       return "party_not_ready";
            case TransitionReason::PartyReady:          return "party_ready";
            case TransitionReason::CombatStarted:       return "combat_started";
            case TransitionReason::CombatEnded:         return "combat_ended";
            case TransitionReason::LeaderDied:          return "leader_died";
            case TransitionReason::LeaderRecovered:     return "leader_recovered";
            case TransitionReason::RouteComplete:       return "route_complete";
            case TransitionReason::PullPreparing:       return "pull_preparing";
            case TransitionReason::PullStarted:         return "pull_started";
            case TransitionReason::RecoveryNeeded:      return "recovery_needed";
            case TransitionReason::BossEngaged:         return "boss_engaged";
        }
        return "unknown";
    }

    struct ActiveFacts
    {
        LeadState current = LeadState::WaitingReady;
        bool leaderAlive = true;
        bool paused = false;
        bool routeComplete = false;
        bool anyInCombat = false;  // leader or a living same-map member
        bool walkReady = false;    // EvaluateReadiness(..., Walk) == Ready
        bool preparingPull = false;  // pull controller holds the leader (PullHoldsLeader)
        bool pulling = false;        // pull controller: Initiating / Establishing
        uint32_t msInState = 0;
        uint32_t postCombatMinMs = 3000;  // shortest pause between two fights
        bool recovering = false;          // DungeonRecoveryController has an open problem
        bool bossPack = false;            // the current pack is a boss
        bool bossEngaged = false;         // ... and it is in the fight
    };

    struct Transition
    {
        LeadState next;
        TransitionReason reason;
    };

    // Next state for an active session. Returns `current` unchanged (with the reason that keeps
    // it there) when nothing changed - the caller only logs actual changes.
    inline Transition DecideActive(ActiveFacts const& f)
    {
        if (!f.leaderAlive)
            return {LeadState::WipeRecovery, TransitionReason::LeaderDied};
        if (f.current == LeadState::WipeRecovery)
            return {LeadState::WaitingReady, TransitionReason::LeaderRecovered};
        if (f.routeComplete)
            return {LeadState::Completing, TransitionReason::RouteComplete};
        if (f.anyInCombat)
        {
            // A boss fight stays a boss fight even if the boss is briefly not seen engaged.
            if (f.bossEngaged || f.current == LeadState::BossCombat)
                return {LeadState::BossCombat, TransitionReason::BossEngaged};
            return {LeadState::Combat, TransitionReason::CombatStarted};
        }
        if (f.current == LeadState::Combat || f.current == LeadState::BossCombat)
            return {LeadState::PostCombat, TransitionReason::CombatEnded};
        // The deliberate gate between two packs: always a pause, then a full readiness check.
        if (f.current == LeadState::PostCombat && f.msInState < f.postCombatMinMs)
            return {LeadState::PostCombat, TransitionReason::CombatEnded};
        if (f.paused)
            return {LeadState::WaitingReady, TransitionReason::Paused};
        if (f.pulling)  // attack already ordered
            return {f.bossPack ? LeadState::BossPrep : LeadState::Pulling, TransitionReason::PullStarted};
        if (f.recovering)
            return {LeadState::Recovery, TransitionReason::RecoveryNeeded};
        if (!f.walkReady)
            return {f.current == LeadState::PostCombat ? LeadState::PostCombat : LeadState::WaitingReady,
                    TransitionReason::PartyNotReady};
        if (f.preparingPull)
            return {f.bossPack ? LeadState::BossPrep : LeadState::PrePull, TransitionReason::PullPreparing};
        return {LeadState::Travelling, TransitionReason::PartyReady};
    }

    // ---------------------------------------------------------------------------------------
    // A heroic party rests before the next pack
    // ---------------------------------------------------------------------------------------
    //
    // Between two fights the party waits only for members below PostCombatMinHealthPct (50 by
    // default), because a normal pack does not punish a party that starts it a little hurt. A heroic
    // pack hits hard from the first seconds, and a member who starts the fight below the healer's own
    // "almost full" mark dies in it far more often. In a heroic dungeon the pause after a fight is
    // therefore held, for a bounded time, while any member who can be healed stands below the rest
    // health (AiPlayerbot.DungeonLead.HeroicRestHealthPct, the healer treats a member below
    // Playerbots.AlmostFullHealth as one to heal, so the wait is one that ends by itself). A party
    // that does not come up to it within the bound goes on: this is a pause, never a recovery that
    // can end the run.

    // The lowest health of the members the pause waits for: alive, on the leader's map, not in a
    // fight and not a bot that is walking back from far away (its way back is judged by its distance
    // alone). 100 when there is none.
    inline float LowestRestHealthPct(PartyFacts const& f)
    {
        float lowest = 100.0f;
        for (PartyMemberFacts const& m : f.members)
            if (m.alive && m.online && m.sameMap && !m.inCombat && !m.returningFar && m.healthPct < lowest)
                lowest = m.healthPct;
        return lowest;
    }

    // A member below `restHealthPct` (0 = no rest asked for).
    inline bool NeedsRest(PartyFacts const& f, float restHealthPct)
    {
        return restHealthPct > 0.0f && LowestRestHealthPct(f) < restHealthPct;
    }

    // The shortest pause after a fight: `baseMs` as always, and in a heroic dungeon `restMaxMs` while
    // a member needs rest (the caller asks again each pass, so the pause ends the pass the party is
    // rested, and at `restMaxMs` at the latest, counted from the end of the fight).
    inline uint32_t PostCombatPauseMs(uint32_t baseMs, bool heroicMap, bool needsRest, uint32_t restMaxMs)
    {
        return heroicMap && needsRest && restMaxMs > baseMs ? restMaxMs : baseMs;
    }

    // Whether the party rests now: the session is in the pause after a fight, and that pause is the
    // longer one of a heroic party with a hurt member. The pull controller asks as well
    // (PullFacts::resting): it works on its own passes, and a pack in pull range of where the last
    // fight ended would otherwise be pulled in the middle of the rest.
    inline bool PartyRests(bool postCombat, uint32_t msInState, uint32_t baseMs, uint32_t pauseMs)
    {
        return postCombat && pauseMs > baseMs && msInState < pauseMs;
    }

    // Why a rest ended, for its record: a fight; the session went elsewhere (the leader died, a
    // pause, the route's end); nobody needs it any more; or the bound.
    inline char const* RestEndReason(LeadState next, bool paused, bool needsRest)
    {
        if (next == LeadState::Combat || next == LeadState::BossCombat)
            return "fight";
        if (paused || next == LeadState::WipeRecovery || next == LeadState::Completing)
            return "other";
        return needsRest ? "limit" : "rested";
    }

    // ---------------------------------------------------------------------------------------
    // A boss's cast frontal cone: members leave it for the cast
    // ---------------------------------------------------------------------------------------
    //
    // Utgarde Keep's Ingvar casts Smash (his second form Dark Smash) at a cone in front of him: a
    // 3.75 s cast, the damage is taken when it ends, and he is rooted and cannot turn meanwhile
    // (boss_ingvar_the_plunderer.cpp). The core picks a cast's targets when the cast ends
    // (Spell::SelectImplicitConeTargets), so a member who is out of the cone by then takes nothing;
    // a cone target sees the caster's own radius too: whoever stands within MIN_MELEE_REACH (2 yd)
    // of the caster is hit at any angle (WorldObjectSpellConeTargetCheck, IsWithinBoundaryRadius).
    // The zone below is that cone and that ring with a margin, because the angle of the core's own
    // table is narrower than where members died in the telemetry (the whole 60 degrees of its
    // `front` sector) and positions are read between two ticks.
    //
    // Which casts: the named spells below, on the maps they are cast on, and nothing else. The game
    // side asks for the map first and looks for a caster only on such a map, so a dungeon without
    // such a cast costs a comparison. The decisions are functions of the cast's geometry, the
    // member's position and state and the time left; the game side reads the cast from the creature
    // and moves the member (DungeonConeDodge).

    // AiPlayerbot.DungeonLead.ConeDodge
    constexpr uint32_t kConeDodgeOff = 0;    // nobody moves for a cast
    constexpr uint32_t kConeDodgeNamed = 1;  // the named spells below
    constexpr uint32_t kConeDodgeModeMax = kConeDodgeNamed;

    // The named casts: Smash and Dark Smash of Ingvar the Plunderer, normal and heroic, in Utgarde Keep.
    struct NamedCone
    {
        uint32_t spellId;
        uint32_t mapId;
    };
    constexpr NamedCone kNamedCones[] = {{42669, 574}, {59706, 574}, {42723, 574}, {59709, 574}};

    inline bool IsNamedConeSpell(uint32_t spellId)
    {
        for (NamedCone const& n : kNamedCones)
            if (n.spellId == spellId)
                return true;
        return false;
    }

    // Whether a named cast can happen on the map at all (the cheap question that comes first).
    inline bool ConeMapHasNamedCast(uint32_t mapId)
    {
        for (NamedCone const& n : kNamedCones)
            if (n.mapId == mapId)
                return true;
        return false;
    }

    inline bool ConeCastApplies(uint32_t mode, uint32_t mapId, uint32_t spellId)
    {
        if (mode == kConeDodgeOff)
            return false;
        for (NamedCone const& n : kNamedCones)
            if (n.spellId == spellId && n.mapId == mapId)
                return true;
        return false;
    }

    constexpr uint32_t kConeMinLeftMs = 400;   // less than this is left of the cast: walking cannot help

    // The cone's full angle the core uses for a cone target (Spell::SelectImplicitConeTargets): the
    // spell_cone table's row when there is one (`tableDegrees` > 0), else the target type's own.
    inline float ConeDegreesFor(uint32_t targetType, int tableDegrees)
    {
        if (tableDegrees != 0)
            return float(tableDegrees < 0 ? -tableDegrees : tableDegrees);
        switch (targetType)
        {
            case 24:  return 24.0f;   // TARGET_UNIT_CONE_ENEMY_24
            case 54:  return 54.0f;   // TARGET_UNIT_CONE_ENEMY_54
            case 104: return 104.0f;  // TARGET_UNIT_CONE_ENEMY_104
            default:  return 60.0f;
        }
    }

    constexpr float kConeLeewayYd = 3.0f;      // margin around the spell's radius
    constexpr float kConeRingYd = 3.0f;        // a target within 2 yd of the caster is hit at any angle; 1 yd of margin
    constexpr float kConeMarginDeg = 30.0f;    // added to the half angle
    constexpr float kConeMinHalfDeg = 60.0f;   // the telemetry's `front` sector
    constexpr float kConeSideStepDeg = 15.0f;  // beyond the zone's edge, where a member waits out the cast
    constexpr float kConeMinStandYd = 4.0f;    // from the caster: outside the ring, inside melee range of a large boss
    constexpr float kConeHoldNearYd = 8.0f;    // a member this much beyond the zone's radius still holds its place

    struct ConeZone
    {
        float x = 0.0f;
        float y = 0.0f;
        float facing = 0.0f;   // radians, the caster's orientation
        float radius = 0.0f;   // yards, the spell's radius with the leeway
        float halfDeg = 60.0f;
    };

    inline ConeZone MakeConeZone(float x, float y, float facing, float spellRadiusYd, float coneDeg)
    {
        ConeZone z;
        z.x = x;
        z.y = y;
        z.facing = facing;
        z.radius = spellRadiusYd + kConeLeewayYd;
        z.halfDeg = std::min(180.0f, std::max(coneDeg * 0.5f + kConeMarginDeg, kConeMinHalfDeg));
        return z;
    }

    // The angle in degrees from the caster's facing to the point (-180..180, positive to its left).
    inline float ConeAngleDeg(ConeZone const& z, float px, float py)
    {
        constexpr float kPi = 3.14159265358979f;
        float a = (std::atan2(py - z.y, px - z.x) - z.facing) * (180.0f / kPi);
        while (a > 180.0f)
            a -= 360.0f;
        while (a < -180.0f)
            a += 360.0f;
        return a;
    }

    inline float ConeDistance(ConeZone const& z, float px, float py)
    {
        return std::hypot(px - z.x, py - z.y);
    }

    inline bool InConeZone(ConeZone const& z, float px, float py)
    {
        float const d = ConeDistance(z, px, py);
        if (d < kConeRingYd)
            return true;
        if (d > z.radius)
            return false;
        return std::fabs(ConeAngleDeg(z, px, py)) <= z.halfDeg;
    }

    struct ConePoint
    {
        float x = 0.0f;
        float y = 0.0f;
    };

    // Where a member in the zone can wait out the cast, nearest first: at its own distance from the
    // caster (not inside the ring, not beyond the radius) on the left or right of the zone, then
    // farther around behind it. Every point is outside the zone; whether the way to it is open is the
    // game side's to say.
    inline std::vector<ConePoint> ConeDodgeCandidates(ConeZone const& z, float px, float py)
    {
        constexpr float kPi = 3.14159265358979f;
        float const own = ConeDistance(z, px, py);
        float const hi = std::max(kConeMinStandYd, z.radius);
        float const r = std::min(hi, std::max(kConeMinStandYd, own));
        float const edge = z.halfDeg + kConeSideStepDeg;
        std::vector<ConePoint> out;
        for (float step : {0.0f, 35.0f, 70.0f})
        {
            float const a = std::min(180.0f, edge + step);
            for (float sign : {1.0f, -1.0f})
            {
                float const rad = z.facing + sign * a * (kPi / 180.0f);
                ConePoint p;
                p.x = z.x + std::cos(rad) * r;
                p.y = z.y + std::sin(rad) * r;
                if (!InConeZone(z, p.x, p.y))
                    out.push_back(p);
                if (a >= 180.0f)
                    break;
            }
        }
        std::stable_sort(out.begin(), out.end(), [&](ConePoint const& a, ConePoint const& b) {
            float const da = (a.x - px) * (a.x - px) + (a.y - py) * (a.y - py);
            float const db = (b.x - px) * (b.x - px) + (b.y - py) * (b.y - py);
            return da < db;
        });
        return out;
    }

    enum class ConeStep : uint8_t
    {
        Nothing,  // not a cast the member has to do anything about
        Leave,    // in the zone and able to get out: move
        Hold,     // out of the zone: no other movement for the cast
    };

    // A member that was sent and is still in the zone, or that no open way out was found for, is
    // given up: from then on the dodge neither moves it nor holds it (it is the class AI's again). A
    // member still walking after its last order (slowed, or with a long way) is not.
    constexpr uint8_t kConeMaxMoves = 3;       // walk orders per member and cast
    constexpr uint32_t kConeMoveRepeatMs = 600;  // a walk order is repeated no sooner than this
    constexpr uint8_t kConeMaxSearches = 2;    // searches for an open spot that found none

    inline bool ConeGivenUp(uint8_t moves, uint32_t msSinceMove, uint8_t failedSearches, bool moving)
    {
        return failedSearches >= kConeMaxSearches || (moves >= kConeMaxMoves && msSinceMove >= kConeMoveRepeatMs && !moving);
    }

    struct ConeFacts
    {
        bool applies = false;   // ConeCastApplies
        bool alive = false;
        bool canMove = false;   // free to walk: not rooted, stunned, feared, charmed, in a vehicle, jumping, charging
        bool inZone = false;
        bool givenUp = false;   // ConeGivenUp
        float distToCaster = 0.0f;
        float radius = 0.0f;    // ConeZone::radius
        uint32_t leftMs = 0;    // of the cast
    };

    inline ConeStep DecideConeStep(ConeFacts const& f)
    {
        if (!f.applies || !f.alive || f.leftMs == 0)
            return ConeStep::Nothing;
        if (!f.inZone)
            return f.distToCaster <= f.radius + kConeHoldNearYd ? ConeStep::Hold : ConeStep::Nothing;
        if (!f.canMove || f.givenUp || f.leftMs < kConeMinLeftMs)
            return ConeStep::Nothing;
        return ConeStep::Leave;
    }

    // What the member's own tick does when the step is to leave: a channel is ended first (the walk
    // order of a channelling caster is held up by the channel and would count as sent), a cast that
    // is still being prepared never reaches the tick (the engine waits for it), see
    // ConeInterruptsAtPrepare.
    enum class ConeAct : uint8_t
    {
        None,
        Walk,
        InterruptAndWalk,
    };

    inline ConeAct DecideConeAct(ConeFacts const& f, bool channelling)
    {
        if (DecideConeStep(f) != ConeStep::Leave)
            return ConeAct::None;
        return channelling ? ConeAct::InterruptAndWalk : ConeAct::Walk;
    }

    // At the moment the boss starts its cast: a member in the zone, able to walk, that is in the
    // middle of a cast or a channel has it stopped, so that its next tick reaches the engine.
    inline bool ConeInterruptsAtPrepare(ConeFacts const& f, bool casting)
    {
        return casting && DecideConeStep(f) == ConeStep::Leave;
    }

    // Actions the engine may pick for a member that the dodge keeps from it, by what they are: the
    // upstream dodge for this boss, any movement, a jump or charge to the target, a spell with a cast time.
    struct ConeActionKind
    {
        bool upstreamDodge = false;
        bool movement = false;
        bool gapCloser = false;
        bool timedCast = false;
    };

    // Names of the actions of mod-playerbots that close the distance to the target in a jump or charge (a
    // melee member holding outside the ring would be put back at the boss).
    inline bool IsGapCloserAction(std::string const& name)
    {
        return name == "charge" || name == "intercept" || name == "feral charge" || name == "feral charge - bear" ||
               name == "feral charge - cat" || name == "demon charge" || name == "shadowstep" || name == "killing spree" ||
               name == "heroic leap";
    }

    // mod-playerbots' own Utgarde Keep tank dodge, which ends 2 yd behind the boss, on the ring's edge.
    inline bool IsUpstreamConeDodge(std::string const& name)
    {
        return name == "ingvar dodge smash" || name == "ingvar smash return";
    }

    // Whether the multiplier keeps an action from a member (value 0). Nothing is kept from a member the
    // dodge has given up, and nothing at all when the cast is no concern of the dodge's.
    inline bool ConeBlocksAction(ConeFacts const& f, ConeActionKind const& k, bool moving)
    {
        if (!f.applies || (f.givenUp && f.inZone))
            return false;
        if (k.upstreamDodge)
            return true;
        ConeStep const step = DecideConeStep(f);
        if (step == ConeStep::Nothing)
            return false;
        if (k.movement || k.gapCloser)
            return true;
        return k.timedCast && (step == ConeStep::Leave || moving);
    }

    // How a member stood to a cast, for its record, judged when the cast ends from where it was
    // first seen and where it was last seen: `clear` (not in the zone at either sight), `entered`
    // (out of it at the first sight, in it at the last), `out` (in it when the cast began, out of it
    // at the end), `in_zone` (still in it at the end after a walk was ordered), `no_spot` (in it, and
    // no walk was ordered: no free way out, too little time, or not able to walk), `died` (not alive
    // at the end).
    inline char const* ConeOutcome(bool inZoneAtStart, bool inZoneAtEnd, bool alive, bool tried)
    {
        if (!alive)
            return "died";
        if (!inZoneAtStart)
            return inZoneAtEnd ? "entered" : "clear";
        if (!inZoneAtEnd)
            return "out";
        return tried ? "in_zone" : "no_spot";
    }

    // ---------------------------------------------------------------------------------------
    // Route end
    // ---------------------------------------------------------------------------------------
    //
    // The route walk ends the route when no step is left (every one done or passed over). It only
    // runs while the party is ready to walk, so a member that is dead or on its way back held the
    // end for as long as that lasted - for ever when the way back kept failing. The guard pass asks
    // as well: the route ends once its last mandatory step is done, the party is not in a fight and
    // the leader is up, and
    //  - nothing else is left to do, and no bot is on its way back (RunBackAny): at once;
    //  - nothing else is left, a bot is still on its way back: when kRouteEndMemberWaitMs have
    //    passed since the last mandatory step was done (the dead are given their run back first);
    //  - optional steps are left to walk (a rare, an event): when the party has been held from
    //    walking them (waiting, in a recovery, between two fights) for kRouteEndHeldMaxMs in all, the
    //    time spent in fights and walking not counted. The steps left are skipped, as optional steps.
    constexpr uint32_t kRouteEndMemberWaitMs = 180000;
    constexpr uint32_t kRouteEndHeldMaxMs = 600000;
    // A pass that finds the party held adds at most this much (a stalled guard pass adds no more).
    constexpr uint32_t kRouteEndHeldPassMaxMs = 5000;

    enum class RouteEndWhy : uint8_t
    {
        None,         // not yet
        Clear,        // nothing left to do, nobody on the way back
        MemberBound,  // nothing left to do; the wait for the bots on their way back is over
        HeldBound,    // optional steps left, held from walking them for too long
    };

    inline char const* ToString(RouteEndWhy w)
    {
        switch (w)
        {
            case RouteEndWhy::None:        return "none";
            case RouteEndWhy::Clear:       return "clear";
            case RouteEndWhy::MemberBound: return "member_bound";
            case RouteEndWhy::HeldBound:   return "held_bound";
        }
        return "?";
    }

    struct RouteEndFacts
    {
        bool mandatoryLeft = true;     // a mandatory step is not done yet
        bool optionalLeft = false;     // a walkable optional step is not done yet
        bool leaderAlive = true;
        bool leaderLeading = true;     // the leader has the session's lead and the route is not paused
        bool anyInCombat = false;
        bool membersBack = false;      // a bot is dead or walking back to the party (still held for)
        uint32_t msSinceMandatoryDone = 0;
        uint32_t msHeld = 0;           // held from walking, summed (see kRouteEndHeldMaxMs)
    };

    inline RouteEndWhy DecideRouteEnd(RouteEndFacts const& f)
    {
        if (f.mandatoryLeft || !f.leaderAlive || !f.leaderLeading || f.anyInCombat)
            return RouteEndWhy::None;
        if (f.optionalLeft)
            return f.msHeld >= kRouteEndHeldMaxMs ? RouteEndWhy::HeldBound : RouteEndWhy::None;
        if (!f.membersBack)
            return RouteEndWhy::Clear;
        return f.msSinceMandatoryDone >= kRouteEndMemberWaitMs ? RouteEndWhy::MemberBound : RouteEndWhy::None;
    }

    // The states in which the party is held from walking on (and not fighting): the time the
    // route-end bound counts.
    inline bool RouteEndHeldState(LeadState s)
    {
        return s == LeadState::WaitingReady || s == LeadState::PostCombat || s == LeadState::Recovery;
    }

    // What is left of the route from the current step on: one entry per step, `passed` as the route
    // walk passes a step without walking it. A mandatory step not passed keeps the route going; of the
    // optional ones only those with content count (a path anchor is navigation, nothing to skip or
    // to name).
    struct RouteStepFacts
    {
        bool passed = false;
        bool mandatory = false;
        bool pathAnchor = false;
    };

    struct RouteTail
    {
        bool mandatoryLeft = false;
        std::vector<size_t> optional;  // indexes of the optional steps with content still to walk
    };

    inline RouteTail ClassifyRouteTail(std::vector<RouteStepFacts> const& steps, size_t from)
    {
        RouteTail t;
        for (size_t i = from; i < steps.size(); ++i)
        {
            RouteStepFacts const& s = steps[i];
            if (s.passed)
                continue;
            if (s.mandatory)
                t.mandatoryLeft = true;
            else if (!s.pathAnchor)
                t.optional.push_back(i);
        }
        return t;
    }

    // The clocks of the route end: since when no mandatory step is left (0 = one is), the time the
    // party was held from walking since then, and the last pass. A mandatory step left (a wipe's
    // checkpoint put one back) starts them over; a pass adds at most kRouteEndHeldPassMaxMs, and only
    // in a held state, so a long gap between two passes is not ten minutes of waiting.
    struct RouteEndClock
    {
        uint32_t since = 0;
        uint32_t heldMs = 0;
        uint32_t passTs = 0;
    };

    inline void ObserveRouteEnd(RouteEndClock& c, bool mandatoryLeft, bool heldState, uint32_t now)
    {
        if (mandatoryLeft)
        {
            c = RouteEndClock();
            return;
        }
        if (!c.since)
        {
            c.since = now ? now : 1;
            c.passTs = now;
        }
        uint32_t const passMs = std::min(uint32_t(now - c.passTs), kRouteEndHeldPassMaxMs);
        c.passTs = now;
        if (heldState)
            c.heldMs += passMs;
    }

    // A bot is dead or on its way back, or the real player is missing: the end waits (a bounded time)
    // for them. `runBackActive` alone is not enough: it is empty with the run back off and for a bot
    // given up on, which is still dead.
    inline bool RouteEndMembersBack(bool runBackActive, bool anyMemberDead, bool playerMissing)
    {
        return runBackActive || anyMemberDead || playerMissing;
    }

    // ---------------------------------------------------------------------------------------
    // Pack state (the enemy group a Pull/Boss/Interaction route node is about)
    // ---------------------------------------------------------------------------------------
    //
    // A pack is identified by static data only (expected creature entries near the node's
    // position); runtime GUIDs are observed each tick, never stored as the definition. Route
    // progress depends on the pack becoming Cleared (or explicitly Skipped), never on the tank
    // merely reaching the coordinate.

    enum class PackState : uint8_t
    {
        Unknown,    // nothing seen yet (not in range, or nothing spawned)
        Available,  // alive, not fighting
        Engaged,    // alive and in combat
        Cleared,    // seen dead (or remembered killed in this instance)
        Skipped,    // given up on (stuck / not progressing) - terminal
    };

    inline char const* ToString(PackState s)
    {
        switch (s)
        {
            case PackState::Unknown:   return "unknown";
            case PackState::Available: return "available";
            case PackState::Engaged:   return "engaged";
            case PackState::Cleared:   return "cleared";
            case PackState::Skipped:   return "skipped";
        }
        return "unknown";
    }

    struct PackObservation
    {
        uint32_t found = 0;            // matching creatures near the pack position, dead or alive
        uint32_t alive = 0;
        uint32_t engaged = 0;          // alive and in combat
        bool rememberedKilled = false; // instance kill memory says this pack is done
    };

    // Which live units make up the pack. Geometry alone merges neighbouring groups in dense rooms,
    // so membership combines:
    //  - static identity: the expected entry, and the *spawn* position near the pack's spot (the
    //    static spawn data - a unit's home position moves with patrols, formations and fights) -
    //    plus the nearest such unit as the lead (a patrol away from its spawn is still the pack);
    //  - runtime identity: once the pack is engaged its members are locked, and any unit attacking
    //    the party joins as an engaged add.
    // An expected-entry unit spawned elsewhere and not fighting the party is rejected.
    struct PackUnitFacts
    {
        uint64_t id = 0;
        bool expectedEntry = false;
        bool alive = false;
        bool inCombat = false;
        bool attackingParty = false;
        float distToPack = 0.0f;      // current position to the pack's configured spot
        float spawnDistToPack = 0.0f; // static spawn position to the pack's configured spot
    };

    // `observation` describes the pack itself (its core members) - adds are counted separately:
    // fighting a boss's trash must not look like fighting the boss (see the pull controller's
    // reset count). Combat with adds already holds the route through the brain's Combat state.
    struct PackResolution
    {
        std::vector<uint64_t> core;     // the pack itself - what gets locked once engaged
        std::vector<uint64_t> adds;     // other units attacking the party during this fight
        uint64_t lead = 0;              // nearest live core member (pull target / destination)
        uint32_t rejected = 0;          // expected-entry units judged not part of this pack
        uint32_t farRejected = 0;       // ... of which living units kept out only for being too far (below)
        float farRejectedYd = 0.0f;     // the nearest of those, from the row's position
        PackObservation observation;
    };

    // A row is one creature entry at one position, and its pack is the nearest unit of that entry
    // plus the units spawned within the member radius of the row. When the row's own group is
    // already dead - killed in passing, as an add of an earlier fight - the nearest living unit of
    // the entry can be a different group far off the track, and taking it for the row sends the
    // leader to pull that group. A trash row is satisfied by its own group: once that is known to
    // be dead, a living unit counts only if it plausibly belongs to the row - its spawn point or
    // where it stands within kPackLeadRadius of the row's position. Boss rows keep the nearest unit
    // of the entry, whatever its distance (a boss moves, patrols, has several spawn points).
    constexpr float kNoLeadLimit = 1.0e9f;
    constexpr float kPackLeadRadius = 30.0f;

    // A spawn within the member radius can stand under the row's spot (a goblin of the foundry floor under the ramp its
    // entry is also pulled on): more than kOtherLevelYd above or below it and steeper than 45 degrees is another floor, and
    // the unit is no part of the row's group.
    constexpr float kOtherLevelYd = 8.0f;
    inline bool SpawnOnOtherLevel(float horizontalYd, float heightDiff)
    {
        float const dz = std::fabs(heightDiff);
        return dz > kOtherLevelYd && horizontalYd < dz;
    }

    // A creature that wanders on a deck or a gallery whose floor the navigation mesh does not close can drop through it and
    // go on below, straight under its home. The walk prefers the live position of a row's unit, so it led the party over the
    // edge after it, to a place no player climbs back from. An idle unit more than kOtherLevelYd straight above or below its
    // own home (the measure of SpawnOnOtherLevel) is not where its row can be fought: for an optional row it counts as gone,
    // like a corpse. Never a unit in a fight, one that walks a path of its own or one that flies, and never a boss row.
    inline bool UnitFellFromRow(bool optionalRow, bool bossRow, bool inCombat, bool walksPath, bool flies, float horizontalYd,
                                float heightDiff)
    {
        return optionalRow && !bossRow && !inCombat && !walksPath && !flies && SpawnOnOtherLevel(horizontalYd, heightDiff);
    }

    // The row's own group is dead: a corpse that spawned at the row, or a remembered kill there
    // (`rowKilled`, which outlives the corpse) shows it, and no unit of the entry that spawned at
    // the row is alive - the same rule as RememberedKillClears, so a group with a member still
    // alive (a patrol standing far off) is never written off on one corpse.
    inline bool OwnGroupDead(std::vector<PackUnitFacts> const& units, float memberRadius, bool rowKilled = false)
    {
        bool evidence = rowKilled;
        for (PackUnitFacts const& u : units)
        {
            if (!u.expectedEntry || u.spawnDistToPack > memberRadius)
                continue;
            if (u.alive)
                return false;
            evidence = true;
        }
        return evidence;
    }

    inline bool BelongsToRow(PackUnitFacts const& u, float leadRadius)
    {
        return u.spawnDistToPack <= leadRadius || u.distToPack <= leadRadius;
    }

    // `leadRadius` is kNoLeadLimit for a boss row; `rowKilled` is the instance kill memory for a
    // kill at the row's position (it outlives the corpse).
    inline PackResolution ResolvePack(std::vector<PackUnitFacts> const& units, std::vector<uint64_t> const& locked,
                                      float memberRadius, float leadRadius = kNoLeadLimit, bool rowKilled = false)
    {
        PackResolution r;
        bool const limitLead = leadRadius < kNoLeadLimit && locked.empty() && OwnGroupDead(units, memberRadius, rowKilled);
        auto isLocked = [&](uint64_t id)
        {
            for (uint64_t l : locked)
                if (l == id)
                    return true;
            return false;
        };

        // the lead: the nearest expected unit (alive preferred) - only relevant before the lock
        uint64_t nearest = 0;
        float nearestDist = 0.0f;
        bool nearestAlive = false;
        for (PackUnitFacts const& u : units)
        {
            if (!u.expectedEntry || (limitLead && !BelongsToRow(u, leadRadius)))
                continue;
            bool const better = !nearest || (u.alive && !nearestAlive) ||
                                (u.alive == nearestAlive && u.distToPack < nearestDist);
            if (better)
            {
                nearest = u.id;
                nearestDist = u.distToPack;
                nearestAlive = u.alive;
            }
        }

        float leadDist = 0.0f;
        for (PackUnitFacts const& u : units)
        {
            bool member = false;
            bool add = false;
            if (!locked.empty())
            {
                member = isLocked(u.id);
                add = !member && u.alive && u.attackingParty;
            }
            else if (u.expectedEntry)
                member = u.id == nearest || u.spawnDistToPack <= memberRadius || (u.alive && u.attackingParty);
            else
                add = u.alive && u.attackingParty;

            if (!member && !add)
            {
                if (u.expectedEntry)
                {
                    ++r.rejected;
                    if (limitLead && u.alive && !BelongsToRow(u, leadRadius))
                    {
                        float const yd = std::min(u.spawnDistToPack, u.distToPack);
                        r.farRejectedYd = r.farRejected ? std::min(r.farRejectedYd, yd) : yd;
                        ++r.farRejected;
                    }
                }
                continue;
            }
            if (add)
            {
                r.adds.push_back(u.id);
                continue;
            }
            r.core.push_back(u.id);
            ++r.observation.found;
            if (u.alive)
            {
                ++r.observation.alive;
                if (u.inCombat)
                    ++r.observation.engaged;
                if (u.expectedEntry && (!r.lead || u.distToPack < leadDist))
                {
                    r.lead = u.id;
                    leadDist = u.distToPack;
                }
            }
        }
        return r;
    }

    // A boss with several spawn points (one alive per instance): arrived at one where nothing of it
    // is seen, alive or dead, the walk moves on to the next point instead of waiting there.
    inline bool NextSpawnSpot(uint32_t foundAtSpot, size_t spotIndex, size_t spotCount)
    {
        return foundAtSpot == 0 && spotIndex + 1 < spotCount;
    }

    // The spawn point of a row the walk is on, for a row with several (`live[i]`: point i has a
    // living creature; `dist[i]`: straight distance from the leader to point i). The current point
    // is kept while it has a living creature, so two live points never take turns as the
    // destination; once it has none, the nearest live point is taken (the lowest index on a tie).
    // No live point at all: the current one stays (a current index out of range is returned as is).
    inline size_t ChooseSpawnSpot(size_t current, std::vector<bool> const& live, std::vector<float> const& dist)
    {
        if (current < live.size() && live[current])
            return current;
        size_t best = current;
        bool found = false;
        float bestDist = 0.f;
        for (size_t i = 0; i < live.size(); ++i)
        {
            if (!live[i])
                continue;
            float const d = i < dist.size() ? dist[i] : 0.f;
            if (!found || d < bestDist)
            {
                best = i;
                bestDist = d;
                found = true;
            }
        }
        return best;
    }

    // An optional named mob none of whose spawn points has a living creature in the instance is
    // skipped at once (the instance holds all its creatures from the start). A mandatory one is
    // never skipped this way; nor a mob whose spawn points are unknown.
    inline bool SkipAbsentOptional(bool optional, bool spawnPointsKnown, bool aliveInInstance)
    {
        return optional && spawnPointsKnown && !aliveInInstance;
    }

    inline PackState DecidePackState(PackState prev, PackObservation const& o)
    {
        if (prev == PackState::Cleared || prev == PackState::Skipped)
            return prev;  // terminal
        if (o.rememberedKilled)
            return PackState::Cleared;
        if (o.engaged > 0)
            return PackState::Engaged;
        if (o.alive > 0)
            return PackState::Available;
        if (o.found > 0)
            return PackState::Cleared;  // only corpses left
        // Nothing in range: an engaged pack may just have been pulled out of probe range.
        return prev == PackState::Engaged ? PackState::Engaged : PackState::Unknown;
    }

    // A route creature that died away from its spot (it ran for help into another fight, or joined
    // one as an add) leaves nothing at the spot once its corpse is gone, and the step would wait
    // for a target that no longer exists. A remembered kill of an expected-entry unit spawned at
    // the pack's spot settles it - only when nothing alive of the pack was seen, the pack is not
    // being fought, and the leader is close enough for the probe to have seen living members, so
    // a partly killed pack is never skipped.
    constexpr float kRememberedKillTrustRange = 100.0f;

    inline bool RememberedKillClears(bool killedAtSpot, bool packEngaged, uint32_t aliveSeen, float leaderDistToPack)
    {
        return killedAtSpot && !packEngaged && aliveSeen == 0 && leaderDistToPack <= kRememberedKillTrustRange;
    }

    // The members a pack is locked to when it engages are creature objects. A group whose leader respawns
    // its formation (a boss that resets, a call that brings a group back) comes back as new objects of the
    // same spawns, and the lock then names creatures that are gone: the new ones are no members, the pack
    // stays "engaged" with nothing to find at its spot, and the step waits for the stuck timeout. A lock none
    // of whose creatures is still in the world, with no fight under way, is stale and is let go - but not at
    // once: a respawn on the map's dynamic respawn is queued and runs on the map's next check (every 5 s), so for
    // a few seconds after a respawn there is no creature at all, and a pack let go then could be settled as
    // killed for good while it comes back. The lock has to be gone for kPackLockGoneMs in a row.
    // A corpse still in the world is a creature, so a pack that was killed is never let go this way.
    constexpr uint32_t kPackLockGoneMs = 10000;
    inline bool PackLockStale(size_t lockedCount, size_t lockedInWorld, bool partyFighting, uint32_t goneMs)
    {
        return lockedCount > 0 && lockedInWorld == 0 && !partyFighting && goneMs >= kPackLockGoneMs;
    }

    // ---------------------------------------------------------------------------------------
    // Boss state from the instance
    // ---------------------------------------------------------------------------------------
    //
    // None of the vanilla 5-man instance scripts defines boss states, so the only instance-wide
    // record of a finished boss is the completed-encounter mask: bit `encounterIndex` of a
    // DungeonEncounter row is set when its credit creature dies to a player. The mask is evidence
    // for "done" and nothing else - it says nothing about a boss being alive, in progress or absent -
    // and a living creature of the entry always outranks it.

    constexpr int kNoEncounterBit = -1;
    constexpr int kEncounterBits = 32;

    // What a route row's note says about its encounter: nothing (the bit is derived from the row's
    // own entry), `encounter=-` (no instance state for this row), or `encounter=<creditEntry>` (the
    // encounter whose credit creature is that entry, when it differs from the row's). A malformed
    // token disables the row: a doubtful mapping must never skip a boss.
    enum class EncounterNoteKind : uint8_t
    {
        Derive,
        Disabled,
        Entry,
    };

    struct EncounterNote
    {
        EncounterNoteKind kind = EncounterNoteKind::Derive;
        uint32_t entry = 0;
    };

    inline EncounterNote ParseEncounterNote(std::string_view note)
    {
        EncounterNote out;
        std::string_view const key = "encounter=";
        size_t const at = note.find(key);
        if (at == std::string_view::npos)
            return out;
        size_t i = at + key.size();
        if (i < note.size() && note[i] == '-')
        {
            out.kind = EncounterNoteKind::Disabled;
            return out;
        }
        uint64_t value = 0;
        size_t digits = 0;
        for (; i < note.size() && note[i] >= '0' && note[i] <= '9' && digits < 10; ++i, ++digits)
            value = value * 10 + uint64_t(note[i] - '0');
        // the number ends the token: the end of the note, a space or one of ";,)"
        bool const ended = i >= note.size() || note[i] == ' ' || note[i] == ';' || note[i] == ',' || note[i] == ')';
        if (!digits || value == 0 || value > 0xFFFFFFFFull || !ended)
        {
            out.kind = EncounterNoteKind::Disabled;
            return out;
        }
        out.kind = EncounterNoteKind::Entry;
        out.entry = uint32_t(value);
        return out;
    }

    // ---------------------------------------------------------------------------------------
    // A row for one faction: `team=alliance` / `team=horde`
    // ---------------------------------------------------------------------------------------
    //
    // Some instance scripts turn a spawn into another creature for one faction (The Nexus: the
    // Commander of the first hall is Commander Stoutbeard for a Horde party and Commander Kolurg for
    // an Alliance one), so the row of the other faction's unit has nothing to find, ever. A row whose
    // note carries `team=alliance` or `team=horde` is for a party of that faction only; for the other
    // it is passed at once, without a walk or a wait. The party's faction is the instance's
    // (InstanceScript::GetTeamIdInInstance: the team of the player who created the instance, replaced by the team of the
    // connected group leader when there is one, MapInstanced.cpp), the one the scripts decide by.
    // Any other value, or a token that does not end the way tokens do, is no token: the row is walked
    // as any row.
    enum class TeamNoteKind : uint8_t
    {
        None,       // no team= token
        Alliance,
        Horde,
        Malformed,  // a team= token with another value: ignored
    };

    inline TeamNoteKind ParseTeamNote(std::string_view note)
    {
        std::string_view const key = "team=";
        auto const word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        for (size_t i = note.find(key); i != std::string_view::npos; i = note.find(key, i + 1))
        {
            if (i != 0 && word(note[i - 1]))
                continue;
            size_t j = i + key.size();
            size_t const start = j;
            while (j < note.size() && note[j] >= 'a' && note[j] <= 'z')
                ++j;
            std::string_view const value = note.substr(start, j - start);
            // the value ends the token: the end of the note, a space or one of ";,)"
            bool const ended = j >= note.size() || note[j] == ' ' || note[j] == ';' || note[j] == ',' || note[j] == ')';
            if (!ended)
                return TeamNoteKind::Malformed;
            if (value == "alliance")
                return TeamNoteKind::Alliance;
            if (value == "horde")
                return TeamNoteKind::Horde;
            return TeamNoteKind::Malformed;
        }
        return TeamNoteKind::None;
    }

    // The row is for the other faction than the party's.
    inline bool RowAbsentForTeam(TeamNoteKind row, bool partyIsAlliance)
    {
        return (row == TeamNoteKind::Alliance && !partyIsAlliance) || (row == TeamNoteKind::Horde && partyIsAlliance);
    }

    // The credit entry a boss row is looked up by: its own, the note's, or none.
    inline uint32_t EncounterCreditEntry(EncounterNote const& note, uint32_t rowEntry)
    {
        switch (note.kind)
        {
            case EncounterNoteKind::Derive:   return rowEntry;
            case EncounterNoteKind::Entry:    return note.entry;
            case EncounterNoteKind::Disabled: return 0;
        }
        return 0;
    }

    inline bool EncounterDone(uint32_t completedMask, int bit)
    {
        return bit >= 0 && bit < kEncounterBits && ((completedMask >> unsigned(bit)) & 1u) != 0;
    }

    enum class BossStateVerdict : uint8_t
    {
        Unmapped,  // the row has no encounter: the instance says nothing about it
        NotDone,   // the encounter is not credited (the boss may be alive, absent or in progress)
        Done,      // credited, and nothing of the entry is alive
        Conflict,  // credited, yet a creature of the entry is alive
    };

    inline char const* ToString(BossStateVerdict v)
    {
        switch (v)
        {
            case BossStateVerdict::Unmapped:  return "unmapped";
            case BossStateVerdict::NotDone:   return "not_done";
            case BossStateVerdict::Done:      return "done";
            case BossStateVerdict::Conflict:  return "conflict";
        }
        return "unmapped";
    }

    struct BossStateFacts
    {
        int encounterBit = kNoEncounterBit;
        uint32_t completedMask = 0;
        uint32_t aliveSeen = 0;      // living units of the entry the pack observation found
        bool aliveInMap = false;     // a living creature at one of the entry's static spawns
    };

    inline BossStateVerdict DecideBossState(BossStateFacts const& f)
    {
        if (f.encounterBit < 0 || f.encounterBit >= kEncounterBits)
            return BossStateVerdict::Unmapped;
        if (!EncounterDone(f.completedMask, f.encounterBit))
            return BossStateVerdict::NotDone;
        return f.aliveSeen > 0 || f.aliveInMap ? BossStateVerdict::Conflict : BossStateVerdict::Done;
    }

    // Only a Done verdict settles a step; Conflict leaves it to the fight.
    inline bool BossStateClears(BossStateVerdict v) { return v == BossStateVerdict::Done; }

    // A conflict also takes back a kill the memory holds: a boss that is alive again (a respawn after
    // its credit) is fought, so a living boss is never skipped, also after the mask was read.
    inline bool BossStateUnmarks(BossStateVerdict v) { return v == BossStateVerdict::Conflict; }

    // The mask is read where no fight is running: a kill that the fight evidence is about to
    // record (its own `boss_killed`) is not pre-empted, and a step is never settled under a fight.
    inline bool BossStateSyncAllowed(bool fightOpen, bool inCombat) { return !fightOpen && !inCombat; }

    // A row's verdict is written to the telemetry when it changes (`told` holds the last verdict
    // written plus one, 0 = nothing written yet).
    inline bool BossStateChanged(uint8_t told, BossStateVerdict now) { return told != uint8_t(uint8_t(now) + 1); }
    inline uint8_t BossStateTold(BossStateVerdict v) { return uint8_t(uint8_t(v) + 1); }

    // ---------------------------------------------------------------------------------------
    // Combat anchor and leash
    // ---------------------------------------------------------------------------------------
    //
    // When a fight starts the leader's position becomes the combat anchor. The tank holds there
    // and lets the fight come to it: it leaves the anchor only to pick up a mob that is beating a
    // party member (a caster that stays out of reach, an add that went for a healer), and then only
    // within the pickup radius of the anchor, which keeps it out of the next group - or, farther
    // out but within a hard cap, when its victim is another member within the leash radius of the
    // tank itself (a healer next to the tank is worth the few steps). A mob beating the tank is
    // judged by its distance from the anchor alone. Anything else that has left the leash radius - a
    // mob that flees, a mob that stands off - is not chased: ranged members finish a fleeing enemy,
    // or it comes back.

    constexpr float kUnknownDist = 1.0e9f;

    // Every fight gets its own anchor, and a fight keeps its own: the anchor is taken again only
    // when it does not belong to the fight the party is in (`fightId`, the evidence's fight number;
    // `fightOpen` once the evidence has seen the fight's units). The state machine can leave and
    // re-enter Combat inside one fight (a tick without a combat flag), and the anchor must not move
    // with the tank then. A fight the evidence has not seen yet has no number: its anchor is stored
    // with 0 and takes the number when the fight opens.
    inline bool ReanchorFight(bool anchorSet, uint32_t anchorFightId, uint32_t fightId, bool fightOpen)
    {
        return !anchorSet || !fightOpen || anchorFightId != fightId;
    }

    inline uint32_t AnchorFightId(uint32_t fightId, bool fightOpen)
    {
        return fightOpen ? fightId : 0;
    }

    // What the party brings into a fight, for the fight's start record: the lowest health of the
    // living members, the lowest mana of the living healers, and the lowest mana of the other
    // living members that have a mana pool (-1 = nobody of that kind).
    struct VitalsFact
    {
        bool alive = false;
        bool healer = false;
        bool usesMana = false;  // has a mana pool
        float healthPct = 100.0f;
        float manaPct = 100.0f;
    };

    struct FightVitals
    {
        int32_t lowestHealthPct = -1;
        int32_t healerManaPct = -1;
        int32_t otherManaPct = -1;
    };

    inline int32_t VitalsPct(float pct)
    {
        return int32_t(std::min(100.0f, std::max(0.0f, pct)));
    }

    // Who opened a fight, for the fight_opener record: read on the pass that sees the fight's first
    // unit attack a member, so it is the member that is engaged with that unit then, not a measured
    // "first hit" (the pass is ~2 s wide). Ranked: a member that attacks the unit and is in combat with
    // it, then one that is only in combat with it (a healer, a caster between casts), then one the
    // unit attacks without being in combat with it by the combat manager's books; among equals the
    // nearest to the unit (the one that walked up to it or was reached by it), then the first in the
    // group's order. -1 = nobody qualifies.
    struct OpenerFact
    {
        bool alive = false;
        bool inCombatWithUnit = false;  // Unit::IsInCombatWith(the fight's first unit)
        bool attacksUnit = false;       // the member's victim is that unit
        bool unitAttacksIt = false;     // the unit's victim is the member
        float distToUnit = 0.0f;
    };

    inline int OpenerRank(OpenerFact const& m)
    {
        if (!m.alive)
            return 0;
        if (m.attacksUnit && m.inCombatWithUnit)
            return 3;
        if (m.inCombatWithUnit)
            return 2;
        return m.unitAttacksIt ? 1 : 0;
    }

    inline int PickFightOpener(std::vector<OpenerFact> const& members)
    {
        int best = -1, bestRank = 0;
        for (size_t i = 0; i < members.size(); ++i)
        {
            int const rank = OpenerRank(members[i]);
            if (rank == 0)
                continue;
            if (best < 0 || rank > bestRank || (rank == bestRank && members[i].distToUnit < members[size_t(best)].distToUnit))
            {
                best = int(i);
                bestRank = rank;
            }
        }
        return best;
    }

    // How many members are engaged with the unit by the same books as the pick: the pick is one of
    // several when this is above 1.
    inline uint32_t OpenerCandidates(std::vector<OpenerFact> const& members)
    {
        uint32_t n = 0;
        for (OpenerFact const& m : members)
            n += OpenerRank(m) > 0 ? 1u : 0u;
        return n;
    }

    // The first hit on a stand row's unit, for the first_hit record: the core tells the module when a
    // creature of a dungeon is first engaged (a player or a player's pet came onto its threat list, which
    // any damage or hostile spell does). It is written once per step, for the step's own unit, and only
    // when the one that engaged it belongs to the leader's group.
    struct FirstHitFacts
    {
        bool standStep = false;  // the current step names a stand spot
        bool rowUnit = false;    // the engaged creature is the step's unit (its entry)
        bool byMember = false;   // the player that engaged it, or the owner of the pet that did, is in the group
        bool told = false;       // the step has its first_hit already
    };

    inline bool ReportFirstHit(FirstHitFacts const& f)
    {
        return f.standStep && f.rowUnit && f.byMember && !f.told;
    }

    inline FightVitals SummarizeFightVitals(std::vector<VitalsFact> const& members)
    {
        FightVitals v;
        for (VitalsFact const& m : members)
        {
            if (!m.alive)
                continue;
            int32_t const hp = VitalsPct(m.healthPct);
            if (v.lowestHealthPct < 0 || hp < v.lowestHealthPct)
                v.lowestHealthPct = hp;
            if (!m.usesMana)
                continue;
            int32_t& slot = m.healer ? v.healerManaPct : v.otherManaPct;
            int32_t const mana = VitalsPct(m.manaPct);
            if (slot < 0 || mana < slot)
                slot = mana;
        }
        return v;
    }

    // Time since the session's leader last died (a wipe), -1 when it has not. `lastWipeTs` is the
    // millisecond clock at that moment; the difference is wrap-safe.
    inline int64_t SinceWipeMs(uint32_t wipes, uint32_t lastWipeTs, uint32_t nowTs)
    {
        return wipes ? int64_t(uint32_t(nowTs - lastWipeTs)) : -1;
    }

    // The lowest health a boss has had during a fight (-1 = not seen yet): its health at the end
    // says little, an enemy that gives up the fight heals to full.
    inline float BossLowWater(float lowest, float healthPct)
    {
        return lowest < 0.0f || healthPct < lowest ? healthPct : lowest;
    }

    // ---------------------------------------------------------------------------------------
    // Boss fight telemetry (boss_fight_sample, boss_phase): evidence only, nothing decides on it
    // ---------------------------------------------------------------------------------------
    // A sample of a boss fight is written at most every kBossSampleMs per boss (the first one on the
    // first pass that sees the boss in the fight).
    constexpr uint32_t kBossSampleMs = 10000;
    inline bool BossSampleDue(uint32_t lastTs, uint32_t now)
    {
        return lastTs == 0 || uint32_t(now - lastTs) >= kBossSampleMs;
    }

    // Where a member stands as seen from the boss's facing: the angle from the boss's orientation to
    // the member in degrees, -180..180 (0 = straight ahead, positive = to the boss's left), and the
    // sector it falls in: front within 60 degrees of the facing (a frontal cone is inside it), back
    // beyond 120, side between. `radians` is the unit's own relative angle (Position::GetRelativeAngle,
    // 0..2 pi, or any angle).
    enum class FacingSector : uint8_t { Front, Side, Back };

    inline float RelativeAngleDeg(float radians)
    {
        constexpr double kPi = 3.14159265358979323846;
        double deg = std::fmod(double(radians) * 180.0 / kPi, 360.0);
        if (deg > 180.0)
            deg -= 360.0;
        else if (deg <= -180.0)
            deg += 360.0;
        return float(deg);
    }

    inline FacingSector FacingSectorOf(float angleDeg)
    {
        float const a = angleDeg < 0.0f ? -angleDeg : angleDeg;
        if (a <= 60.0f)
            return FacingSector::Front;
        return a > 120.0f ? FacingSector::Back : FacingSector::Side;
    }

    inline char const* ToString(FacingSector s)
    {
        switch (s)
        {
            case FacingSector::Front: return "front";
            case FacingSector::Side:  return "side";
            case FacingSector::Back:  return "back";
        }
        return "side";
    }

    // What changed about a boss row's unit between two passes of a fight: it became another creature
    // entry (Unit::UpdateEntry), it can no longer / can again be attacked (BossAttackable: a boss that
    // feigns death and is brought back, one that submerges), or its model changed (a transformation
    // that keeps the entry). The first is reported before the second before the third when several
    // happen in one pass; the values are in the event anyway. At most kBossPhaseMaxEvents per boss and
    // fight are written, so a unit that flickers does not fill the file.
    struct BossPhaseView
    {
        uint32_t entry = 0;
        uint32_t displayId = 0;
        bool attackable = true;
    };

    enum class BossPhaseChange : uint8_t { None, Entry, Unattackable, Attackable, Display };

    constexpr uint8_t kBossPhaseMaxEvents = 12;

    inline BossPhaseChange DetectBossPhase(BossPhaseView const& before, BossPhaseView const& now)
    {
        if (before.entry != now.entry)
            return BossPhaseChange::Entry;
        if (before.attackable != now.attackable)
            return now.attackable ? BossPhaseChange::Attackable : BossPhaseChange::Unattackable;
        if (before.displayId != now.displayId)
            return BossPhaseChange::Display;
        return BossPhaseChange::None;
    }

    inline char const* ToString(BossPhaseChange c)
    {
        switch (c)
        {
            case BossPhaseChange::None:         return "none";
            case BossPhaseChange::Entry:        return "entry_changed";
            case BossPhaseChange::Unattackable: return "became_unattackable";
            case BossPhaseChange::Attackable:   return "became_attackable";
            case BossPhaseChange::Display:      return "display_changed";
        }
        return "none";
    }

    inline bool BossPhaseReportable(uint8_t alreadyReported)
    {
        return alreadyReported < kBossPhaseMaxEvents;
    }

    struct LeashFacts
    {
        bool anchorSet = false;
        bool inCombat = false;
        bool hasTarget = false;
        bool targetAttackingParty = false;  // its victim is a party member
        float targetDistFromAnchor = 0.0f;
        float victimDistFromTank = kUnknownDist;  // that victim's distance from the tank
    };

    // The facts of the tank's reach/chase decision from what the world says about the target. The
    // victim's distance from the tank only means something for a victim other than the tank: a mob
    // beating the tank itself is judged by its distance from the anchor alone.
    inline LeashFacts MakeLeashFacts(bool anchorSet, bool inCombat, bool hasTarget, float targetDistFromAnchor,
                                     bool victimInParty, bool victimIsTank, float victimDistFromTank)
    {
        LeashFacts f;
        f.anchorSet = anchorSet;
        f.inCombat = inCombat;
        f.hasTarget = hasTarget;
        f.targetDistFromAnchor = hasTarget ? targetDistFromAnchor : 0.0f;
        f.targetAttackingParty = hasTarget && victimInParty;
        f.victimDistFromTank = f.targetAttackingParty && !victimIsTank ? victimDistFromTank : kUnknownDist;
        return f;
    }

    // How far from the anchor a target may be and still be chased: the pickup radius for a mob
    // beating a party member (never less than the leash), the leash radius for the rest.
    inline float PickupBound(float leashRadius, float pickupRadius)
    {
        return std::max(leashRadius, pickupRadius);
    }

    inline float ChaseBound(LeashFacts const& f, float leashRadius, float pickupRadius)
    {
        return f.targetAttackingParty ? PickupBound(leashRadius, pickupRadius) : leashRadius;
    }

    // A mob beating a party member who stands within the leash radius of the tank is reachable even
    // beyond the pickup bound, but not without limit: a member that kites cannot pull the tank
    // along, so the mob stays within the pickup bound plus the leash radius of the anchor.
    inline bool VictimNearTank(bool attackingParty, float victimDistFromTank, float targetDistFromAnchor,
                               float leashRadius, float pickupRadius)
    {
        return attackingParty && victimDistFromTank <= leashRadius &&
               targetDistFromAnchor <= PickupBound(leashRadius, pickupRadius) + leashRadius;
    }

    inline bool ChaseAllowed(LeashFacts const& f, float leashRadius, float pickupRadius)
    {
        if (!f.anchorSet || !f.inCombat || !f.hasTarget)
            return true;
        return f.targetDistFromAnchor <= ChaseBound(f, leashRadius, pickupRadius) ||
               VictimNearTank(f.targetAttackingParty, f.victimDistFromTank, f.targetDistFromAnchor, leashRadius,
                            pickupRadius);
    }

    // A fight member running for help (flee for assistance, fleeing) is the first kill target only
    // while it is within the leash radius of the anchor: beyond it the party is not sent after it,
    // and the plan goes on with what is near.
    inline bool FleeingIsTarget(bool runningForHelp, float distFromAnchor, float leashRadius)
    {
        return runningForHelp && distFromAnchor <= leashRadius;
    }

    // A boss fight is held at the boss's home with the boss leash - unless the fight already runs
    // farther than that leash from it (the boss came to a trash fight): walking the tank there
    // would drag the whole fight through the packs in between.
    inline bool BossAnchorAtHome(bool anchorSet, float anchorDistToBossHome, float bossLeash)
    {
        return !anchorSet || anchorDistToBossHome <= bossLeash;
    }

    // ---------------------------------------------------------------------------------------
    // A stand spot: where the party holds a fight
    // ---------------------------------------------------------------------------------------
    //
    // A boss, required, event or heroic_only row whose note carries `stand=<x>/<y>/<z>` (slashes, since notes
    // live in CSV) names the spot where the party holds that fight. The leader walks there instead of
    // to the unit, the fight is anchored there (the leash is measured from it), and the pull is made
    // from it. While the row's unit cannot be attacked (an encounter whose first phase is fought
    // through its adds) the party waits at the spot and fights only what comes to it. Off unless a
    // row asks for it. tools/validate_routes.py checks the token with the same placement limits.
    //
    // A token that is not three plain numbers is no stand spot at all: a doubtful position must
    // never walk the party somewhere else.
    enum class StandNoteKind : uint8_t
    {
        None,       // the note has no stand= token
        Spot,       // stand=<x>/<y>/<z>
        Malformed,  // a stand= token that is not three numbers: ignored
    };

    struct StandNote
    {
        StandNoteKind kind = StandNoteKind::None;
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    // `<key><x>/<y>/<z>` in a note: the shared reader of the position tokens (`stand=`, `drop=`).
    inline StandNote ParsePositionToken(std::string_view note, std::string_view key)
    {
        StandNote out;
        auto const word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        size_t at = std::string_view::npos;
        for (size_t i = note.find(key); i != std::string_view::npos; i = note.find(key, i + 1))
            if (i == 0 || !word(note[i - 1]))
            {
                at = i;
                break;
            }
        if (at == std::string_view::npos)
            return out;
        out.kind = StandNoteKind::Malformed;
        size_t i = at + key.size();
        float v[3] = {0.0f, 0.0f, 0.0f};
        for (int part = 0; part < 3; ++part)
        {
            bool const negative = i < note.size() && note[i] == '-';
            if (negative)
                ++i;
            size_t whole = 0, fraction = 0;
            double value = 0.0;
            for (; i < note.size() && note[i] >= '0' && note[i] <= '9' && whole < 7; ++i, ++whole)
                value = value * 10.0 + double(note[i] - '0');
            if (i < note.size() && note[i] == '.')
            {
                ++i;
                double scale = 0.1;
                for (; i < note.size() && note[i] >= '0' && note[i] <= '9' && fraction < 6; ++i, ++fraction, scale *= 0.1)
                    value += double(note[i] - '0') * scale;
                if (!fraction)
                    return out;  // "5." is no number
            }
            if (!whole)
                return out;
            v[part] = float(negative ? -value : value);
            if (part < 2)
            {
                if (i >= note.size() || note[i] != '/')
                    return out;
                ++i;
            }
        }
        // the third number ends the token: the end of the note, a space or one of ";,)"
        if (i < note.size() && note[i] != ' ' && note[i] != ';' && note[i] != ',' && note[i] != ')')
            return out;
        out.kind = StandNoteKind::Spot;
        out.x = v[0];
        out.y = v[1];
        out.z = v[2];
        return out;
    }

    inline StandNote ParseStandNote(std::string_view note)
    {
        return ParsePositionToken(note, "stand=");
    }

    // ---------------------------------------------------------------------------------------
    // Path anchor zone: `near=<x>/<y>/<z>/<r>`
    // ---------------------------------------------------------------------------------------
    //
    // A path anchor carries the walk across a stretch that one path query cannot cover (a way of
    // more than about 590 yards of path is no path at all to the walk). A chain of them is walked
    // from the first on, after a wipe too: the party stands at the entrance and every anchor before
    // the resume step is walked again. An anchor that exists for one place only (the way back from a
    // platform that the entrance side never needs) names that place: `near=<x>/<y>/<z>/<r>` in the
    // note of a path anchor row says the row is walked only while the leader stands within r yards of
    // the point, 3D. A leader farther away passes the row without walking it, which is not a visit
    // (nothing is remembered, a later wipe asks again). Once the walk to the row has begun it is
    // walked on to the end wherever the leader is (`latched`, kept for the row's own step only).
    // A token that is not four plain numbers, or a radius outside 5..300, is no zone: the row is
    // walked as any anchor.
    enum class NearNoteKind : uint8_t
    {
        None,       // no near= token
        Zone,       // near=<x>/<y>/<z>/<r>
        Malformed,  // a near= token that is not a zone: ignored
    };

    struct NearNote
    {
        NearNoteKind kind = NearNoteKind::None;
        float x = 0.0f, y = 0.0f, z = 0.0f, r = 0.0f;
    };

    constexpr float kNearZoneMinYd = 5.0f;
    constexpr float kNearZoneMaxYd = 300.0f;

    inline NearNote ParseNearNote(std::string_view note)
    {
        NearNote out;
        std::string_view const key = "near=";
        auto const word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        size_t at = std::string_view::npos;
        for (size_t i = note.find(key); i != std::string_view::npos; i = note.find(key, i + 1))
            if (i == 0 || !word(note[i - 1]))
            {
                at = i;
                break;
            }
        if (at == std::string_view::npos)
            return out;
        out.kind = NearNoteKind::Malformed;
        size_t i = at + key.size();
        float v[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        for (int part = 0; part < 4; ++part)
        {
            bool const negative = i < note.size() && note[i] == '-';
            if (negative)
                ++i;
            size_t whole = 0, fraction = 0;
            double value = 0.0;
            for (; i < note.size() && note[i] >= '0' && note[i] <= '9' && whole < 7; ++i, ++whole)
                value = value * 10.0 + double(note[i] - '0');
            if (i < note.size() && note[i] == '.')
            {
                ++i;
                double scale = 0.1;
                for (; i < note.size() && note[i] >= '0' && note[i] <= '9' && fraction < 6; ++i, ++fraction, scale *= 0.1)
                    value += double(note[i] - '0') * scale;
                if (!fraction)
                    return out;  // "5." is no number
            }
            if (!whole)
                return out;
            v[part] = float(negative ? -value : value);
            if (part < 3)
            {
                if (i >= note.size() || note[i] != '/')
                    return out;
                ++i;
            }
        }
        // the fourth number ends the token: the end of the note, a space or one of ";,)"
        if (i < note.size() && note[i] != ' ' && note[i] != ';' && note[i] != ',' && note[i] != ')')
            return out;
        if (v[3] < kNearZoneMinYd || v[3] > kNearZoneMaxYd)
            return out;
        out.kind = NearNoteKind::Zone;
        out.x = v[0];
        out.y = v[1];
        out.z = v[2];
        out.r = v[3];
        return out;
    }

    // Whether the walk to a path anchor row is needed: a row without a zone always; a row with one
    // while its walk has begun, or the leader is within the zone.
    inline bool AnchorNeeded(bool hasZone, float leaderDistYd, float zoneRadiusYd, bool latched)
    {
        return !hasZone || latched || leaderDistYd <= zoneRadiusYd;
    }

    // Where a stand spot may be, offline: inside the world, on the row's own floor, and near enough
    // to the row's unit that a pull from the spot can reach it (the largest PullRange the config
    // allows). tools/validate_routes.py holds the same limits.
    constexpr float kWorldLimitYd = 17066.0f;
    constexpr float kStandMaxFromRowYd = 60.0f;
    constexpr float kStandMaxFloorDiffYd = 15.0f;

    enum class StandPlacement : uint8_t
    {
        Ok,
        OutOfWorld,
        FarFromRow,
        OtherFloor,
    };

    inline char const* ToString(StandPlacement p)
    {
        switch (p)
        {
            case StandPlacement::Ok:         return "ok";
            case StandPlacement::OutOfWorld: return "out_of_world";
            case StandPlacement::FarFromRow: return "far_from_row";
            case StandPlacement::OtherFloor: return "other_floor";
        }
        return "unknown";
    }

    inline StandPlacement CheckStandPlacement(float standX, float standY, float standZ, float rowX, float rowY, float rowZ)
    {
        if (std::fabs(standX) > kWorldLimitYd || std::fabs(standY) > kWorldLimitYd || std::fabs(standZ) > kWorldLimitYd)
            return StandPlacement::OutOfWorld;
        if (std::hypot(standX - rowX, standY - rowY) > kStandMaxFromRowYd)
            return StandPlacement::FarFromRow;
        if (std::fabs(standZ - rowZ) > kStandMaxFloorDiffYd)
            return StandPlacement::OtherFloor;
        return StandPlacement::Ok;
    }

    // The leader has reached the spot when it stands this close: tighter than ArriveDistance, which
    // would stop it up to 8 yd short, toward the unit the spot keeps the party away from.
    constexpr float kStandArriveYd = 3.0f;

    inline float StandArriveYd(float configuredArriveYd)
    {
        return std::min(configuredArriveYd, kStandArriveYd);
    }

    // A pull from a stand spot is made from the spot: not while the leader is still on its way,
    // even when it is already within the pull range of the unit.
    inline bool StandReached(bool hasStand, float leaderDistToStand, float configuredArriveYd)
    {
        return !hasStand || leaderDistToStand <= StandArriveYd(configuredArriveYd);
    }

    // The target plan's raid icons (skull, cross) are read by every party bot's own assist, out of a fight
    // as well: mod-playerbots' "dps target" value returns the skull unit before anything else (within
    // `Playerbots.SightDistance` and in line of sight) and its non-combat engine runs "dps assist" on it,
    // so a unit that is marked while the leader is still walking is attacked by the members from where
    // they stand (Drak'Tharon Keep's Novos: the plan named him 6-8 s before every one of five fights,
    // at 65-70 yd, and the fights opened 31-66 yd from the spot). While the current step names a stand
    // spot and the leader has not reached it, nothing is marked and the module's own marks are taken
    // off: the plan itself goes on, the marks follow once the leader holds the spot. A fight that is
    // running is no part of this (its marks are the fight's), and once the hold at the spot has begun
    // the marks stay, so a leader that is pushed 3 yd off the spot does not lose the mark of a pull
    // under way.
    inline bool StandHoldsMarks(bool hasStand, bool leaderInCombat, float leaderDistToStand, float configuredArriveYd,
                                bool holdBegun)
    {
        return hasStand && !leaderInCombat && !holdBegun && !StandReached(hasStand, leaderDistToStand, configuredArriveYd);
    }

    // Whether the leader stands on the current step's stand spot (false for a step without one).
    inline bool LeaderOnStandSpot(bool hasStand, float leaderDistToStand, float configuredArriveYd)
    {
        return hasStand && StandReached(hasStand, leaderDistToStand, configuredArriveYd);
    }

    // Whether players can attack a unit right now: not NON_ATTACKABLE, not NOT_SELECTABLE and not
    // immune to player characters (Unit::_IsValidAttackTarget refuses all three for a player or bot).
    inline bool BossAttackable(bool nonAttackable, bool notSelectable, bool immuneToPc)
    {
        return !nonAttackable && !notSelectable && !immuneToPc;
    }

    // While the row's unit is seen and cannot be attacked, the party at its stand spot waits for what
    // comes to it: no pull is made at the unit, and the leader stays at the spot.
    inline bool StandHoldsParty(bool hasStand, bool unitSeen, bool unitAttackable)
    {
        return hasStand && unitSeen && !unitAttackable;
    }

    // Whether the stand spot is the anchor of a fight: it began within the leash radius of the spot
    // (not a fight that grew out of an earlier one farther away) and the row's unit stands within
    // that radius too (-1 = not seen: nothing contradicts the spot). A unit out of reach of the spot
    // falls back to the anchor the fight had without one (the boss's home with the boss leash, or
    // where the fight began).
    inline bool StandHoldsFight(bool hasStand, float fightDistToStand, float unitDistToStand, float leash)
    {
        return hasStand && fightDistToStand <= leash && (unitDistToStand < 0.0f || unitDistToStand <= leash);
    }

    // ---------------------------------------------------------------------------------------
    // Evidence for held pickups and for deaths (telemetry only: nothing here decides anything
    // the party does)
    // ---------------------------------------------------------------------------------------

    // What a chase without a pickup bound would do with a target the tank now holds back from:
    // follow any mob that beats a party member or runs for help, wherever it stands, and
    // anything else only within the leash radius of the anchor.
    inline bool UnboundedChaseFollows(LeashFacts const& f, bool runningForHelp, float leashRadius)
    {
        if (!f.anchorSet || !f.inCombat || !f.hasTarget || f.targetAttackingParty || runningForHelp)
            return true;
        return f.targetDistFromAnchor <= leashRadius;
    }

    // One refused pickup, kept from its first refusal until it is reported: a refusal is repeated
    // on every action evaluation, the report is one start and one end per unit and fight.
    struct HeldPickup
    {
        uint64_t unitId = 0;
        uint32_t unitEntry = 0;
        std::string unitName;
        uint64_t victimId = 0;  // the party member the unit was beating, 0 = none
        std::string victimName;
        uint32_t fightId = 0;
        uint32_t firstMs = 0;
        uint32_t lastMs = 0;
        uint32_t refusals = 0;
        int64_t victimDiedAfterMs = -1;  // the victim's death, from the first refusal, within kHoldFateMs
        bool reported = false;
    };

    constexpr uint32_t kHoldQuietMs = 4000;     // no refusal for this long: the hold has ended
    constexpr uint32_t kHoldFateMs = 30000;     // how long the victim's fate is followed
    constexpr uint32_t kHoldMaxAgeMs = 90000;   // a hold still refused after this is reported anyway
    constexpr size_t kHoldLedgerCap = 24;       // units tracked at once

    enum class HoldReportWhy : uint8_t { None, Quiet, FightOver, MaxAge };

    inline char const* ToString(HoldReportWhy w)
    {
        switch (w)
        {
            case HoldReportWhy::Quiet: return "quiet";
            case HoldReportWhy::FightOver: return "fight_over";
            case HoldReportWhy::MaxAge: return "max_age";
            default: return "none";
        }
    }

    // When a hold is reported: when its fight is over, when it has been quiet and its victim's fate
    // is known (kHoldFateMs after the first refusal), or when it has lasted the maximum. A refusal
    // before the fight's units were seen is booked under the number the fight will get (one above
    // the current one): that number is a guess, so the hold waits for its fight (or the maximum
    // age) and is not taken for one of a fight that is over.
    inline HoldReportWhy HoldDue(HeldPickup const& h, uint32_t nowMs, uint32_t currentFightId, bool fightOpen)
    {
        if (h.reported)
            return HoldReportWhy::None;
        uint32_t const age = uint32_t(nowMs - h.firstMs);
        if (h.fightId > currentFightId)
            return age >= kHoldMaxAgeMs ? HoldReportWhy::MaxAge : HoldReportWhy::None;
        if (h.fightId != currentFightId || !fightOpen)
            return HoldReportWhy::FightOver;
        if (age >= kHoldMaxAgeMs)
            return HoldReportWhy::MaxAge;
        if (age >= kHoldFateMs && uint32_t(nowMs - h.lastMs) >= kHoldQuietMs)
            return HoldReportWhy::Quiet;
        return HoldReportWhy::None;
    }

    class HoldLedger
    {
    public:
        // A refusal of `unitId` in `fightId`. True only for the first of that unit in that fight
        // (the one to write a start event for): the rate limit. A full ledger takes no new unit.
        bool Note(uint64_t unitId, uint32_t unitEntry, std::string const& unitName, uint64_t victimId,
                  std::string const& victimName, uint32_t fightId, uint32_t nowMs)
        {
            for (HeldPickup& h : _holds)
                if (h.unitId == unitId && h.fightId == fightId)
                {
                    h.lastMs = nowMs;
                    ++h.refusals;
                    return false;
                }
            if (_holds.size() >= kHoldLedgerCap)
                return false;
            HeldPickup h;
            h.unitId = unitId;
            h.unitEntry = unitEntry;
            h.unitName = unitName;
            h.victimId = victimId;
            h.victimName = victimName;
            h.fightId = fightId;
            h.firstMs = h.lastMs = nowMs;
            h.refusals = 1;
            _holds.push_back(h);
            return true;
        }

        // A party member died: the holds that were about its beating learn it, within the window.
        void NoteMemberDeath(uint64_t memberId, uint32_t nowMs)
        {
            for (HeldPickup& h : _holds)
                if (memberId && h.victimId == memberId && h.victimDiedAfterMs < 0 && uint32_t(nowMs - h.firstMs) <= kHoldFateMs)
                    h.victimDiedAfterMs = int64_t(uint32_t(nowMs - h.firstMs));
        }

        // The holds that are due now, each once. A reported hold stays in the ledger while its fight
        // is the current one (or a guessed one, for twice the maximum age), so a hold that starts
        // again is not announced again.
        std::vector<std::pair<HeldPickup, HoldReportWhy>> TakeDue(uint32_t nowMs, uint32_t currentFightId, bool fightOpen)
        {
            std::vector<std::pair<HeldPickup, HoldReportWhy>> out;
            for (HeldPickup& h : _holds)
                if (HoldReportWhy const why = HoldDue(h, nowMs, currentFightId, fightOpen); why != HoldReportWhy::None)
                {
                    h.reported = true;
                    out.emplace_back(h, why);
                }
            _holds.erase(std::remove_if(_holds.begin(), _holds.end(),
                                        [&](HeldPickup const& h)
                                        {
                                            return h.reported && (h.fightId < currentFightId ||
                                                                  (h.fightId > currentFightId &&
                                                                   uint32_t(nowMs - h.firstMs) > 2 * kHoldMaxAgeMs));
                                        }),
                         _holds.end());
            return out;
        }

        size_t Size() const { return _holds.size(); }

    private:
        std::vector<HeldPickup> _holds;
    };

    // A party member's health over the last seconds, one sample per guard pass: a small ring, so
    // a death can say how it went down.
    constexpr size_t kHealthRingSize = 8;
    constexpr uint32_t kHealthWindowMs = 10000;
    constexpr uint32_t kHealthSampleMinMs = 1500;

    struct HealthSample
    {
        uint32_t ts = 0;
        uint8_t pct = 0;
    };

    class HealthRing
    {
    public:
        // True when the sample was taken (not within kHealthSampleMinMs of the previous one).
        bool Push(uint32_t nowMs, float healthPct)
        {
            if (_count && uint32_t(nowMs - _s[(_next + kHealthRingSize - 1) % kHealthRingSize].ts) < kHealthSampleMinMs)
                return false;
            _s[_next].ts = nowMs;
            _s[_next].pct = uint8_t(std::min(100.0f, std::max(0.0f, healthPct)));
            _next = (_next + 1) % kHealthRingSize;
            _count = std::min(_count + 1, kHealthRingSize);
            return true;
        }
        // The samples of the last `windowMs`, oldest first.
        std::vector<HealthSample> Recent(uint32_t nowMs, uint32_t windowMs) const
        {
            std::vector<HealthSample> out;
            for (size_t i = 0; i < _count; ++i)
            {
                HealthSample const& s = _s[(_next + kHealthRingSize - _count + i) % kHealthRingSize];
                if (uint32_t(nowMs - s.ts) <= windowMs)
                    out.push_back(s);
            }
            return out;
        }
        void Clear() { _count = 0; _next = 0; }

    private:
        HealthSample _s[kHealthRingSize];
        size_t _next = 0;
        size_t _count = 0;
    };

    // A unit that had a party member as its victim, or the member on its threat list.
    constexpr size_t kDeathUnitsCap = 6;
    struct DeathUnit
    {
        uint64_t id = 0;
        uint32_t entry = 0;
        std::string name;
        float distAnchor = -1.0f;  // from the fight's anchor, -1 = no anchor
        bool beating = false;      // it was attacking the member (otherwise: only on its threat list)
    };

    // The units to report: those beating the member first, then those that only hold it on their
    // threat list, as many as the cap allows.
    inline std::vector<DeathUnit> CapDeathUnits(std::vector<DeathUnit> units, size_t cap = kDeathUnitsCap)
    {
        std::stable_sort(units.begin(), units.end(),
                         [](DeathUnit const& a, DeathUnit const& b) { return a.beating && !b.beating; });
        if (units.size() > cap)
            units.resize(cap);
        return units;
    }

    // ---------------------------------------------------------------------------------------
    // Pull lifecycle (DungeonPullController) for the current Pull/Boss pack
    // ---------------------------------------------------------------------------------------
    //
    // Orchestration only: the controller decides when to open the fight, marks the target and
    // starts the attack through mod-playerbots' own "attack rti target"; the class AI fights.

    enum class PullState : uint8_t
    {
        None,          // no pullable pack (travel node, cleared, interaction)
        Approaching,   // pack known, tank not in pull range yet
        WaitingParty,  // in range, party not ready for a pull
        WaitingPatrol, // in range, ready, a patrol walking past the target - let it pass
        Marking,       // ready - put the skull on the pull target
        Initiating,    // attack ordered, waiting for the tank to be in combat
        Establishing,  // tank fighting, waiting for the pack to be engaged on it
        Established,   // tank fighting the pack or its planned primary - the class AI owns it now
        Failed,        // order refused / no fight within the timeouts; retried until the budget is spent
    };

    inline char const* ToString(PullState s)
    {
        switch (s)
        {
            case PullState::None:         return "none";
            case PullState::Approaching:  return "approaching";
            case PullState::WaitingParty: return "waiting_party";
            case PullState::WaitingPatrol: return "waiting_patrol";
            case PullState::Marking:      return "marking";
            case PullState::Initiating:   return "initiating";
            case PullState::Establishing: return "establishing";
            case PullState::Established:  return "established";
            case PullState::Failed:       return "failed";
        }
        return "unknown";
    }

    struct PullFacts
    {
        PullState current = PullState::None;
        uint32_t msInState = 0;
        bool pullablePack = false;  // current node is a Pull/Boss pack that is not cleared/skipped
        bool packAlive = false;     // something of the pack seen alive
        bool packEngaged = false;   // something of the pack alive and in combat
        bool primaryEngaged = false;  // the target plan's primary (may be trash next to the pack) fighting
        bool inPullRange = false;   // tank within PullRange of the pull target
        bool inRangeNoSight = false;  // within PullRange but not in line of sight (behind a wall, a fence)
        uint32_t msNoSightStill = 0;  // how long the leader has stood still in range without sight
        bool partyReady = false;    // EvaluateReadiness(..., Pull) == Ready
        bool resting = false;       // a heroic party rests after a fight (PartyRests): no new pull yet
        bool patrolNear = false;    // an unengaged patrol (not of the pack) close to the pull target
        uint32_t msPatrolHeld = 0;  // how long this pack's pull has already waited for patrols
        bool targetMarked = false;  // skull is on a living member of the pack
        bool leaderInCombat = false;
        bool orderRefused = false;  // the attack order for this attempt was not accepted
        bool targetHeld = false;    // the pack's unit cannot be attacked and the party waits for what comes to it
        uint8_t attempts = 0;       // pulls initiated so far for this pack
    };

    struct PullPolicy
    {
        uint32_t initiateTimeoutMs = 10000;
        uint32_t establishTimeoutMs = 8000;
        uint8_t maxAttempts = 2;
        // In range of the target but without sight of it this long: a failed try, not a wait
        // forever (e.g. a mob in a stall behind a wall).
        uint32_t approachNoSightTimeoutMs = 15000;
        // Longest wait for patrols to pass before pulling anyway - a patrol that stands or loops
        // around the pack never passes.
        uint32_t patrolHoldMaxMs = 20000;  // = kPullHoldStillMaxMs: the leader holds that long
        // Longest a pull waits for the party in range of the pack before the try fails.
        // The regroup recovery normally ends the wait long before: this is the backstop.
        uint32_t partyWaitMaxMs = 300000;
    };

    inline PullState DecidePull(PullFacts const& f, PullPolicy const& p)
    {
        if (!f.pullablePack)
            return PullState::None;
        if (f.current == PullState::Failed)
            return f.attempts < p.maxAttempts ? PullState::Approaching : PullState::Failed;
        if (f.leaderInCombat && (f.packEngaged || f.primaryEngaged))
            return PullState::Established;  // however it started (ours, or the class AI's own)

        switch (f.current)
        {
            case PullState::Established:
                // Fight over. If the pack is still standing that fight was its trash (or it reset):
                // go for it again - a fight that happened is progress, not a failed pull. Repeated
                // fights on one pack are bounded by the caller.
                return f.packAlive ? PullState::Approaching : PullState::None;
            case PullState::Initiating:
                if (f.leaderInCombat || f.packEngaged)
                    return PullState::Establishing;
                if (f.orderRefused)
                    return PullState::Failed;  // nothing is coming of it - don't wait out the timeout
                return f.msInState >= p.initiateTimeoutMs ? PullState::Failed : PullState::Initiating;
            case PullState::Establishing:
                return f.msInState >= p.establishTimeoutMs ? PullState::Failed : PullState::Establishing;
            case PullState::Marking:
                if ((f.packAlive && f.targetHeld) || f.resting)
                    return PullState::Approaching;
                if (!f.partyReady)
                    return PullState::WaitingParty;
                if (f.targetMarked)
                    return PullState::Initiating;
                // the skull is held by someone else's live mark - don't fight over it forever
                return f.msInState >= p.initiateTimeoutMs ? PullState::Failed : PullState::Marking;
            default:  // None, Approaching, WaitingParty, WaitingPatrol
                // a unit that cannot be attacked is no pull: wait where the leader is (StandHoldsParty)
                if (f.packAlive && f.targetHeld)
                    return PullState::Approaching;
                // the rest is the brain's pause, with its own bound: no wait of the pull's clocks
                if (f.resting)
                    return PullState::Approaching;
                // a fight that isn't this pack (trash, a CC'd leftover) finishes first
                // standing still, in range, no sight: walking up a spiral stair to the target is not this
                if (f.current == PullState::Approaching && f.packAlive && f.inRangeNoSight && !f.leaderInCombat &&
                    f.msNoSightStill >= p.approachNoSightTimeoutMs)
                    return PullState::Failed;
                if (!f.packAlive || !f.inPullRange || f.leaderInCombat)
                    return PullState::Approaching;
                if (!f.partyReady)
                    return f.current == PullState::WaitingParty && f.msInState >= p.partyWaitMaxMs
                               ? PullState::Failed
                               : PullState::WaitingParty;
                if (f.patrolNear && f.msPatrolHeld < p.patrolHoldMaxMs)
                    return PullState::WaitingPatrol;
                return PullState::Marking;
        }
    }

    // A bear tank's ranged pull. mod-playerbots' druid pull casts Faerie Fire (Feral), or Growl where that is not
    // learned yet, and both need a bear form, but its own step into the form ("dire bear form", learned at level
    // 40) fails below 40 and is no use in the form: a bear that is not in its form when the order is given casts
    // nothing, and the try ends at the controller's timeout. So before the ranged order a bear tank that is in
    // neither bear form shifts into the best one it knows; the order follows when it is in the form. The wait is
    // bounded: a shift that does not happen (no mana, mounted, silenced) is given up and the order goes out as it
    // did before, after kPullFormWaitMs.
    enum class BearForm : uint8_t { None, Bear, Dire };

    inline BearForm BestBearForm(bool knowsDire, bool knowsBear)
    {
        return knowsDire ? BearForm::Dire : knowsBear ? BearForm::Bear : BearForm::None;
    }

    enum class PullFormStep : uint8_t
    {
        Order,  // give the ranged order now
        Shift,  // shift into the bear form (again) and give the order once it is there
    };

    constexpr uint32_t kPullFormWaitMs = 4000;

    inline PullFormStep DecidePullForm(bool bearTank, bool inBearForm, bool knowsAForm, uint32_t msWaited,
                                       uint32_t waitMaxMs)
    {
        if (!bearTank || inBearForm || !knowsAForm)
            return PullFormStep::Order;
        return msWaited >= waitMaxMs ? PullFormStep::Order : PullFormStep::Shift;
    }

    // A bear tank that has not learned Faerie Fire (Feral) (level 18) has no ranged pull: Growl is all it has,
    // and a bear of that level runs in and fights. The attack order is its pull - unless the row names a stand
    // spot, where an attack order is no pull and a ranged one is the only way to open.
    inline bool BearPullsByAttack(bool bearTank, bool knowsFaerieFireFeral, bool rowHasStand)
    {
        return bearTank && !knowsFaerieFireFeral && !rowHasStand;
    }

    // How long a pull waits for the party standing still before the party's spread is a regroup
    // recovery, instead of the leader walking on toward the pack into proximity aggro with the
    // party still unready.
    constexpr uint32_t kPullHoldStillMaxMs = 20000;

    // Whether the pull controller holds the leader in place (PrePull/BossPrep instead of
    // Travelling): marking, a pull waiting for the party, a patrol. Travelling on toward the
    // pack's coordinates while "holding" would walk the tank into aggro range. A party wait is held
    // for as long as it lasts - bounded by the regroup recovery (PullHoldExpired) and
    // PullPolicy::partyWaitMaxMs; a patrol wait for kPullHoldStillMaxMs, after which the pull goes
    // ahead (patrolHoldMaxMs).
    inline bool PullHoldsLeader(PullState s, uint32_t msInState)
    {
        if (s == PullState::Marking || s == PullState::WaitingParty)
            return true;
        return s == PullState::WaitingPatrol && msInState < kPullHoldStillMaxMs;
    }

    // A party wait at the pack that has gone on past kPullHoldStillMaxMs: the spread is handed to
    // the regroup recovery (the leader walks back to the member, away from the pack).
    inline bool PullHoldExpired(PullState s, uint32_t msInState)
    {
        return s == PullState::WaitingParty && msInState >= kPullHoldStillMaxMs;
    }

    // ---------------------------------------------------------------------------------------
    // The tank opens a boss fight
    // ---------------------------------------------------------------------------------------
    // mod-playerbots' damage dealers and healers attack the skull-marked unit as soon as it is marked
    // and in sight (the "dps assist" action of their non-combat engine), and the leader marks a boss
    // that is near before it pulls it, so a member without threat on it opened the fight, and the
    // tank was the one standing behind. While a boss row's pull is under way those members are held
    // from attacking the row's units until the leader has engaged one: its victim is the leader, or
    // the leader is in combat with it for kBossOpenLeaderMs. The hold is also released when a unit
    // already beats another member (nobody can be held from a fight that has begun) and, after the
    // pull order, at the latest kBossOpenMaxAfterOrderMs later, so a fight never waits on it.
    constexpr uint32_t kBossOpenLeaderMs = 2000;
    constexpr uint32_t kBossOpenMaxAfterOrderMs = 6000;

    // The same hold for the pull of a trash pack row (AiPlayerbot.DungeonLead.TankOpensPack). A
    // heroic pack of elites hits hard enough to kill a damage dealer or healer that opened the fight
    // (and drew the pack) within seconds, where the tank takes the same hits for much longer, so the
    // rows that are not boss rows are held as well: in heroic dungeons by default, in every
    // dungeon on request, never with 0. A boss row follows TankOpensBoss alone.
    constexpr uint32_t kTankOpensPackOff = 0;
    constexpr uint32_t kTankOpensPackHeroic = 1;
    constexpr uint32_t kTankOpensPackAll = 2;

    inline bool OpenHoldCovers(bool bossRow, bool tankOpensBoss, uint32_t tankOpensPack, bool heroicMap)
    {
        if (bossRow)
            return tankOpensBoss;
        return tankOpensPack >= kTankOpensPackAll || (tankOpensPack == kTankOpensPackHeroic && heroicMap);
    }

    struct BossOpenFacts
    {
        bool enabled = false;          // the hold covers this row (OpenHoldCovers)
        bool row = false;              // the current pull has units of its own to hold the party from
        bool leaderAlive = false;
        PullState pull = PullState::None;
        bool orderGiven = false;       // the pull order was given for this try (Initiating or later)
        uint32_t msSinceOrder = 0;
        bool leaderIsVictim = false;   // a unit of the row attacks the leader
        uint32_t msLeaderEngaged = 0;  // the leader has been in combat with a unit of the row for this long
        bool memberIsVictim = false;   // a unit of the row attacks a member other than the leader
    };

    enum class BossOpen : uint8_t
    {
        Off,            // not applicable: switched off, no boss row, the leader dead, no pull under way
        Hold,           // the party waits for the tank
        LeaderIsVictim, // released: the unit attacks the leader
        LeaderEngaged,  // released: the leader is in combat with the unit
        MemberBeaten,   // released: the unit already attacks another member
        TimedOut,       // released: kBossOpenMaxAfterOrderMs after the pull order
    };

    inline char const* ToString(BossOpen v)
    {
        switch (v)
        {
            case BossOpen::Off:            return "off";
            case BossOpen::Hold:           return "hold";
            case BossOpen::LeaderIsVictim: return "leader_victim";
            case BossOpen::LeaderEngaged:  return "leader_engaged";
            case BossOpen::MemberBeaten:   return "member_beaten";
            case BossOpen::TimedOut:       return "timeout";
        }
        return "off";
    }

    inline BossOpen DecideBossOpen(BossOpenFacts const& f)
    {
        if (!f.enabled || !f.row || !f.leaderAlive)
            return BossOpen::Off;
        switch (f.pull)
        {
            case PullState::Approaching:
            case PullState::WaitingParty:
            case PullState::WaitingPatrol:
            case PullState::Marking:
            case PullState::Initiating:
            case PullState::Establishing:
                break;
            case PullState::Established:
                // the pull is made: the hold ends, named by what made it (the usual case is the leader)
                if (f.leaderIsVictim)
                    return BossOpen::LeaderIsVictim;
                if (f.msLeaderEngaged > 0)
                    return BossOpen::LeaderEngaged;
                if (f.memberIsVictim)
                    return BossOpen::MemberBeaten;
                return BossOpen::Off;
            default:  // no pull, or a pull that failed: the class AI owns the fight
                return BossOpen::Off;
        }
        if (f.leaderIsVictim)
            return BossOpen::LeaderIsVictim;
        if (f.msLeaderEngaged >= kBossOpenLeaderMs)
            return BossOpen::LeaderEngaged;
        if (f.memberIsVictim)
            return BossOpen::MemberBeaten;
        if (f.orderGiven && f.msSinceOrder >= kBossOpenMaxAfterOrderMs)
            return BossOpen::TimedOut;
        return BossOpen::Hold;
    }

    // What a held member's own AI asks at the moment it would attack: the controller's verdict is
    // up to ~2 s old, so a unit that has a victim by now (the tank's, or anyone's) is not held.
    inline bool BossOpenBlocksAttack(bool unitHeld, bool unitHasVictim)
    {
        return unitHeld && !unitHasVictim;
    }

    // While a stand row's unit cannot be attacked, the party fights its adds, not the pack: the unit
    // is engaged but nobody can hurt it, and a lull between waves ends the fight (after kStaleCombatMs)
    // with the pack still standing. That is not the pack resetting, so such a fight does not count
    // toward kMaxPackResets.
    inline bool PackFightCounts(bool packEngaged, bool standHold)
    {
        return packEngaged && !standHold;
    }

    // ---------------------------------------------------------------------------------------
    // A stand spot's hold has a bound
    // ---------------------------------------------------------------------------------------
    //
    // A leader that stands at the spot with the row's unit alive and no pull under way (no line of
    // sight to the unit from the spot, the unit beyond PullRange, an encounter that never starts)
    // would hold for ever: the walk clock covers boss and pull rows only, and an alive unit
    // exempts the step from the stuck check. Time at the spot without any pull progress - the pull
    // not in a state of its own: waiting for the party, a patrol, marking, initiating, a fight - is
    // counted, and a fight (the leader's next tick comes later than kStandIdleGapMs: the walk does
    // not run in a fight) starts it over. Past kStandIdleMaxMs the objective fails (domain
    // PullPlanning, reason ObjectiveTimeout, why stand_hold_timeout).
    //
    // 4 minutes: Novos's first phase (the one a stand spot is for) lasts 70 s at the least, until the
    // crystal handlers (spawned at 16, 32, 48 and 64 s) are dead, and its waves come every 3, 9 and
    // 30 s, so the longest lull between two fights of a working hold is well under a minute.
    constexpr uint32_t kStandIdleMaxMs = 4 * 60 * 1000;
    constexpr uint32_t kStandIdleGapMs = 15000;

    // The pull states in which nothing is under way at the spot (each of the others has a bound of
    // its own: PullPolicy, PullHoldExpired).
    inline bool StandPullIdle(PullState s)
    {
        return s == PullState::None || s == PullState::Approaching || s == PullState::Failed;
    }

    inline uint32_t AdvanceStandIdle(uint32_t idleMs, uint32_t deltaMs, bool pullIdle)
    {
        if (!pullIdle || deltaMs >= kStandIdleGapMs)
            return 0;
        return idleMs + deltaMs;
    }

    inline bool StandIdleExpired(uint32_t idleMs)
    {
        return idleMs >= kStandIdleMaxMs;
    }

    // ---------------------------------------------------------------------------------------
    // Target plan (DungeonTargetManager): primary / secondary / CC for the current fight
    // ---------------------------------------------------------------------------------------
    //
    // Deterministic and stable: a planned target keeps its slot for as long as it is a live
    // candidate, so marks don't flicker between equally good choices. Priority: units the row
    // names to kill first, boss, elite caster, caster, elite, normal; ties by distance to the
    // anchor, then id. A mob running for help and an enemy totem go before all of them.

    // A boss, required or event row whose note carries `first=<entry>[/<entry>...]` (slashes, since
    // notes live in CSV) names creatures the party kills before the row's own unit, because they
    // keep adding to the fight for as long as they live (a rift that spawns a creature every ten
    // seconds while the boss is held in his place). While one of them is alive and in the fight it
    // ranks above the boss in the target plan and a kept primary does not hold its slot against it.
    // Off unless a row asks for it. tools/validate_routes.py checks the token.
    //
    // A token that is not a list of creature entries is no list at all: a doubtful note must never
    // reorder a fight.
    enum class FirstNoteKind : uint8_t
    {
        None,       // the note has no first= token
        List,       // first=<entry>[/<entry>...]
        Malformed,  // a first= token that is not a list of entries: ignored
    };

    constexpr size_t kFirstMaxEntries = 8;

    struct FirstNote
    {
        FirstNoteKind kind = FirstNoteKind::None;
        std::vector<uint32_t> entries;

        bool Names(uint32_t entry) const
        {
            return std::find(entries.begin(), entries.end(), entry) != entries.end();
        }
    };

    inline FirstNote ParseFirstNote(std::string_view note)
    {
        FirstNote out;
        std::string_view const key = "first=";
        auto const word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        size_t at = std::string_view::npos;
        for (size_t i = note.find(key); i != std::string_view::npos; i = note.find(key, i + 1))
            if (i == 0 || !word(note[i - 1]))
            {
                at = i;
                break;
            }
        if (at == std::string_view::npos)
            return out;
        out.kind = FirstNoteKind::Malformed;
        size_t i = at + key.size();
        std::vector<uint32_t> entries;
        for (;;)
        {
            uint64_t value = 0;
            size_t digits = 0;
            for (; i < note.size() && note[i] >= '0' && note[i] <= '9' && digits < 10; ++i, ++digits)
                value = value * 10 + uint64_t(note[i] - '0');
            if (!digits || value == 0 || value > 0xFFFFFFFFull || entries.size() >= kFirstMaxEntries)
                return out;
            entries.push_back(uint32_t(value));
            if (i < note.size() && note[i] == '/')
            {
                ++i;
                continue;
            }
            break;
        }
        // the last entry ends the token: the end of the note, a space or one of ";,)"
        if (i < note.size() && note[i] != ' ' && note[i] != ';' && note[i] != ',' && note[i] != ')')
            return out;
        out.kind = FirstNoteKind::List;
        out.entries = std::move(entries);
        return out;
    }

    struct TargetCandidate
    {
        uint64_t id = 0;
        bool boss = false;
        bool caster = false;    // mana user
        bool elite = false;
        float distToAnchor = 0.0f;
        uint8_t healthPct = 100;
        bool totem = false;       // enemy totem: dies in a hit or two, and some hurt the whole party
        bool controlled = false;  // under breakable crowd control right now (a sheep, a sap, ...)
        bool ccRefused = false;   // our CC never landed on it this step - don't mark it again
        bool fleeing = false;     // running for help (flee for assistance) or fleeing: it brings a pack
        bool killFirst = false;   // the current row names its entry (`first=`) and it is in the fight
        // A bot of the party could crowd-control it with its class CC right now as far as
        // the spell check goes (PlayerbotAI::CanCastSpell; range is not required). Gates a new
        // moon only - a cooldown or a sight line is temporary, a kept moon stays.
        bool ccCastable = true;
    };

    // A new CC target must be (nearly) untouched: crowd-controlling a mob the party has already
    // half killed only stops the party from finishing it.
    constexpr uint8_t kCcMinHealthPct = 70;

    // Whether a moon that has not been crowd controlled is taken off now. The absolute ceiling
    // always ends it; the shorter grace window does not while a party bot is casting a crowd
    // control spell at the target - releasing then turns a landing CC into a kill target.
    inline bool ReleaseUnlandedMoon(bool graceExpired, bool absoluteExpired, bool ccCastInProgress)
    {
        return absoluteExpired || (graceExpired && !ccCastInProgress);
    }

    struct TargetPlan
    {
        uint64_t primary = 0;    // skull
        uint64_t secondary = 0;  // cross
        uint64_t cc = 0;         // moon - an elite, never the boss or a kill target

        bool operator==(TargetPlan const& o) const
        {
            return primary == o.primary && secondary == o.secondary && cc == o.cc;
        }
    };

    // Before a pull, the target plan takes every hostile within the pack radius of the row's lead, and
    // a boss ranks first: a boss that stands near a pack (Azjol-Nerub's Krik'thir, 18 yards from the
    // group before him) would become the pull target and the first mark of a row that is not his. A
    // boss is left out of the scan of a row that is not a boss row, unless the row is about that very
    // creature (an event row or a stand-spot row on a boss's own entry) or it already fights the
    // party (then it belongs to the fight whatever the row). Boss rows are unchanged.
    struct BossScanFacts
    {
        bool boss = false;              // the module ranks it as a boss, or it is the entry of a boss row of the route
        bool bossRow = false;           // the row being pulled is a boss row
        bool ownEntry = false;          // its entry is one of the row's own
        bool engagedWithParty = false;  // in combat and attacking the party
    };

    inline bool BossOutOfPackScan(BossScanFacts const& f)
    {
        return f.boss && !f.bossRow && !f.ownEntry && !f.engagedWithParty;
    }

    inline int TargetRank(TargetCandidate const& c)
    {
        if (c.controlled)
            return 6;  // never break a CC for a kill target while anything else is up
        // A mob running for help brings the next pack with it (flee-for-assistance can chain
        // several packs and a boss into one fight): stop it before anything else.
        if (c.fleeing)
            return -3;
        if (c.totem)
            return -2;
        if (c.killFirst)
            return -1;
        if (c.boss)
            return 0;
        if (c.caster && c.elite)
            return 1;
        if (c.caster)
            return 2;
        if (c.elite)
            return 3;
        return 4;
    }

    inline bool TargetBefore(TargetCandidate const& a, TargetCandidate const& b)
    {
        int const ra = TargetRank(a), rb = TargetRank(b);
        if (ra != rb)
            return ra < rb;
        if (a.distToAnchor != b.distToAnchor)
            return a.distToAnchor < b.distToAnchor;
        return a.id < b.id;
    }

    // During a fight, what belongs to it: units in combat within the radius of the *combat anchor*
    // (where the fight began - not wherever the tank has moved to, or a neighbouring pack slides
    // into range), plus a unit attacking a party member that the tank would go for: within the
    // pickup bound of the anchor, or with its victim next to the tank (ChaseAllowed) - a mob
    // farther out is the next group's, and the target plan does not send the party after it.
    struct FightCandidateFacts
    {
        bool inCombat = false;
        bool attackingParty = false;  // its victim is a party member
        bool fleeing = false;         // a fight member running for help within the leash radius
        float distToAnchor = 0.0f;
        float victimDistFromTank = kUnknownDist;  // the party member it is beating, from the tank
    };

    inline bool IsFightCandidate(FightCandidateFacts const& c, float radius, float leashRadius, float pickupRadius)
    {
        if (!c.inCombat)
            return false;
        if (c.fleeing || c.distToAnchor <= radius)
            return true;
        return c.attackingParty && (c.distToAnchor <= PickupBound(leashRadius, pickupRadius) ||
                                    VictimNearTank(true, c.victimDistFromTank, c.distToAnchor, leashRadius, pickupRadius));
    }

    inline TargetPlan PickTargetPlan(std::vector<TargetCandidate> const& candidates, TargetPlan const& previous,
                                     bool wantCc)
    {
        auto find = [&](uint64_t id) -> TargetCandidate const*
        {
            for (TargetCandidate const& c : candidates)
                if (c.id == id)
                    return &c;
            return nullptr;
        };
        auto best = [&](auto accept) -> uint64_t
        {
            TargetCandidate const* pick = nullptr;
            for (TargetCandidate const& c : candidates)
                if (accept(c) && (!pick || TargetBefore(c, *pick)))
                    pick = &c;
            return pick ? pick->id : 0;
        };

        TargetPlan plan;
        // CC first among the kept slots: a kept CC target must not be promoted to a kill target -
        // until it is the only enemy left; then it is released and becomes the kill target.
        TargetCandidate const* keptCc = wantCc && previous.cc ? find(previous.cc) : nullptr;
        // ccCastable gates a new moon only. CanCastSpell is false for a moment while the caster is
        // on its global cooldown or casting something else; dropping a kept moon on that would
        // release and re-mark it plan after plan. A kept moon that never lands is CheckCcMark's to
        // release.
        if (keptCc && keptCc->elite && !keptCc->boss && !keptCc->killFirst && !keptCc->ccRefused && candidates.size() > 1)
            plan.cc = keptCc->id;
        // A mob already crowd controlled (an earlier moon, a class AI's own sheep) keeps the moon
        // rather than a second mob being controlled and the first one broken.
        if (wantCc && !plan.cc && candidates.size() > 1)
            plan.cc = best([&](TargetCandidate const& c) { return c.controlled && !c.boss; });

        // A kept primary holds its slot - except against a totem or a mob running for help, which go
        // first, and against a unit the row names to kill first (a kept boss, or any other kept
        // mob, does not hold the skull while one lives).
        TargetCandidate const* keptPrimary = previous.primary ? find(previous.primary) : nullptr;
        bool const totemUp = std::any_of(candidates.begin(), candidates.end(),
                                         [&](TargetCandidate const& c) { return c.totem && c.id != plan.cc; });
        bool const fleeingUp = std::any_of(candidates.begin(), candidates.end(),
                                           [&](TargetCandidate const& c) { return c.fleeing && !c.controlled && c.id != plan.cc; });
        bool const killFirstUp = std::any_of(candidates.begin(), candidates.end(),
                                             [&](TargetCandidate const& c) { return c.killFirst && !c.controlled && c.id != plan.cc; });
        plan.primary = keptPrimary && previous.primary != plan.cc && !keptPrimary->controlled &&
                               (keptPrimary->fleeing || !fleeingUp) && (keptPrimary->totem || keptPrimary->fleeing || !totemUp) &&
                               (keptPrimary->killFirst || keptPrimary->totem || keptPrimary->fleeing || !killFirstUp)
                           ? previous.primary
                           : best([&](TargetCandidate const& c) { return c.id != plan.cc; });
        // The same for the second slot: a kill-first unit that is not the primary takes it from a kept
        // secondary that is not one (the second rift, while the first is the skull).
        bool const otherKillFirstUp = std::any_of(candidates.begin(), candidates.end(),
                                                  [&](TargetCandidate const& c)
                                                  { return c.killFirst && !c.controlled && c.id != plan.cc && c.id != plan.primary; });
        TargetCandidate const* keptSecondary = previous.secondary ? find(previous.secondary) : nullptr;
        plan.secondary = keptSecondary && previous.secondary != plan.primary && previous.secondary != plan.cc &&
                                 !keptSecondary->controlled &&
                                 (keptSecondary->killFirst || keptSecondary->totem || keptSecondary->fleeing || !otherKillFirstUp)
                             ? previous.secondary
                             : best([&](TargetCandidate const& c) { return c.id != plan.primary && c.id != plan.cc; });
        if (wantCc && !plan.cc)
        {
            // Only worth it with more than two enemies: CC the best remaining elite that is
            // neither kill target.
            uint64_t const cc = best([&](TargetCandidate const& c)
                { return c.elite && !c.boss && !c.killFirst && !c.ccRefused && c.ccCastable && c.healthPct >= kCcMinHealthPct &&
                         c.id != plan.primary && c.id != plan.secondary; });
            if (cc && candidates.size() > 2)
                plan.cc = cc;
        }
        return plan;
    }

    // ---------------------------------------------------------------------------------------
    // Recovery (DungeonRecoveryController) - problems that waiting alone may not fix
    // ---------------------------------------------------------------------------------------
    //
    // Every recovery is bounded: act, then escalate, then abort the session with a recorded
    // failure. Each reason gets its own fresh window when the reason changes (a new problem must
    // not inherit an almost-expired timeout), and the episode as a whole - as long as *some*
    // recovery problem persists - has a hard cap, so flapping between reasons can't loop forever.
    //
    // MasterUnavailable/MasterTooFar and the three persistent-wait statuses are recoveries too: a
    // dead real player who never releases, one stuck past the leash, or someone stuck
    // eating/drinking/low on mana forever must not hold a MANUAL (human-led) session open without
    // bound. For them escalation is deliberately a no-op (see the `movable` whitelist in
    // DungeonRecoveryController::Update()'s Escalate case) - waiting itself is the only "action",
    // Abort is the actual bound.
    enum class RecoveryReason : uint8_t
    {
        None,
        LeadershipLost,     // someone else is group leader now
        MemberLost,         // a living member on another map / offline
        PartyFragmented,    // a member beyond the hard range
        MemberDead,         // a party member (not the leader) dead
        MasterUnavailable,  // the real player dead, disconnected, or left the group
        MasterTooFar,       // the real player off-map or beyond the leash - distinct from the above:
                            // a different real-world situation (and fix - walk back vs. reconnect)
        PersistentWait,     // drinking/low health/low healer mana held long enough to need a bound -
                            // one shared reason: the plan treats prolonged resource waits as one
                            // category, and none of the three need their own escalation behaviour
    };

    inline char const* ToString(RecoveryReason r)
    {
        switch (r)
        {
            case RecoveryReason::None:              return "none";
            case RecoveryReason::LeadershipLost:    return "leadership_lost";
            case RecoveryReason::MemberLost:        return "member_lost";
            case RecoveryReason::PartyFragmented:   return "party_fragmented";
            case RecoveryReason::MemberDead:        return "member_dead";
            case RecoveryReason::MasterUnavailable: return "master_unavailable";
            case RecoveryReason::MasterTooFar:      return "master_too_far";
            case RecoveryReason::PersistentWait:    return "persistent_wait";
        }
        return "unknown";
    }

    enum class RecoveryStep : uint8_t
    {
        None,      // nothing to recover
        Act,       // the reason's own action (regroup, wait for a resurrection, ...)
        Escalate,  // stronger action, once (bring a bot member to the leader, ...)
        Abort,     // give up: stop the session, recorded as failed
    };

    inline char const* ToString(RecoveryStep s)
    {
        switch (s)
        {
            case RecoveryStep::None:     return "none";
            case RecoveryStep::Act:      return "act";
            case RecoveryStep::Escalate: return "escalate";
            case RecoveryStep::Abort:    return "abort";
        }
        return "unknown";
    }

    struct RecoveryPolicy
    {
        uint32_t actMs = 60000;       // RecoveryTimeoutSeconds
        uint32_t escalateMs = 60000;  // RecoveryEscalationSeconds
        // Cap for one recovery episode across reason changes: two full windows.
        uint32_t EpisodeCapMs() const { return 2u * (actMs + escalateMs); }
    };

    // A player who has left the group (online or not: a character that disconnected stays a member
    // of the group, one that left or was removed does not) has said they are done: the recovery
    // windows apply. One who only lost the connection is waited for.
    // A player too far from a leader that is not the party's position (LeaderIsReference) is no
    // wait for the player either.
    inline bool RecoveryWaitsForPlayer(RecoveryReason observed, bool sessionRequestedByPlayer, MasterFacts const& m,
                                       bool leaderReference = true)
    {
        if (m.assigned && !m.inGroup)
            return false;
        return sessionRequestedByPlayer &&
               (observed == RecoveryReason::MasterUnavailable || (observed == RecoveryReason::MasterTooFar && leaderReference));
    }

    // "The player is too far" measured from a leader that is not the party's position says nothing
    // about the player: no recovery for it (the leader's own run back has its bounds, and the
    // stall watch sees a leader that does not get back).
    inline RecoveryReason RecoveryObservedFor(RecoveryReason observed, PartyFacts const& f)
    {
        return observed == RecoveryReason::MasterTooFar && !LeaderIsReference(f) ? RecoveryReason::None : observed;
    }

    inline RecoveryStep DecidePlayerWait(uint32_t msAway)
    {
        return msAway < kPlayerWaitMaxMs ? RecoveryStep::Act : RecoveryStep::Abort;
    }

    // The same problem coming back this soon after it cleared is the same episode (a straggler
    // stuck on terrain is "caught up" each time the leader walks back, and behind again as soon as
    // the leader walks on).
    constexpr uint32_t kRecoveryRelapseMs = 90000;

    // Why the player counts as missing, for the telemetry (None while present).
    enum class AbsenceCause : uint8_t { None, Offline, Dead, LeftGroup, OtherMap, BeyondLeash };

    inline char const* ToString(AbsenceCause c)
    {
        switch (c)
        {
            case AbsenceCause::None:        return "none";
            case AbsenceCause::Offline:     return "offline";
            case AbsenceCause::Dead:        return "dead";
            case AbsenceCause::LeftGroup:   return "left_group";
            case AbsenceCause::OtherMap:    return "other_map";
            case AbsenceCause::BeyondLeash: return "beyond_leash";
        }
        return "unknown";
    }

    // The first that applies, in this order: leaving the group is the player's own decision and
    // comes before a disconnect or a death.
    inline AbsenceCause AbsenceCauseOf(PartyFacts const& f, ReadinessPolicy const& p)
    {
        MasterFacts const& m = f.master;
        if (!m.assigned)
            return AbsenceCause::None;
        if (!m.inGroup)
            return AbsenceCause::LeftGroup;
        if (!m.online)
            return AbsenceCause::Offline;
        if (!m.alive)
            return AbsenceCause::Dead;
        if (MasterTooFar(f, p))
            return m.sameMap ? AbsenceCause::BeyondLeash : AbsenceCause::OtherMap;
        return AbsenceCause::None;
    }

    // One absence of the player (dead, offline, too far, out of the group), as the guard passes see it.
    struct PlayerAbsence
    {
        uint32_t since = 0;      // away since (0 = not away)
        uint32_t backSince = 0;  // present, over consecutive passes, since (0 = not present)
        uint32_t backSeen = 0;   // the last pass that saw the player present
        AbsenceCause cause = AbsenceCause::None;  // why the player counted as missing at the last such pass
    };

    // Recovery clocks. `reasonSince` restarts whenever the reason changes; `episodeSince` only
    // when a new episode begins (no problem before). Timestamps are getMSTime()-style, compared by
    // wrap-safe differences. `subject` identifies who the recovery is about (0 = nobody specific).
    struct RecoveryTimers
    {
        RecoveryReason reason = RecoveryReason::None;
        RecoveryStep step = RecoveryStep::None;  // last step taken for the current reason
        uint32_t reasonSince = 0;
        uint32_t episodeSince = 0;
        uint64_t subject = 0;
        bool relapse = false;     // the current reason resumed a recently cleared one
        bool playerWaitEpisode = false;  // the last pass waited for the player (PlayerWaitClock)
        bool fightSeen = false;   // a fight ran while this recovery was open (RestartAfterFight)
        uint8_t fightRestarts = 0;  // how often fights restarted this recovery's clocks (kMaxFightRestarts)
        // The player's absence: kept across every recovery that opens, changes or closes, and ended
        // only by ObservePlayerPresence.
        PlayerAbsence absence;
        uint32_t awaySince = 0;  // the present player has been marked away since (0 = not marked)
        uint32_t presenceSeen = 0;  // the last pass of ObservePlayerPresence
        // Last cleared recovery, to recognise a relapse.
        RecoveryReason clearedReason = RecoveryReason::None;
        RecoveryStep clearedStep = RecoveryStep::None;
        uint32_t clearedReasonSince = 0;
        uint32_t clearedEpisodeSince = 0;
        uint64_t clearedSubject = 0;
        uint32_t clearedAt = 0;
    };

    // Whether a problem coming back soon after it cleared continues the old episode. Not for the
    // ordinary waits (eating, drinking, healing up after every fight): each is timed on its own,
    // else the clock of the first one runs across the healthy minutes between them and a short
    // later wait "exceeds" the whole window.
    inline bool RelapseContinuesEpisode(RecoveryReason r) { return r != RecoveryReason::PersistentWait; }

    // Whether an open recovery is closed while the controller may not judge it (combat, pause,
    // death, travelling). An ordinary wait is: its clock would be past the abort mark when a long
    // fight ends; it starts afresh after the fight if still needed. Every other recovery keeps its
    // clocks running, bounded by its own episode cap.
    inline bool RecoveryClosesWhenIneligible(RecoveryReason r) { return r == RecoveryReason::PersistentWait; }

    // A fight is not waiting. A recovery that stays open through a fight (a straggler that was still
    // on its way when the fight began) would otherwise be charged the fight's time: its reason
    // window and the episode cap (EpisodeCapMs, 240 s by default) run on through a 4-minute fight,
    // and whatever the first pass after it sees - the same reason or another, a healer's low mana
    // after the boss - is already past the cap and ends the run. So the clocks of an open recovery
    // start over on the first pass after a fight, and the step with them (the escalation has not
    // been tried since). The cap stays shared across a change of reason - it bounds a party that
    // flaps between reasons (a straggler, then a drink, then a straggler again) - but it measures
    // the time spent waiting, not the time spent fighting. Called on every pass of the controller,
    // eligible or not, before anything reads the clocks. Returns true on the pass that restarted them.
    //
    // The restart is bounded: a recovery whose clocks fights have restarted kMaxFightRestarts times
    // is not restarted again, and its clocks run through the next fights as they did before the
    // restart existed. Without the bound a wait that is judged by nothing else (a dead or lost member,
    // a straggler that is no bot) would be extended by every fight in between for as long as fights
    // come, and the recovery is not a state the stall watch looks at. The count ends with the
    // recovery. Three restarts cover the measured case (one fight) with room to spare.
    constexpr uint8_t kMaxFightRestarts = 3;

    inline bool IsFightState(LeadState s)
    {
        return s == LeadState::Combat || s == LeadState::BossCombat;
    }

    inline bool RestartAfterFight(RecoveryTimers& t, bool fightNow, uint32_t now)
    {
        if (t.reason == RecoveryReason::None)
        {
            t.fightSeen = false;  // nothing open: nothing to restart (a closed one resumes only as a relapse)
            t.fightRestarts = 0;
            return false;
        }
        if (fightNow)
        {
            t.fightSeen = true;
            return false;
        }
        if (!t.fightSeen)
            return false;
        t.fightSeen = false;
        if (t.fightRestarts >= kMaxFightRestarts)
            return false;
        ++t.fightRestarts;
        t.reasonSince = t.episodeSince = now ? now : 1;
        t.step = RecoveryStep::None;
        return true;
    }

    // Feed one observation (only while the controller is eligible to judge - in combat an open
    // recovery is simply kept). Returns true if the reason changed (a new recovery started); a
    // relapse of the recovery that cleared less than kRecoveryRelapseMs ago (same reason, same
    // subject) resumes its clocks and step instead of starting fresh, so it still escalates.
    inline bool ObserveRecovery(RecoveryTimers& t, RecoveryReason observed, uint32_t now, uint64_t subject = 0)
    {
        if (observed == RecoveryReason::None)
        {
            if (t.reason != RecoveryReason::None && t.playerWaitEpisode)
                t.clearedReason = RecoveryReason::None;  // a wait for the player is bounded by the absence, not resumed
            else if (t.reason != RecoveryReason::None)
            {
                t.clearedReason = t.reason;
                t.clearedStep = t.step;
                t.clearedReasonSince = t.reasonSince;
                t.clearedEpisodeSince = t.episodeSince;
                t.clearedSubject = t.subject;
                t.clearedAt = now;
            }
            t.reason = RecoveryReason::None;
            t.step = RecoveryStep::None;
            t.reasonSince = t.episodeSince = 0;
            t.subject = 0;
            t.relapse = false;
            t.playerWaitEpisode = false;  // the absence itself is not a recovery's to end
            t.fightSeen = false;
            t.fightRestarts = 0;
            return false;
        }
        // Same reason: the recovery goes on, even if the farthest member changes while it is still
        // acting (two stragglers swapping places must not keep restarting the clock). Only once it
        // has escalated (the stragglers were brought) is someone new falling behind a recovery of
        // its own - the episode cap still bounds the whole.
        if (observed == t.reason)
        {
            bool const newMember = subject && t.subject && subject != t.subject;
            if (!newMember || t.step != RecoveryStep::Escalate)
            {
                if (subject)
                    t.subject = subject;
                return false;
            }
        }
        // A recovery that got as far as the escalation and cleared did its job (the straggler was
        // brought); the same problem again is a new one with fresh windows, not the old clocks run
        // on - they would be long past the abort mark. Repeats are bounded by the straggler limits
        // (StragglerLimitHit) instead.
        bool const relapse = RelapseContinuesEpisode(observed) && t.reason == RecoveryReason::None &&
                             t.clearedReason == observed && t.clearedStep != RecoveryStep::Escalate &&
                             t.clearedSubject == subject && uint32_t(now - t.clearedAt) < kRecoveryRelapseMs;
        if (relapse)
        {
            t.reason = observed;
            t.step = t.clearedStep;
            t.reasonSince = t.clearedReasonSince;
            t.episodeSince = t.clearedEpisodeSince;
            t.subject = subject;
            t.relapse = true;
            t.clearedReason = RecoveryReason::None;
            return true;
        }
        if (t.reason == RecoveryReason::None)
            t.episodeSince = now;
        t.reason = observed;
        t.reasonSince = now;
        t.step = RecoveryStep::None;
        t.subject = subject;
        t.relapse = false;
        return true;
    }

    // What a recovery that ran out ends the run as. `player_missing` is the session's player: the
    // reasons about the master (dead, offline, left, too far) and any other reason whose subject is a
    // real player. A bot's absence or a wait for a bot's resources (a straggler, a lost or dead
    // member, a healer low on mana, a drink) is a recovery that timed out, not a missing player.
    enum class RecoveryFailure : uint8_t
    {
        InternalInvariant,  // leadership lost
        StragglerLimit,     // a bot was brought to the leader too often
        PlayerMissing,      // the session's player
        RecoveryTimeout,    // the windows ran out on a bot's reason
    };

    inline char const* ToString(RecoveryFailure f)
    {
        switch (f)
        {
            case RecoveryFailure::InternalInvariant: return "internal_invariant";
            case RecoveryFailure::StragglerLimit:    return "straggler_limit";
            case RecoveryFailure::PlayerMissing:     return "player_missing";
            case RecoveryFailure::RecoveryTimeout:   return "recovery_timeout";
        }
        return "unknown";
    }

    inline RecoveryFailure RecoveryFailureFor(RecoveryReason observed, bool stragglerLimitHit, bool subjectIsPlayer)
    {
        if (observed == RecoveryReason::LeadershipLost)
            return RecoveryFailure::InternalInvariant;
        if (stragglerLimitHit)
            return RecoveryFailure::StragglerLimit;
        if (observed == RecoveryReason::MasterUnavailable || observed == RecoveryReason::MasterTooFar || subjectIsPlayer)
            return RecoveryFailure::PlayerMissing;
        return RecoveryFailure::RecoveryTimeout;
    }

    // How often one bot is brought to the leader before the run gives up on keeping the party together:
    // on one route step (a bot that cannot follow past one spot), and in the whole run (a hard bound
    // that route progress does not reset, clearly above what the steps of a long dungeon add up to).
    constexpr uint32_t kMaxStragglerBroughtPerStep = 3;
    constexpr uint32_t kMaxStragglerBroughtPerRun = 12;

    // One bot's bring-to-the-leader count: `step` is the route step `onStep` counts for, `inRun` all
    // of them. Route progress (another step) starts the step's count over; the run's never restarts.
    struct StragglerBrought
    {
        uint32_t step = 0;
        uint32_t onStep = 0;
        uint32_t inRun = 0;
    };

    inline void CountStragglerBrought(StragglerBrought& c, uint32_t currentStep)
    {
        if (c.onStep && c.step != currentStep)
            c.onStep = 0;
        c.step = currentStep;
        ++c.onStep;
        ++c.inRun;
    }

    // The count of the step the party is on now (a count made on another step is not this step's).
    inline uint32_t StragglerBroughtOnStep(StragglerBrought const& c, uint32_t currentStep)
    {
        return c.step == currentStep ? c.onStep : 0;
    }

    enum class StragglerLimit : uint8_t
    {
        None,
        Step,  // brought kMaxStragglerBroughtPerStep times on this step
        Run,   // brought kMaxStragglerBroughtPerRun times in the run
    };

    inline char const* ToString(StragglerLimit l)
    {
        switch (l)
        {
            case StragglerLimit::None: return "none";
            case StragglerLimit::Step: return "step";
            case StragglerLimit::Run:  return "run";
        }
        return "?";
    }

    inline StragglerLimit StragglerLimitHit(StragglerBrought const& c, uint32_t currentStep)
    {
        if (c.inRun >= kMaxStragglerBroughtPerRun)
            return StragglerLimit::Run;
        if (StragglerBroughtOnStep(c, currentStep) >= kMaxStragglerBroughtPerStep)
            return StragglerLimit::Step;
        return StragglerLimit::None;
    }

    // A straggler that has not moved for this long is stuck, not slow: walking back to it only
    // ends the recovery as soon as the leader is near, and the walk on makes it fall behind again.
    constexpr uint32_t kStuckStragglerMs = 10000;
    // A straggler this long out of the recovery's view starts a new still-clock.
    constexpr uint32_t kStragglerClockStaleMs = 30000;

    inline RecoveryStep EscalateStuckStraggler(RecoveryStep step, RecoveryReason reason, uint32_t msStill)
    {
        if (step == RecoveryStep::Act && reason == RecoveryReason::PartyFragmented && msStill >= kStuckStragglerMs)
            return RecoveryStep::Escalate;
        return step;
    }

    // A player back with the party this long (online, alive, in the group, within the leash) is
    // back, whatever recovery is open meanwhile (a bot that keeps falling behind, a fight): the next
    // absence is a new wait. The minute counts only passes that saw the player: a gap of more than
    // kPlayerBackGapMs between them (a pause) starts it again.
    constexpr uint32_t kPlayerBackMs = 60000;
    constexpr uint32_t kPlayerBackGapMs = 10000;

    inline bool PlayerPresent(PartyFacts const& f, ReadinessPolicy const& p)
    {
        return f.master.assigned && !MasterUnavailable(f) && !MasterTooFar(f, p);
    }

    // What one presence pass changed: an absence started, or ended because the player was back for
    // kPlayerBackMs. `cause`: why the player counted as missing (Started: now; Ended: at the last
    // pass before it came back). `awayMs` (Ended): how long the player was away, until it came back.
    struct PresenceChange
    {
        enum class Kind : uint8_t { None, Started, Ended } kind = Kind::None;
        AbsenceCause cause = AbsenceCause::None;
        uint32_t awayMs = 0;
    };

    // Causes that do not depend on where the leader is.
    inline bool AbsenceByPlayer(AbsenceCause c)
    {
        return c == AbsenceCause::Offline || c == AbsenceCause::Dead || c == AbsenceCause::LeftGroup;
    }

    // The player's absence clock. Called on every guard pass, before the recovery controller
    // decides anything or returns early (a fight, a pause, the leader's death, a bot's run back):
    // an absence starts at the first pass that misses the player and ends only when the player has
    // been present for kPlayerBackMs. Opening, changing or closing a recovery never touches it, so
    // a wait for the player is bounded as a whole - across fights, bot reasons and reason changes.
    //
    // Offline, dead and out of the group count whatever the leader does. "On another map" and
    // "beyond the leash" are measured from the leader, so they count only while the leader is the
    // party's position (LeaderIsReference). Meanwhile - the leader dead, in the graveyard's map or
    // on its way back - the pass says nothing about the player: no absence starts, none is
    // counted as presence (the minute starts over), and an open absence is frozen: the time of
    // those passes is left out of it, so what the leader's own absence costs is never charged to the
    // player (the absence ends no earlier than 15 minutes of observed absence), and the leader's
    // own absence is bounded elsewhere (the wipe recovery's limits, the stall watch).
    // Also times the mark "away" of a present player (the stall watch's own bound).
    inline PresenceChange ObservePlayerPresence(RecoveryTimers& t, PartyFacts const& f, ReadinessPolicy const& p,
                                                uint32_t now)
    {
        PlayerAbsence& a = t.absence;
        PresenceChange change;
        uint32_t const stamp = now ? now : 1;
        uint32_t const passMs = t.presenceSeen ? stamp - t.presenceSeen : 0;
        t.presenceSeen = stamp;
        if (!f.master.assigned)  // no player owns this session
        {
            a = PlayerAbsence{};
            t.awaySince = 0;
            return change;
        }
        if (f.master.away)
        {
            if (!t.awaySince)
                t.awaySince = stamp;
        }
        else
            t.awaySince = 0;
        AbsenceCause const cause = AbsenceCauseOf(f, p);
        if (!AbsenceByPlayer(cause) && !LeaderIsReference(f))
        {
            a.backSince = a.backSeen = 0;
            if (a.since)
            {
                a.since += passMs;
                if (!a.since)
                    a.since = 1;
            }
            return change;
        }
        if (cause != AbsenceCause::None)
        {
            a.cause = cause;
            a.backSince = a.backSeen = 0;
            if (!a.since)
            {
                a.since = stamp;
                change.kind = PresenceChange::Kind::Started;
                change.cause = cause;
            }
            return change;
        }
        if (!a.since)
            return change;
        if (!a.backSince || stamp - a.backSeen > kPlayerBackGapMs)
            a.backSince = stamp;
        a.backSeen = stamp;
        if (stamp - a.backSince >= kPlayerBackMs)
        {
            change.kind = PresenceChange::Kind::Ended;
            change.cause = a.cause;
            change.awayMs = a.backSince - a.since;
            a = PlayerAbsence{};
        }
        return change;
    }

    // How long the player has been away (0 = not away), and how long a present player has been
    // marked away.
    inline uint32_t PlayerAbsentMs(RecoveryTimers const& t, uint32_t now)
    {
        return t.absence.since ? (now ? now : 1) - t.absence.since : 0;
    }
    inline uint32_t PlayerAfkMs(RecoveryTimers const& t, uint32_t now)
    {
        return t.awaySince ? (now ? now : 1) - t.awaySince : 0;
    }

    // The player wait's clock: one wait per absence of the player - across MasterUnavailable <->
    // MasterTooFar (dead, then alive at the graveyard, then on the way back) and across other
    // reasons and closed recoveries in between (a bot drinking meanwhile). When the wait gives way
    // to anything else, that reason's windows and the episode start afresh: the wait must not use
    // up the windows of what comes after it (a player online again but not yet back in the group,
    // or one who left it, gets the full windows from that moment).
    // Returns the ms the player has been away (0 while the current reason is not a wait for the
    // player).
    inline uint32_t PlayerWaitClock(RecoveryTimers& t, bool waitsForPlayer, uint32_t now)
    {
        uint32_t const stamp = now ? now : 1;
        if (!waitsForPlayer)
        {
            if (t.playerWaitEpisode)  // the wait just gave way: fresh windows for what follows
                t.reasonSince = t.episodeSince = stamp;
            t.playerWaitEpisode = false;
            return 0;
        }
        if (!t.absence.since)  // not reached while ObservePlayerPresence runs first
            t.absence.since = stamp;
        t.playerWaitEpisode = true;
        return stamp - t.absence.since;
    }

    inline RecoveryStep DecideRecovery(RecoveryReason observed, uint32_t msInReason, uint32_t msInEpisode,
                                       RecoveryPolicy const& p)
    {
        if (observed == RecoveryReason::None)
            return RecoveryStep::None;
        if (msInEpisode >= p.EpisodeCapMs())
            return RecoveryStep::Abort;  // flapping between reasons: the episode as a whole is bounded
        if (msInReason < p.actMs)
            return RecoveryStep::Act;
        if (msInReason < p.actMs + p.escalateMs)
            return RecoveryStep::Escalate;
        return RecoveryStep::Abort;
    }

    // The member a recovery for a missing healer is about when no healer is alive: the first dead
    // healer (not the leader), one in the world before one that is offline, or -1. The readiness
    // result names no offender for it, and a recovery that names nobody cannot tell that the dead
    // healer is on its way back.
    inline int FindDeadHealer(PartyFacts const& f)
    {
        int offline = -1;
        for (size_t i = 0; i < f.members.size(); ++i)
        {
            PartyMemberFacts const& m = f.members[i];
            if (m.isSelf || !m.isHealerBySpec || m.alive)
                continue;
            if (m.online)
                return int(i);
            if (offline < 0)
                offline = int(i);
        }
        return offline;
    }

    // Which recovery a readiness result calls for (LeadershipLost is observed separately).
    // `healerAlive`: for HealerUnavailable, whether the healer is alive (then it is elsewhere).
    // Escalation brings members to the leader - but not to a leader off the ground (inside the rock).
    // That wait is bounded: after kEscalationDeferMaxMs the leader is put back on its last good spot,
    // or, without one, the escalation goes ahead (an unreadable ground height under a leader that
    // stands normally must not defer it forever).
    constexpr uint32_t kEscalationDeferMaxMs = 30000;
    enum class EscalationGate : uint8_t { Escalate, Defer, LeaderToLastGood };

    // Whether the leader is off the ground (inside the rock). The map height lookup has holes - it
    // finds no ground at all in some tunnels - so a leader that stands on the navmesh is on the
    // ground whatever the height lookup says.
    inline bool LeaderOffGround(bool heightSaysOff, bool onNavmesh)
    {
        return heightSaysOff && !onNavmesh;
    }

    // The walk's "no path" fallback to an earlier route stop: only a stop at least this far away.
    // Next to the stop the walk came from, going back there loops (the path onward is missing, not
    // the way back); the forward probe search runs instead.
    constexpr float kRouteWaypointFallbackMinDistance = 40.0f;

    inline bool RouteWaypointFallbackUsable(float distToStop)
    {
        return distToStop >= kRouteWaypointFallbackMinDistance;
    }

    // ---------------------------------------------------------------------------------------
    // Drop handling: a ledge above the floor the objective is on
    // ---------------------------------------------------------------------------------------
    //
    // The navmesh has no link from a ledge down to the floor below it, so the path to an objective
    // down there ends at the edge. A player steps off; a bot never falls on its own (the server
    // applies no gravity to it), so the leader walks to the edge and jumps down to a landing point
    // on the floor below, then paths on from there. Only drops the party survives: a client takes
    // fall damage from 13.5 yd, so with a real player in the party a drop onto ground stays below
    // that. Water of kDropMinWaterDepth takes any fall; bots take no fall damage (the server only
    // applies it to a client's own fall), so a party of bots only may also drop further onto ground.
    constexpr float kDropMinHeight = 2.0f;        // lower is a step the navmesh already covers
    constexpr float kDropMaxHeight = 12.0f;       // onto ground, with a real player in the party
    constexpr float kDropMaxHeightNoFallDamage = 40.0f;  // into water, or a party of bots only
    constexpr float kDropMinWaterDepth = 2.0f;        // a bot is caught by this much water
    constexpr float kDropMinWaterDepthPlayer = 4.0f;  // a player's client swims before it touches ground
    constexpr float kDropMaxHorizontal = 6.0f;    // from the edge to the landing point
    constexpr uint32_t kDropProbeEveryMs = 3000;  // the ledge probe (up to 9 path searches) at most this often
    constexpr int kDropMaxPathProbes = 4;          // landing candidates per probe judged with path searches
    constexpr uint32_t kDropNoProgressMs = 15000;  // the walk made no progress this long: any nearby ledge counts
    constexpr float kDropMinEndGap = 5.0f;        // the path must end at least this far from the objective
    constexpr float kDropMinGain = 10.0f;         // the landing must bring the objective this much closer
    constexpr uint8_t kDropMinPartyHealthPct = 50;
    constexpr uint8_t kDropMaxAttemptsPerStep = 2;
    constexpr uint32_t kDropJumpMaxMs = 8000;     // to land
    constexpr float kDropAtPathEnd = 4.0f;        // the leader stands this close to where its path ends
    constexpr float kDropBelowArrive = 8.0f;      // a path from the landing that ends this close counts as arriving
    constexpr float kDropLandedZ = 3.0f;          // landed: within this height of the landing point
    // Members still on the ledge follow the leader down for this long after it landed: within
    // reach of its jump point, at the ledge's height and with the landing in sight.
    constexpr uint32_t kDropMemberWindowMs = 120000;
    constexpr float kDropMemberReach = 10.0f;
    constexpr float kDropMemberLevel = 3.0f;

    // A leader stuck on a step goes back to the last spot its walk made progress from only when
    // it cannot path from where it stands: off the navmesh, or with no floor under it (inside the
    // rock, on a ledge the map does not know). A leader on the navmesh whose objective simply
    // cannot be reached gains nothing from the teleport; the step fails (or is skipped) at once.
    inline bool LeaderUnstuckHelps(bool startOffMesh, bool noGround)
    {
        return startOffMesh || noGround;
    }

    // ---- the walk's stuck watch across an interruption ----
    //
    // The route walk measures a leader that makes no progress toward its step: bestDist (the closest
    // it has been), the walk attempts since, and a clock that runs while it walks (stuckTs). After
    // kWalkStuckMinAttempts attempts and `StuckSeconds` of walking without getting closer the step
    // fails, or a leader with no ground under it goes back to the last spot it made progress from
    // (`leader_unstuck`).
    //
    // That measurement belongs to walking, so a fight, a wait or a recovery is not counted into it -
    // and the clock was therefore started over each time the brain went back to Travelling. A loop
    // of interruptions that never moves the leader (a member walks back alone into a pack it cannot
    // beat, dies, is revived, is waited for, and walks again) then never lets the walk accumulate
    // the walking time it needs: dozens of fights without a kill ran for the better part of an hour
    // before the watch fired.
    //
    // Back in Travelling the measurement now carries on where it stopped, with the time away left
    // out of the clock, unless the party killed something while it was away: a kill is a change of
    // the situation, and the measurement starts over. A fight that killed nothing is no progress for
    // the watch - however long it lasted and whether or not the enemies lost health first (units
    // that evade heal up, so lost health is not a lasting change). The loop above is bounded by this:
    // the watch fires once the walks of the cycles add up to StuckSeconds (45 s by default) - the
    // time a cycle spends walking is a few seconds, about a quarter hour at the measured loop.
    constexpr uint32_t kWalkStuckMinAttempts = 5;

    inline bool WalkStuckExpired(uint32_t attempts, bool clockRunning, uint32_t walkedMs, uint32_t limitMs)
    {
        return attempts >= kWalkStuckMinAttempts && clockRunning && walkedMs >= limitMs;
    }

    enum class WalkClockAtTravel : uint8_t
    {
        Restart,  // the walk is measured afresh
        Carry,    // the measurement goes on, without the time away
    };

    inline WalkClockAtTravel DecideWalkClockAtTravel(bool killedWhileAway)
    {
        return killedWhileAway ? WalkClockAtTravel::Restart : WalkClockAtTravel::Carry;
    }

    // The clock's start moved forward by the time away. 0 is "not running" and stays so.
    inline uint32_t WalkClockAfterAway(uint32_t stuckTs, uint32_t awayMs)
    {
        if (!stuckTs)
            return 0;
        uint32_t const moved = stuckTs + awayMs;
        return moved ? moved : 1;
    }

    // The leader stands off the navmesh: a polygon near it but too far (FARFROMPOLY_START), or no
    // polygon at all - a path to the objective that finds none (NOPATH) and a one-yard path from
    // the leader's own spot that fails as well. NOPATH alone may be an objective off the mesh.
    inline bool LeaderOffMesh(bool farFromPolyStart, bool noPathToObjective, bool selfProbeFails)
    {
        return farFromPolyStart || (noPathToObjective && selfProbeFails);
    }

    // ---------------------------------------------------------------------------------------
    // Fall rescue: a party bot that falls through the world
    // ---------------------------------------------------------------------------------------
    //
    // After a wipe at the entrance a leader (and a rogue that followed it) sank from z 831 to 258
    // over about 160 seconds at an unchanged x/y, with no ground and no navmesh under it: every
    // path from there failed, the party teleported its members to the leader three times and gave
    // up. The leader_to_floor fix lifts a bot only 2.5-8 yards below a floor it can still see.
    //
    // A bot is watched on every guard pass (a real player never). It is "grounded" when it stands
    // on a floor or on the navmesh, and "exempt" while it is in water, on a transport, in flight,
    // flying, or in a jump the module itself ordered; both end the fall clock. The last spot it was
    // grounded on is its last valid position. A bot that is neither grounded nor exempt for
    // kFallMinMs, has dropped kFallMinDescent since it left the ground and is kFallMinDepth below
    // its last valid position (below where it began to fall, if it has none) is put back; in a
    // fight it must be kFallDeepDepth below, which no knockback explains. A bot that sank
    // kFallDeepDepth below its last valid position without a descent in between (placed under the
    // floor by a teleport) is put back as well. Bots only: the caller never moves a real player.
    constexpr float kFallGroundYd = 3.0f;           // a floor this close under (or over) its feet: grounded
    constexpr uint32_t kFallMinMs = 8000;           // off the ground this long, continuously
    constexpr float kFallMinDescent = 25.0f;        // and lower than where it left the ground by this
    constexpr float kFallMinDepth = 40.0f;          // and below its last valid position by this
    constexpr float kFallDeepDepth = 150.0f;        // in a fight, or without a descent: this deep
    constexpr float kFallTeleportYd = 15.0f;        // moved this far sideways between two looks: not a fall
    constexpr uint32_t kFallObserveGapMs = 8000;    // looks this far apart do not describe one fall
    constexpr uint32_t kFallRetryWindowMs = 180000; // rescues of one bot within this count together
    constexpr uint8_t kFallMaxRescues = 3;          // ... and a bot that needs a fourth is left alone

    struct FallWatch
    {
        bool seen = false;       // a last look exists (mapId, x, y, z, obsTs)
        uint32_t mapId = 0;
        float x = 0.f, y = 0.f, z = 0.f;
        uint32_t obsTs = 0;
        bool refValid = false;   // the last valid position: where it last stood on the ground
        float refX = 0.f, refY = 0.f, refZ = 0.f;
        bool offGround = false;  // neither grounded nor exempt since offGroundTs
        uint32_t offGroundTs = 0;
        float offGroundZ = 0.f;
        uint8_t rescues = 0;     // rescues within the retry window
        uint32_t rescueTs = 0;   // the last one
        bool gaveUp = false;     // told once that the rescues ran out
    };

    struct FallLook
    {
        uint32_t mapId = 0;
        float x = 0.f, y = 0.f, z = 0.f;
        bool alive = true;
        bool grounded = false;   // on a floor, or on the navmesh
        bool exempt = false;     // water, transport, flight, flying, a jump of the module's own
        bool inCombat = false;
    };

    inline bool FallRescueDue(uint32_t msOffGround, float descent, float depth, bool inCombat)
    {
        if (msOffGround < kFallMinMs)
            return false;
        if (depth >= kFallDeepDepth)
            return true;
        return !inCombat && descent >= kFallMinDescent && depth >= kFallMinDepth;
    }

    // One look at a watched bot. True when it is to be put back. A teleport (another map, or far
    // to the side) and a long gap between looks start the watch over; the last valid position is
    // only ever a spot the bot stood on the ground, except that a bot placed somewhere by a
    // teleport that is grounded there makes that spot its valid position at once.
    inline bool ObserveFall(FallWatch& w, FallLook const& o, uint32_t now)
    {
        if (w.rescues && w.rescueTs && now - w.rescueTs > kFallRetryWindowMs)
        {
            w.rescues = 0;
            w.gaveUp = false;
        }
        bool const jumped = w.seen && (o.mapId != w.mapId || std::hypot(o.x - w.x, o.y - w.y) > kFallTeleportYd);
        bool const gap = w.seen && now - w.obsTs > kFallObserveGapMs;
        if (!w.seen || jumped || gap || !o.alive)
        {
            w.offGround = false;
            if (jumped || !o.alive || o.mapId != w.mapId)
                w.refValid = false;
        }
        w.seen = true;
        w.mapId = o.mapId;
        w.x = o.x;
        w.y = o.y;
        w.z = o.z;
        w.obsTs = now;
        if (!o.alive)
            return false;
        if (o.grounded)
        {
            w.refValid = true;
            w.refX = o.x;
            w.refY = o.y;
            w.refZ = o.z;
            w.offGround = false;
            return false;
        }
        if (o.exempt)
        {
            w.offGround = false;
            return false;
        }
        if (!w.offGround)
        {
            w.offGround = true;
            w.offGroundTs = now;
            w.offGroundZ = o.z;
        }
        float const descent = w.offGroundZ - o.z;
        float const depth = w.refValid ? w.refZ - o.z : descent;
        return FallRescueDue(now - w.offGroundTs, descent, depth, o.inCombat);
    }

    // Where a bot that fell is put back: next to the leader when the leader stands on the ground
    // (a member), else on its own last valid position, else at the entrance. A bot that was put
    // back and fell again within the retry window goes to the entrance (a member still to the
    // leader while it stands on the ground), and one that needs more
    // than kFallMaxRescues of them in the window is left to the recovery's own limits.
    enum class FallTarget : uint8_t { Leader, LastValid, Entrance, GiveUp };

    inline FallTarget DecideFallTarget(bool isLeader, bool leaderGrounded, bool refValid, bool haveEntrance,
                                       uint8_t rescuesInWindow)
    {
        if (rescuesInWindow >= kFallMaxRescues)
            return FallTarget::GiveUp;
        if (!isLeader && leaderGrounded)
            return FallTarget::Leader;
        if (rescuesInWindow >= 1 && haveEntrance)
            return FallTarget::Entrance;
        if (refValid)
            return FallTarget::LastValid;
        return haveEntrance ? FallTarget::Entrance : FallTarget::GiveUp;
    }

    inline char const* ToString(FallTarget t)
    {
        switch (t)
        {
            case FallTarget::Leader:    return "leader";
            case FallTarget::LastValid: return "last_valid";
            case FallTarget::Entrance:  return "entrance";
            case FallTarget::GiveUp:    return "give_up";
        }
        return "unknown";
    }

    // The watch records a rescue: it starts over at the new place.
    inline void FallRescued(FallWatch& w, uint32_t now)
    {
        w.seen = false;
        w.offGround = false;
        w.refValid = false;  // grounded where it was put, or not
        w.rescues = uint8_t(w.rescues + 1);
        w.rescueTs = now;
    }

    // The bearing the next ledge probe starts from: where the last one ran out of path searches
    // before judging it (a bearing can spend several on walkable steps), otherwise the objective's.
    inline uint8_t NextDropProbeOffset(bool found, bool outOfProbes, int bearingOutOfProbes)
    {
        return (found || !outOfProbes) ? 0 : uint8_t(((bearingOutOfProbes % 12) + 12) % 12);
    }

    struct DropFacts
    {
        bool pathEndsShort = false;     // the path to the objective ends short of it (no link down)
        float endGap = 0.f;             // from the leader (at the path's end) to the objective
        float edgeAboveObjective = 0.f; // edge height minus objective height
        bool landingFound = false;      // a floor point below the edge
        float fallHeight = 0.f;
        bool landingInWater = false;    // deep enough water over the floor there (DropWaterIsDeep)
        bool fallDamageInParty = true;  // someone in the party takes fall damage (a real player or a self-bot)
        float horizontal = 0.f;
        bool landingInSight = false;    // nothing solid between the edge and the landing point
        bool landingOnMesh = false;     // the landing point is on the navmesh
        float gain = 0.f;               // objective distance from the edge minus from the landing's path end
        bool belowComplete = false;     // the path from the landing reaches the objective
        bool connectedBack = false;     // the landing's floor is linked to the edge, or that is not ruled out
        uint8_t partyMinHealthPct = 100;  // lowest health of the living party members
        uint8_t attemptsOnStep = 0;
    };

    enum class DropVerdict : uint8_t
    {
        Drop,
        NotNeeded,      // the path reaches the objective, or the objective is not below the edge
        OutOfAttempts,
        PartyHurt,
        NoLanding,
        TooHigh,
        TooFar,
        NotInSight,
        OffMesh,
        Connected,      // the two floors are linked: the walk will find the way down
        BelowIncomplete,
        NoGain
    };

    inline char const* ToString(DropVerdict v)
    {
        switch (v)
        {
            case DropVerdict::Drop:          return "drop";
            case DropVerdict::NotNeeded:     return "not_needed";
            case DropVerdict::OutOfAttempts: return "out_of_attempts";
            case DropVerdict::PartyHurt:     return "party_hurt";
            case DropVerdict::NoLanding:     return "no_landing";
            case DropVerdict::TooHigh:       return "too_high";
            case DropVerdict::TooFar:        return "too_far";
            case DropVerdict::NotInSight:    return "not_in_sight";
            case DropVerdict::OffMesh:       return "off_mesh";
            case DropVerdict::Connected:     return "connected";
            case DropVerdict::BelowIncomplete: return "below_incomplete";
            case DropVerdict::NoGain:        return "no_gain";
        }
        return "unknown";
    }

    inline float DropMaxHeight(bool intoWater, bool fallDamageInParty)
    {
        return intoWater || !fallDamageInParty ? kDropMaxHeightNoFallDamage : kDropMaxHeight;
    }

    inline bool DropWaterIsDeep(float depth, bool fallDamageInParty)
    {
        return depth >= (fallDamageInParty ? kDropMinWaterDepthPlayer : kDropMinWaterDepth);
    }

    // Whether the floor below is ruled out as linked to the edge, from a path searched from the
    // landing back up to the edge: no path at all, or a partial one that stops below the edge
    // (the closest the lower floor gets). A complete path is a link; any other partial path may be
    // a long link Detour ran out of nodes on, which is not ruled out.
    inline bool DropFloorsSeparate(bool backNoPath, bool backIncomplete, float endToEdge2D, float endBelowEdge)
    {
        if (backNoPath)
            return true;
        return backIncomplete && endBelowEdge >= kDropMinHeight && endToEdge2D <= kDropMaxHorizontal + 2.0f;
    }

    // Where the walk stands at the end of what the navmesh offers toward the objective: no path at
    // all (a hole in the mesh; the path generator then returns a straight shortcut that "ends" at
    // the objective), a partial path that ends where the leader stands, or a partial path the walk
    // keeps failing to make progress on.
    inline bool DropPathEndsShort(bool noPath, bool incomplete, float leaderToPathEnd2D, uint32_t msWithoutProgress)
    {
        if (noPath)
            return true;
        return incomplete && (leaderToPathEnd2D <= kDropAtPathEnd || msWithoutProgress >= kDropNoProgressMs);
    }

    // The mesh ends under the leader's feet. The core's path search, given a partial path of one
    // polygon when the start is at the polygon's nearest point to the destination, "appends the end
    // position": it returns two points, the start and the requested destination, and calls it a
    // partial path. Followed as a spline it is a straight line to the destination. Over ground that
    // is how a missing bridge or a gap in the mesh is crossed, and routes rely on it (a path
    // anchor 60 yards away over a bridge). Over a shaft it is a line through the air: the party
    // sinks, stops in the middle of it and never lands. The line is told apart by the floor under
    // its first stretch: sampled every kAirProbeStepYd along its first kAirProbeLenYd, a sample is air when
    // a floor exists below it and lies more than kAirDeepYd down (searched up to kAirSearchYd). No floor at all
    // means the point is inside rock, and a line through rock is walked as before. A run of
    // kAirUnsupportedSamples air points hangs. The rule is made only in a dungeon whose route has an authored
    // jump (`drop=`): every other dungeon walks exactly as it did without it (AirRuleApplies).
    // A hop of kAirPathMinYd or less (a ledge, a gap) is left to the staged drop and the stuck logic.
    constexpr float kAirPathMinYd = 40.0f;      // start to destination: a shorter line is never judged
    constexpr float kAirPathEndYd = 1.5f;       // the partial path's end is the destination within this
    constexpr float kAirProbeStepYd = 4.0f;
    constexpr float kAirProbeLenYd = 40.0f;
    constexpr float kAirDeepYd = 150.0f;        // a floor this far down or deeper under a point: it is in the air
    constexpr float kAirSearchYd = 700.0f;      // how far down the floor is looked for
    constexpr int kAirUnsupportedSamples = 3;
    constexpr uint32_t kMeshEndHoldMs = 10000;  // the party stands at the end of the mesh this long

    // The shape of the case: a partial path of two points that ends at the destination.
    inline bool PathIsStraightToDest(bool incomplete, size_t pointCount, float actualEndToDest, float startToDest)
    {
        return incomplete && pointCount == 2 && actualEndToDest <= kAirPathEndYd && startToDest > kAirPathMinYd;
    }
    // One sample of the line: air when a floor exists below it and is more than kAirDeepYd down. No floor
    // below at all is rock (or a hole in the data), not air.
    inline bool AirSample(bool floorFound, float yardsToFloor)
    {
        return floorFound && yardsToFloor > kAirDeepYd;
    }
    // Whether a line hangs in the air: the longest run of air samples.
    inline bool LineHangsInAir(int longestAirRun)
    {
        return longestAirRun >= kAirUnsupportedSamples;
    }
    // The rule is made in a dungeon whose route has an authored jump only.
    inline bool AirRuleApplies(bool routeHasJump)
    {
        return routeHasJump;
    }

    enum class MeshEndVerdict : uint8_t
    {
        Hold,    // keep standing: the staged drop gets its tries
        GiveUp,  // end the objective
    };

    inline char const* ToString(MeshEndVerdict v)
    {
        return v == MeshEndVerdict::Hold ? "hold" : "give_up";
    }

    // At the end of the mesh with no way on, no path anywhere else: hold for a bounded time so a drop
    // (which probes every few seconds) can start, then give the objective up.
    inline MeshEndVerdict DecideMeshEnd(uint32_t msAtEnd)
    {
        return msAtEnd >= kMeshEndHoldMs ? MeshEndVerdict::GiveUp : MeshEndVerdict::Hold;
    }

    inline DropVerdict DecideDrop(DropFacts const& f)
    {
        if (!f.pathEndsShort || f.endGap < kDropMinEndGap || f.edgeAboveObjective < kDropMinHeight)
            return DropVerdict::NotNeeded;
        if (f.attemptsOnStep >= kDropMaxAttemptsPerStep)
            return DropVerdict::OutOfAttempts;
        if (f.partyMinHealthPct < kDropMinPartyHealthPct)
            return DropVerdict::PartyHurt;
        if (!f.landingFound || f.fallHeight < kDropMinHeight)
            return DropVerdict::NoLanding;
        if (f.fallHeight > DropMaxHeight(f.landingInWater, f.fallDamageInParty))
            return DropVerdict::TooHigh;
        if (f.horizontal > kDropMaxHorizontal)
            return DropVerdict::TooFar;
        if (!f.landingInSight)
            return DropVerdict::NotInSight;
        if (!f.landingOnMesh)
            return DropVerdict::OffMesh;
        if (f.connectedBack)
            return DropVerdict::Connected;
        if (!f.belowComplete)
            return DropVerdict::BelowIncomplete;
        if (f.gain < kDropMinGain)
            return DropVerdict::NoGain;
        return DropVerdict::Drop;
    }

    // Of two landing candidates: a drop wins; otherwise the refusal that got further through the
    // checks (DecideDrop checks in enum order) is the one worth reporting.
    inline bool PreferDropCandidate(DropVerdict current, DropVerdict candidate)
    {
        if (current == DropVerdict::Drop)
            return false;
        return candidate == DropVerdict::Drop || uint8_t(candidate) > uint8_t(current);
    }

    // A member still above the landing (by more than a step) and within reach of the edge the
    // leader dropped from, while that drop is recent, follows it down.
    inline bool MemberFollowsDrop(uint32_t msSinceDrop, float memberAboveLanding, float memberToEdge2D,
                                  float memberLevelToEdge)
    {
        return msSinceDrop <= kDropMemberWindowMs && memberAboveLanding >= kDropMinHeight &&
               memberToEdge2D <= kDropMemberReach && std::fabs(memberLevelToEdge) <= kDropMemberLevel;
    }

    // ---------------------------------------------------------------------------------------
    // An authored jump: one route step whose way on is a jump
    // ---------------------------------------------------------------------------------------
    //
    // Some dungeons have no walkable way on, and the game's own way is a jump (Azjol-Nerub: from the
    // web layers into the lake under them, a fall of over 350 yards that ends in deep water). A path
    // anchor row whose note carries `drop=<x>/<y>/<z>` names the landing; the row's own position is the
    // take-off. The staged drop's limits (a fall of 12 or 40 yards, a landing 6 yards away) do not apply
    // to such a step, and nothing of this applies to a row without the token.
    //
    // The party gathers at the take-off (alive, out of combat, healed, together), then its bots go
    // down one after another, the tank first. The module never moves a real player: when one is in
    // the party the leader says in chat where the way goes, the bots jump and wait below by the
    // party's own waiting rules until the player has followed; a player who jumps first brings the
    // bots after him.
    enum class JumpPhase : uint8_t
    {
        None,
        Gather,   // the leader stands at the take-off; the party comes together
        Jumping,  // the bots go down one after another
        Done,     // everyone who could go has gone
    };

    inline char const* ToString(JumpPhase p)
    {
        switch (p)
        {
            case JumpPhase::None:    return "none";
            case JumpPhase::Gather:  return "gather";
            case JumpPhase::Jumping: return "jumping";
            case JumpPhase::Done:    return "done";
        }
        return "unknown";
    }

    constexpr float kJumpMinFallYd = 100.0f;      // a drop is a jump step from this height down (tools/validate_routes.py)
    constexpr float kJumpMaxHorizontalYd = 30.0f;  // take-off to landing, sideways
    constexpr float kJumpAtEdgeYd = 8.0f;          // a member is at the edge within this (flat) of the take-off
    constexpr float kJumpEdgeLevelYd = 6.0f;       // ... and within this of its height
    constexpr float kJumpPlayerNearYd = 30.0f;     // a real player this close to the edge is gathered
    constexpr uint8_t kJumpMinHealthPct = 80;
    constexpr uint32_t kJumpGatherMaxMs = 180000;  // the party goes without a member who has not come by then
    constexpr uint32_t kJumpTurnMaxMs = 30000;     // a jumper whose turn it is and who is not at the edge is passed over
    constexpr uint32_t kJumpSpacingMs = 2500;      // between the take-offs of two jumpers
    constexpr uint32_t kJumpFlightMaxMs = 20000;   // a jumper not down by then is put on the landing (a bot only)
    constexpr uint32_t kJumpMarkerMaxMs = 120000;  // the leader stays at the hole this long for a real player who has not jumped
    constexpr float kJumpBelowYd = 40.0f;          // within this above the landing is below the drop
    constexpr float kJumpLandedAboveYd = 6.0f;     // landed: not more than this above the landing ...
    constexpr float kJumpLandedBelowYd = 16.0f;    // ... and not more than this below (it sinks in deep water)
    constexpr float kJumpPlayerDropYd = 15.0f;     // a player this far under the take-off has jumped
    constexpr float kJumpPlayerReachYd = 60.0f;    // ... within this (flat) of it
    // The spline of a jump lasts for its length over this speed: the core caps a spline at 28 yards a second, so
    // 357 yards take about 12.8 seconds.
    constexpr float kJumpSpeedXY = 28.0f;
    constexpr float kJumpSpeedZ = 5.0f;

    // `drop=<x>/<y>/<z>` in a path anchor's note.
    inline StandNote ParseDropNote(std::string_view note)
    {
        return ParsePositionToken(note, "drop=");
    }

    // Where a jump step may be, offline (tools/validate_routes.py holds the same limits).
    enum class DropPlacement : uint8_t
    {
        Ok,
        OutOfWorld,
        TooShort,   // the fall is below kJumpMinFallYd
        TooWide,    // the landing is more than kJumpMaxHorizontalYd from the take-off
    };

    inline char const* ToString(DropPlacement p)
    {
        switch (p)
        {
            case DropPlacement::Ok:         return "ok";
            case DropPlacement::OutOfWorld: return "out_of_world";
            case DropPlacement::TooShort:   return "too_short";
            case DropPlacement::TooWide:    return "too_wide";
        }
        return "unknown";
    }

    inline DropPlacement CheckDropPlacement(float ox, float oy, float oz, float lx, float ly, float lz)
    {
        if (std::fabs(lx) > kWorldLimitYd || std::fabs(ly) > kWorldLimitYd || std::fabs(lz) > kWorldLimitYd)
            return DropPlacement::OutOfWorld;
        if (oz - lz < kJumpMinFallYd)
            return DropPlacement::TooShort;
        if (std::hypot(lx - ox, ly - oy) > kJumpMaxHorizontalYd)
            return DropPlacement::TooWide;
        return DropPlacement::Ok;
    }

    // Below the drop: no higher above the landing than kJumpBelowYd.
    inline bool BelowDrop(float z, float landingZ)
    {
        return z <= landingZ + kJumpBelowYd;
    }

    inline bool JumpLanded(float z, float landingZ)
    {
        return z <= landingZ + kJumpLandedAboveYd && z >= landingZ - kJumpLandedBelowYd;
    }

    // In the air on the authored jump: sent down not longer ago than the flight's bound (and its margin) and not yet
    // on the landing. The one condition every stop, clear and hold on a bot looks at before it touches a member of a
    // jump (DungeonLead::JumpAirborne); a bot that has landed, or whose flight bound is over, is an ordinary bot.
    constexpr uint32_t kJumpFlightMarginMs = 2000;
    inline bool JumpAirborne(bool sent, uint32_t msSinceSent, float z, float landingZ)
    {
        return sent && msSinceSent < kJumpFlightMaxMs + kJumpFlightMarginMs && !JumpLanded(z, landingZ);
    }

    // A real player has jumped when it is well under the take-off and still near it (flat).
    inline bool PlayerHasJumped(float playerZ, float playerFlatToTakeoff, float takeoffZ)
    {
        return playerZ <= takeoffZ - kJumpPlayerDropYd && playerFlatToTakeoff <= kJumpPlayerReachYd;
    }

    // At the edge: near the take-off, at its height.
    inline bool AtJumpEdge(float flatToTakeoff, float zAboveTakeoff)
    {
        return flatToTakeoff <= kJumpAtEdgeYd && std::fabs(zAboveTakeoff) <= kJumpEdgeLevelYd;
    }

    // A member stays below when the leader is above (a bot revived or brought below while the leader
    // walks the way in again): the party's waiting rules and the run back leave it where it is.
    inline bool MemberStaysBelow(float memberZ, float leaderZ, float landingZ)
    {
        return BelowDrop(memberZ, landingZ) && !BelowDrop(leaderZ, landingZ);
    }

    // A member above the drop whose leader is below it takes the jump itself: it walks to the take-off.
    inline bool RunBackNeedsJump(float memberZ, float leaderZ, float landingZ)
    {
        return !BelowDrop(memberZ, landingZ) && BelowDrop(leaderZ, landingZ);
    }

    struct JumpGatherFacts
    {
        bool playerJumped = false;     // a real player of the party has already gone down
        bool anyInCombat = false;
        uint8_t minHealthPct = 100;    // of the living members that are above the drop
        uint8_t botsNotAtEdge = 0;     // living bots above the drop that are not at the edge yet
        uint8_t deadAbove = 0;         // dead members of the party that are above the drop (they come back on foot)
        uint8_t playersAway = 0;       // living real players above the drop, not near the edge
        bool anyEating = false;        // a living member above the drop eats or drinks
        bool leaderAtEdge = true;      // the leader stands at the take-off (the jumps are made from there)
        uint32_t msGathering = 0;
    };

    enum class JumpGather : uint8_t
    {
        Wait,
        Go,             // everyone is here
        GoPlayerJumped, // a real player went first: the bots follow
        GoTimeout,      // the wait is over: the party goes without who is missing
    };

    inline char const* ToString(JumpGather g)
    {
        switch (g)
        {
            case JumpGather::Wait:           return "wait";
            case JumpGather::Go:             return "go";
            case JumpGather::GoPlayerJumped: return "player_jumped";
            case JumpGather::GoTimeout:      return "timeout";
        }
        return "unknown";
    }

    inline JumpGather DecideJumpGather(JumpGatherFacts const& f)
    {
        if (f.anyInCombat || !f.leaderAtEdge)
            return JumpGather::Wait;  // a leader away from the edge goes back to it first: nothing starts without it
        if (f.playerJumped)
        {
            // the party goes after him, hurt or not: it is the way on - once its bots are at the edge, or
            // after a turn's wait
            return !f.botsNotAtEdge || f.msGathering >= kJumpTurnMaxMs ? JumpGather::GoPlayerJumped : JumpGather::Wait;
        }
        // a member at his meal is waited for like one not at the edge (the 3 minutes bound it): the jump would cut it off
        bool const together = !f.botsNotAtEdge && !f.deadAbove && !f.playersAway && !f.anyEating;
        if (together && f.minHealthPct >= kJumpMinHealthPct)
            return JumpGather::Go;
        return f.msGathering >= kJumpGatherMaxMs ? JumpGather::GoTimeout : JumpGather::Wait;
    }

    // Nothing new starts on the authored jump while the session is paused, on the hold for its player, or while its
    // player (the master that started it) is dead, offline or out of the party: the gather does not end and no bot
    // is sent. A jump that is in the air goes on. The wait is the normal player rule's (15 minutes) to bound, and the
    // gather's own clock does not run during it. Bot-only sessions have no master and no player hold: never held.
    // Two things do not wait for the player, but a pause is always obeyed: a master who lies dead below the drop (the
    // way to him is the jump), and the leader's turn while a bot that is down is fighting (it goes to help).
    // Once the leader is down or in the air the rest of the bots follow it: the player is not waited for any more (a
    // pause still holds) - a leader that went first (a master gone from the group is not seen, so the tank's turn
    // came first) must not leave the bots above held for the whole wait.
    inline bool JumpStartHeld(bool paused, bool playerHold, bool masterUnavailable, bool masterDeadBelow = false,
                              bool leaderToFightBelow = false, bool leaderDown = false)
    {
        if (paused)
            return true;
        return (playerHold || masterUnavailable) && !masterDeadBelow && !leaderToFightBelow && !leaderDown;
    }

    // A member's own flight on the jump, as the gate of its actions keeps it (DungeonLead::PublishJumpFlight): alive,
    // sent down, within the flight's bound and margin, not yet on the landing. It ends by itself at the landing, at the
    // bound and at the member's death - a session that ends or a leader that dies in between cannot keep it.
    inline bool JumpFlightLive(bool alive, uint32_t msSinceSent, float z, float landingZ)
    {
        return alive && JumpAirborne(true, msSinceSent, z, landingZ);
    }

    // The recovery stands by while the party goes down the jump, except for the player rule: with the start held for
    // the master, a missing player (and only that) is observed, so that the 15-minute bound ends the run with his
    // reason. Everything the recovery moves anybody for (stragglers, cut off members) stays unseen then.
    inline RecoveryReason JumpRecoveryObserved(bool jumping, RecoveryReason observed)
    {
        if (!jumping || observed == RecoveryReason::MasterUnavailable || observed == RecoveryReason::MasterTooFar)
            return observed;
        return RecoveryReason::None;
    }

    // The gather's own wait (kJumpGatherMaxMs) counts only while the leader is at the edge and nothing holds it.
    inline bool JumpGatherClockRuns(bool leaderAtEdge, bool startHeld)
    {
        return leaderAtEdge && !startHeld;
    }

    // One bot of the party, as the jump order sees it.
    struct JumpMember
    {
        bool tank = false;
        bool leader = false;
        bool alive = false;
        bool below = false;   // already down
        bool atEdge = false;
        bool sent = false;    // has jumped (or been passed over)
    };

    // Whose turn it is: the tank first, then the others in the party's order, the leader after them when it is not
    // the tank - and always last with `leaderLast` (a real player is in the party: the leader stays at the hole
    // that he is to jump through until the bots are down). -1: nobody can go yet - the one whose turn it is is
    // not at the edge (`waitingFor` is its index), or every bot has gone.
    inline int NextJumper(std::vector<JumpMember> const& m, int& waitingFor, bool leaderLast = false)
    {
        waitingFor = -1;
        for (int pass = 0; pass < 3; ++pass)
            for (size_t i = 0; i < m.size(); ++i)
            {
                bool const inPass = pass == 0   ? (m[i].tank && !(leaderLast && m[i].leader))
                                    : pass == 1 ? (!m[i].tank && !m[i].leader)
                                                : (m[i].leader && (leaderLast || !m[i].tank));
                if (!inPass || m[i].sent || !m[i].alive || m[i].below)
                    continue;
                if (m[i].atEdge)
                    return int(i);
                waitingFor = int(i);
                return -1;
            }
        return -1;
    }

    // The leader marks the hole for a real player who is still above: it leaves when he has gone down (or is dead or
    // gone), or after kJumpMarkerMaxMs.
    inline bool LeaderMayJump(bool realPlayerAbove, uint32_t msWaited)
    {
        return !realPlayerAbove || msWaited >= kJumpMarkerMaxMs;
    }

    // The next take-off may follow the last one: after the spacing, once the last jumper is down - or
    // the flight's bound is over.
    inline bool JumpTurnReady(uint32_t msSinceLastJump, bool lastLanded)
    {
        if (msSinceLastJump < kJumpSpacingMs)
            return false;
        return lastLanded || msSinceLastJump >= kJumpFlightMaxMs;
    }

    // A member of the party that is left out of the party's facts (readiness, cohesion, recovery): alive, on the
    // map, below the drop while the leader is above it. A bot or a real player alike: a living member on the
    // other side of 350 yd of air is no straggler to wait for or to bring.
    inline bool MemberLeftOut(bool alive, bool sameMap, float memberZ, float leaderZ, float landingZ)
    {
        return alive && sameMap && MemberStaysBelow(memberZ, leaderZ, landingZ);
    }

    // Whether a party bot's own follow is held (RunBackGate::jumpHold): on the other side of the drop from the
    // leader always (a follow walks a straight line to its target, and across the drop that is a line through the
    // air); while the order runs, when the leader is below already or the bot is at the edge, waiting its turn. A
    // bot that is still on its way to the edge while the leader is above follows the leader there.
    // `leaderInFlight`: the leader is in the air on its jump (above the drop's cut-off for most of its 13 seconds): to a
    // bot that follows it, it is as gone as one below.
    inline bool MemberHeldByJump(bool orderRuns, bool atEdge, bool leaderBelow, bool memberBelow, bool leaderInFlight = false)
    {
        return memberBelow != leaderBelow || (orderRuns && (leaderBelow || leaderInFlight || atEdge));
    }

    // A held bot that is not in flight loses the follow movement the core runs on its own (the follow action
    // is only one way it follows): it is cleared and the bot stops.
    inline bool ClearsFollowGenerator(bool held, bool inFlight, bool followGeneratorActive)
    {
        return held && !inFlight && followGeneratorActive;
    }

    // The follow action of the leader: held by the jump (also in a fight - 350 yd of air), by the dead player's hold, or
    // while it prepares a pull. The follow runs whenever nothing else does: it took a leader that stood at its spot back
    // to its master behind it, out of reach of the pack, and the pull ran out of time.
    inline bool LeaderFollowBlocked(bool jumpHold, bool deadPlayerHolding, bool inCombat, bool preparesPull)
    {
        return jumpHold || HoldBlocksFollow(deadPlayerHolding, inCombat) || (preparesPull && !inCombat);
    }

    // The leader's walk on after the jump: the step is done once the leader is below the drop and the
    // order has run its course (not while a bot is still to go).
    inline bool JumpStepFinished(JumpPhase phase, bool leaderBelow)
    {
        return leaderBelow && phase != JumpPhase::Jumping;
    }

    inline EscalationGate DecideEscalationGate(bool leaderOffGround, uint32_t msDeferred, bool haveLastGood)
    {
        if (!leaderOffGround)
            return EscalationGate::Escalate;
        if (msDeferred < kEscalationDeferMaxMs)
            return EscalationGate::Defer;
        return haveLastGood ? EscalationGate::LeaderToLastGood : EscalationGate::Escalate;
    }

    // ---------------------------------------------------------------------------------------
    // Bringing a member to the leader: not into enemies
    // ---------------------------------------------------------------------------------------
    //
    // The escalation of a lost bot (or a straggler) puts it on the leader's spot. When an enemy that does not
    // fight the party can get at the spot (a pack the leader is about to pull and whose aggro reaches the spot, a
    // patrol, a group that fights something else), the member arrives alone at the far end of the party's fight,
    // draws the group and dies within seconds - a revived healer over and over. The escalation holds while such an
    // enemy is near the spot and brings the member once the spot is clear. It does not hold for a fight of the
    // party (the member is wanted there), and it does not hold for long: after kBringSpotWaitMaxMs the member is
    // brought as before. The hold never moves the recovery's own clocks and uses only the time left before the abort
    // (kBringAbortMarginMs): when the abort is due, or about to be, the member is brought at once.
    //
    // What counts as a danger (BringSpotDanger), as the core sees it:
    //  - in combat already (with something else than the party): it takes in whatever comes near, so within
    //    kBringSpotCombatYd of the spot;
    //  - not in combat and awake: the member is aggroed when it stands inside the creature's own aggro distance
    //    for that member (Creature::GetAttackDistance) and the creature has a line of sight to the spot;
    //  - asleep: only a few yards (kBringSpotSleepYd);
    // so a group 25 yards off that cannot see the spot, or sleeps, or whose aggro does not reach it, never holds.
    constexpr float kBringSpotScanYd = 50.0f;       // the widest aggro distance looked at
    constexpr float kBringSpotCombatYd = 30.0f;
    constexpr float kBringSpotSleepYd = 5.0f;
    constexpr uint32_t kBringSpotWaitMaxMs = 30000;
    // The hold only uses the time that is left before the recovery's abort: once less than this is left (the ticks
    // come well inside it), or the abort is due already, the member is brought at once. The abort is then the
    // fallback after the bring, not instead of it.
    constexpr uint32_t kBringAbortMarginMs = 5000;

    // One creature near the spot: whether it is a danger to a member that arrives there.
    struct BringSpotUnit
    {
        bool alive = false;
        bool hostile = false;       // hostile to the member and attackable by it, a real enemy (no pet, totem, critter, trigger)
        bool fightsParty = false;   // it is attacking a member of the party, or a member is attacking it
        bool inCombat = false;
        bool asleep = false;        // asleep, stunned or otherwise not looking for anything to attack
        bool lineOfSight = false;   // it has a line of sight to the spot
        float heightDiff = 0.0f;    // its height above the spot (negative: below)
        float dist = 0.0f;          // from the spot, 3D
        float attackDist = 0.0f;    // its own aggro distance against the member
    };

    inline bool BringSpotDanger(BringSpotUnit const& u)
    {
        if (!u.alive || !u.hostile || u.fightsParty || !EnemyOnLeaderFloor(u.heightDiff))
            return false;
        if (u.inCombat)
            return u.dist <= kBringSpotCombatYd;
        if (u.asleep)
            return u.dist <= kBringSpotSleepYd;
        return u.lineOfSight && u.dist <= u.attackDist && u.dist <= kBringSpotScanYd;
    }

    enum class BringSpotVerdict : uint8_t
    {
        Bring,  // put the member there
        Hold,   // the spot is not clear: look again next tick
    };

    // The ms the recovery has left before its abort (the reason window and the episode cap, the nearer one); 0 when
    // the abort is due - also one that was turned into the escalation (AbortWaitsForEscalation).
    inline uint32_t MsBeforeAbort(bool abortDue, uint32_t msInReason, uint32_t msInEpisode, RecoveryPolicy const& p)
    {
        if (abortDue)
            return 0;
        uint32_t const reasonEnd = p.actMs + p.escalateMs;
        uint32_t const reasonLeft = msInReason >= reasonEnd ? 0 : reasonEnd - msInReason;
        uint32_t const episodeLeft = msInEpisode >= p.EpisodeCapMs() ? 0 : p.EpisodeCapMs() - msInEpisode;
        return reasonLeft < episodeLeft ? reasonLeft : episodeLeft;
    }

    inline BringSpotVerdict DecideBringSpot(bool partyFighting, uint32_t dangers, uint32_t msHeld, uint32_t msBeforeAbort)
    {
        if (partyFighting || dangers == 0 || msHeld >= kBringSpotWaitMaxMs || msBeforeAbort <= kBringAbortMarginMs)
            return BringSpotVerdict::Bring;
        return BringSpotVerdict::Hold;
    }

    // A clock that runs across the ticks of one stretch; a gap (it was not asked for during kGapClockMs) ends the
    // stretch, so an earlier one does not shorten a new one. Returns the ms the stretch has run, 0 on its first tick.
    constexpr uint32_t kGapClockMs = 5000;
    struct GapClock
    {
        uint32_t since = 0;
        uint32_t lastAsked = 0;
    };
    inline uint32_t ObserveGapClock(GapClock& c, uint32_t now)
    {
        uint32_t const at = now ? now : 1;  // 0 means "not running"
        if (c.since == 0 || uint32_t(at - c.lastAsked) > kGapClockMs)
            c.since = at;
        c.lastAsked = at;
        return uint32_t(at - c.since);
    }
    inline bool GapClockOpen(GapClock const& c, uint32_t now)
    {
        return c.since != 0 && uint32_t((now ? now : 1) - c.lastAsked) <= kGapClockMs;
    }

    // The escalation step runs on the tick the recovery entered it and on every tick of an open hold: a hold keeps
    // the step (it does not step back to Act), so the abort the recovery's clocks decide is not turned into one more
    // escalation, and the hold cannot run the recovery past its abort window (DecideBringSpot brings the member
    // before the window ends).
    inline bool EscalationTicks(bool newStep, bool holdOpen) { return newStep || holdOpen; }

    // An abort the clocks decide while the escalation has not been tried (the clock ran on through a fight) is
    // turned into the escalation, once. A step that is Escalate already - also one held by a hold - is not.
    inline bool AbortWaitsForEscalation(bool abortDecided, bool alreadyEscalating) { return abortDecided && !alreadyEscalating; }

    // MasterUnavailable/MasterTooFar and the three persistent-wait statuses get a bounded bystander
    // recovery, so none of them can hold a manual session open forever (dead/departed real player,
    // one stuck past the leash, someone stuck eating/drinking/low on mana/health indefinitely).
    // Safe: `movable` in DungeonRecoveryController::Update()'s Escalate case only ever acts on
    // PartyFragmented/MemberLost, so none of these human-only reasons can trigger a teleport, only
    // the act/escalate(no-op)/abort clock. Drinking/LowHealth/LowHealerMana share one reason
    // (PersistentWait); ordinary short drinking/healing resolves long before the act+escalate
    // windows (60s+60s default) and DungeonRecoveryController's "observed == None" branch clears
    // the reason - no separate grace period is needed.
    inline RecoveryReason RecoveryFor(ReadyStatus status, bool healerAlive)
    {
        switch (status)
        {
            case ReadyStatus::MemberLost:        return RecoveryReason::MemberLost;
            case ReadyStatus::Fragmented:        return RecoveryReason::PartyFragmented;
            case ReadyStatus::MemberDead:        return RecoveryReason::MemberDead;
            case ReadyStatus::HealerUnavailable: return healerAlive ? RecoveryReason::MemberLost : RecoveryReason::MemberDead;
            case ReadyStatus::MasterUnavailable: return RecoveryReason::MasterUnavailable;
            case ReadyStatus::MasterTooFar:      return RecoveryReason::MasterTooFar;
            case ReadyStatus::Drinking:
            case ReadyStatus::LowHealth:
            case ReadyStatus::LowHealerMana:     return RecoveryReason::PersistentWait;
            default:                             return RecoveryReason::None;  // Ready / PartyInCombat / PartySpread
        }
    }

    // ---------------------------------------------------------------------------------------
    // Wipe checkpoints
    // ---------------------------------------------------------------------------------------
    //
    // The checkpoint is the last step confirmed safe: a pack confirmed cleared or a travel node
    // reached - never a skip. After a wipe the route resumes right after it, so nothing that was
    // only passed over (skipped, given up on) before the wipe stays skipped because of it.

    // After a wipe, a route with path anchors is walked again from its first anchor when the resume
    // step is farther than this from where the party respawns.
    constexpr float kWalkBackFromEntranceYd = 150.0f;

    // Whether the walk restarts from the first path anchor after a wipe (a resume step far from the
    // entrance may have no direct path). Only on a route with anchors, past step 0, with a resume
    // position farther than kWalkBackFromEntranceYd.
    inline bool WalkBackFromEntrance(bool routeHasAnchors, uint32_t resumeStep, bool resumeHasPosition, float distYd)
    {
        return routeHasAnchors && resumeStep > 0 && resumeHasPosition && distYd > kWalkBackFromEntranceYd;
    }

    // ... and what that reopens: the path anchors before the resume step, nothing else - a cleared
    // pack or a killed boss stays visited and is not a fresh requirement again.
    inline void ReopenPathAnchors(std::vector<uint8_t>& visited, std::vector<bool> const& isAnchor, uint32_t before)
    {
        for (uint32_t i = 0; i < before && i < visited.size() && i < isAnchor.size(); ++i)
            if (isAnchor[i])
                visited[i] = 0;
    }

    // A pack the route may leave alone (an optional fight) that has wiped the party twice is left alone
    // for the rest of the run: the route resumes before it after each wipe, and an optional pack that
    // killed the party twice is not one it gets stronger for. One wipe is not enough - most optional
    // packs and rares that wiped a party were cleared on the next try - and the objective retry
    // rounds of a boss or of trash the route needs are not touched. `wipes` counts the wipes with
    // this step as the current one, the latest included.
    constexpr uint32_t kOptionalWipesToSkip = 2;
    inline bool SkipAfterWipe(bool optionalFight, uint32_t wipes)
    {
        return optionalFight && wipes >= kOptionalWipesToSkip;
    }

    // Step index to resume from after a wipe: the step after the checkpoint (-1 = none yet),
    // never ahead of where the route already is.
    inline uint32_t ResumeStepAfterWipe(int32_t checkpointStep, uint32_t currentStep)
    {
        uint32_t const afterCheckpoint = checkpointStep < 0 ? 0u : uint32_t(checkpointStep) + 1u;
        return afterCheckpoint < currentStep ? afterCheckpoint : currentStep;
    }

    // ---------------------------------------------------------------------------------------
    // Test-party assembly (DungeonTestBotPool): start only once the party is really there
    // ---------------------------------------------------------------------------------------
    //
    // A requested teleport is not an arrival. A test session starts only when every member is
    // confirmed alive, on the dungeon map, in the tank's instance and gathered near the tank.

    struct AssemblyMember
    {
        bool online = false;
        bool alive = false;
        bool onMap = false;         // on the dungeon's map
        bool sameInstance = false;  // in the tank's instance
        float distanceToTank = 0.0f;
    };

    inline bool MemberAssembled(AssemblyMember const& m, float gatherRange)
    {
        return m.online && m.alive && m.onMap && m.sameInstance && m.distanceToTank <= gatherRange;
    }

    enum class AssemblyStep : uint8_t
    {
        Wait,
        Start,
        Abort,  // never assembled within the timeout - don't start a half-there party
    };

    inline AssemblyStep DecideAssembly(std::vector<AssemblyMember> const& members, uint32_t msWaiting,
                                       float gatherRange, uint32_t timeoutMs)
    {
        bool all = !members.empty();
        for (AssemblyMember const& m : members)
            all = all && MemberAssembled(m, gatherRange);
        if (all)
            return AssemblyStep::Start;
        return msWaiting >= timeoutMs ? AssemblyStep::Abort : AssemblyStep::Wait;
    }

    // ---------------------------------------------------------------------------------------
    // Dungeon difficulty of a directly formed test party
    // ---------------------------------------------------------------------------------------
    // A party sent in directly is not formed by the dungeon finder, which is what sets a group's
    // dungeon difficulty from the dungeon's own entry. The module sets it, and checks it after the
    // party is inside, so a heroic dungeon id never runs as a normal instance.

    constexpr int kNoExpectedDifficulty = -1;  // nothing requested: no difficulty is set or checked
    constexpr uint32_t kDungeonDifficultyNormal = 0;
    constexpr uint32_t kDungeonDifficultyHeroic = 1;
    // TypeID of a dungeon finder entry (LFGMgr.h): a five-man dungeon and a heroic five-man dungeon
    constexpr uint32_t kLfgTypeDungeon = 1;
    constexpr uint32_t kLfgTypeHeroic = 5;

    // The dungeon difficulty a dungeon finder entry stands for: from its type and its difficulty
    // field (0 normal, 1 heroic). Anything that is not a five-man dungeon entry (a raid, whose
    // difficulty field is a raid difficulty, a random or a zone entry) or a field outside 0-1 asks
    // for nothing.
    inline int ExpectedDungeonDifficulty(uint32_t lfgType, uint32_t lfgDifficulty)
    {
        if (lfgType != kLfgTypeDungeon && lfgType != kLfgTypeHeroic)
            return kNoExpectedDifficulty;
        if (lfgDifficulty != kDungeonDifficultyNormal && lfgDifficulty != kDungeonDifficultyHeroic)
            return kNoExpectedDifficulty;
        return int(lfgDifficulty);
    }

    enum class DifficultyVerdict : uint8_t
    {
        NotRequested,  // nothing was asked for: the run is not checked
        Match,         // the instance runs on the requested difficulty
        Mismatch,      // it does not: the run ends at once, as a failure
    };

    inline DifficultyVerdict VerifyDungeonDifficulty(int expected, uint32_t actual)
    {
        if (expected == kNoExpectedDifficulty)
            return DifficultyVerdict::NotRequested;
        return actual == uint32_t(expected) ? DifficultyVerdict::Match : DifficultyVerdict::Mismatch;
    }

    inline char const* DungeonDifficultyName(uint32_t difficulty)
    {
        switch (difficulty)
        {
            case kDungeonDifficultyNormal: return "normal";
            case kDungeonDifficultyHeroic: return "heroic";
            default:                       return "other";
        }
    }

    // ---------------------------------------------------------------------------------------
    // Objective failure policy - what happens when a route objective can't be completed
    // ---------------------------------------------------------------------------------------

    enum class ObjectiveFailureAction : uint8_t
    {
        Skip,   // give up on it and move on (optional content only)
        Retry,  // start a fresh round of attempts on the same objective
        Abort,  // stop the run as partial - never advance past an unresolved mandatory objective
    };

    inline char const* ToString(ObjectiveFailureAction a)
    {
        switch (a)
        {
            case ObjectiveFailureAction::Skip:  return "skip";
            case ObjectiveFailureAction::Retry: return "retry";
            case ObjectiveFailureAction::Abort: return "abort";
        }
        return "unknown";
    }

    // `failedRounds`: rounds of attempts that have failed on this objective, the current one
    // included. `maxRounds`: rounds a mandatory objective gets before the run is stopped.
    inline ObjectiveFailureAction DecideObjectiveFailure(DungeonObjectiveRequirement requirement, uint32_t failedRounds,
                                                         uint32_t maxRounds)
    {
        if (requirement == DungeonObjectiveRequirement::Optional)
            return ObjectiveFailureAction::Skip;
        return failedRounds < maxRounds ? ObjectiveFailureAction::Retry : ObjectiveFailureAction::Abort;
    }

    // A talk step whose NPC is not alive. What the step does depends on whether the NPC is known
    // dead and why the step existed:
    //  - the step's effect already happened (the door it opens is open - the route data names
    //    that door, DoorOpenedBy): done, whether the NPC is dead or simply not there any more (an
    //    NPC that walks off or despawns once its event is over);
    //  - not known dead (never seen, not spawned yet, despawned) and the effect not done: wait for
    //    it - an event may still spawn it - but only kTalkMissingMaxMs at its spot, then the step
    //    fails through the objective policy;
    //  - hostile to the party: the talk was never the party's (the route lists both factions'
    //    NPCs; the party can only talk to its own) - skipped, as with a live hostile NPC;
    //  - friendly and due to respawn within the wait that is left: wait for it;
    //  - friendly and dead for good: the talk was the party's, cannot happen any more, and what
    //    it was for (the door behind it) cannot be done - a required objective that fails at once
    //    instead of after the event wait, through the usual retry rounds.
    enum class TalkTargetGone : uint8_t
    {
        Missing,      // not known dead: keep looking, bounded
        Lost,         // not known dead and not there for kTalkMissingMaxMs at its spot: the step fails
        EffectDone,   // the step's effect is in the world (the NPC dead or gone)
        NotOurs,      // dead, and hostile to the party: skip
        WaitRespawn,  // dead, will respawn within the wait left: wait
        Dead,         // dead for good: the objective fails
    };

    inline char const* ToString(TalkTargetGone d)
    {
        switch (d)
        {
            case TalkTargetGone::Missing:     return "missing";
            case TalkTargetGone::Lost:        return "lost";
            case TalkTargetGone::EffectDone:  return "effect_done";
            case TalkTargetGone::NotOurs:     return "not_ours";
            case TalkTargetGone::WaitRespawn: return "wait_respawn";
            case TalkTargetGone::Dead:        return "dead";
        }
        return "unknown";
    }

    struct TalkTargetFacts
    {
        bool knownDead = false;     // a corpse is there, or the party killed it
        bool effectDone = false;    // the step's effect is observable and has happened
        uint32_t msMissingAtSpot = 0;  // how long the leader has been at the NPC's spot without finding it
        bool hostileToUs = false;   // the NPC's faction is hostile to the leader
        int64_t respawnInMs = -1;   // time to its respawn, -1 = none or unknown
        uint32_t waitLeftMs = 0;    // what is left of the step's event wait
    };

    // A talk NPC that is not found while the leader stands within kTalkSpotYd of the step's spot
    // (an NPC stands near it, not on it: 250 yards of search around the leader cover the whole area)
    // for this long is gone: it despawned or walked off with its event. A minute, since an event
    // that spawns it does so within seconds; far below the event wait (EventWaitSeconds) that the
    // wait for a gossip option rightly takes.
    constexpr uint32_t kTalkMissingMaxMs = 60 * 1000;
    constexpr float kTalkSpotYd = 60.0f;

    // Whether the leader stands where a missing talk NPC is looked for: at the step's spot or, when
    // the NPC was seen in this round, where it was last seen (it walked off or despawned from there).
    inline bool TalkLooksHere(float ydToStepSpot, bool seen, float ydToSeenSpot)
    {
        return ydToStepSpot <= kTalkSpotYd || (seen && ydToSeenSpot <= kTalkSpotYd);
    }

    // The creatures whose talk opens a door are named in the door row's note, as
    // `opener=<entry>[/<entry>...]`. tools/validate_routes.py checks that each is a talk row of the
    // same route.
    inline bool DoorOpenedBy(std::string_view note, uint32_t entry)
    {
        std::string_view const key = "opener=";
        for (size_t at = note.find(key); at != std::string_view::npos; at = note.find(key, at + 1))
        {
            size_t i = at + key.size();
            while (i < note.size() && ((note[i] >= '0' && note[i] <= '9') || note[i] == '/'))
            {
                uint64_t value = 0;
                size_t digits = 0;
                for (; i < note.size() && note[i] >= '0' && note[i] <= '9'; ++i, ++digits)
                    value = value * 10 + uint64_t(note[i] - '0');
                if (digits && value == entry)
                    return true;
                if (i < note.size() && note[i] == '/')
                    ++i;
            }
        }
        return false;
    }

    inline TalkTargetGone DecideTalkTargetGone(TalkTargetFacts const& f)
    {
        if (f.effectDone)
            return TalkTargetGone::EffectDone;
        if (!f.knownDead)
            return f.msMissingAtSpot >= kTalkMissingMaxMs ? TalkTargetGone::Lost : TalkTargetGone::Missing;
        if (f.hostileToUs)
            return TalkTargetGone::NotOurs;
        if (f.respawnInMs >= 0 && f.respawnInMs <= int64_t(f.waitLeftMs))
            return TalkTargetGone::WaitRespawn;
        return TalkTargetGone::Dead;
    }

    // ---- a use step on a chest ----
    //
    // Opening a chest hands the opener its loot window at once, or not at all: the world refuses
    // unless the opener stands within the object's interaction distance (a box around its model,
    // not a circle - the same distance the loot request checks), the chest is spawned, and it is not
    // looted already. A refusal is not the end of the step: the opener may only stand at the edge of
    // the box, another member may have taken what the step is for, and the chest may be mid-open. So
    // the step looks at the chest and at the party before it gives up, and tries again after a real
    // pause, from closer: a retry is made from within kChestRetryReachYd of the chest, well inside
    // its interaction box.
    enum class ChestState : uint8_t
    {
        Unopened,  // nobody has opened it
        Opened,    // opened, with something left in it
        Looted,    // opened and taken
        Gone,      // not spawned (looted and despawned, or waiting to respawn)
    };

    inline char const* ToString(ChestState s)
    {
        switch (s)
        {
            case ChestState::Unopened: return "unopened";
            case ChestState::Opened:   return "opened";
            case ChestState::Looted:   return "looted";
            case ChestState::Gone:     return "gone";
        }
        return "unknown";
    }

    constexpr uint8_t kChestAttemptsMax = 3;
    constexpr uint32_t kChestRetryDelayMs = 3000;
    constexpr float kChestRetryReachYd = 2.5f;

    // Whether the opener has to walk up to the chest before the next attempt: always when it is
    // outside the interaction reach, and for a retry (`attempts` made so far) until it stands
    // within kChestRetryReachYd of the chest.
    inline bool ChestApproachNeeded(bool inReach, uint8_t attempts, float distYd)
    {
        return !inReach || (attempts > 0 && distYd > kChestRetryReachYd);
    }

    enum class ChestUse : uint8_t
    {
        Done,   // the loot was taken, now or by a member before
        Retry,  // look again after kChestRetryDelayMs, from closer (ChestApproachNeeded)
        Fail,   // nothing to take any more, or the attempts are spent: the objective policy decides
    };

    inline char const* ToString(ChestUse u)
    {
        switch (u)
        {
            case ChestUse::Done:  return "done";
            case ChestUse::Retry: return "retry";
            case ChestUse::Fail:  return "fail";
        }
        return "unknown";
    }

    // `opened`: the loot window opened on this attempt. `memberHoldsItem`: a party member holds an
    // item that was in the chest. `attempts`: attempts made so far, this one included.
    inline ChestUse DecideChestUse(bool opened, ChestState state, bool memberHoldsItem, uint8_t attempts)
    {
        if (opened)
            return ChestUse::Done;
        if (state != ChestState::Unopened && memberHoldsItem)
            return ChestUse::Done;  // somebody else took it: what the step is for is in the party's bags
        if (state == ChestState::Looted || state == ChestState::Gone)
            return ChestUse::Fail;  // taken, and nobody here holds it
        return attempts >= kChestAttemptsMax ? ChestUse::Fail : ChestUse::Retry;
    }

    // ---- a use step whose effect is read from the object's state ----
    //
    // A use row whose note carries the token `confirm=state` is done only when the object it used
    // has left GO_STATE_READY (a goober that was used, or a door the instance script opened). The
    // world refuses to use an object that is not selectable yet, silently, so such a step neither
    // uses the object before it is selectable nor counts the call as the effect. A use row without
    // the token is confirmed as before. tools/validate_routes.py allows the token on use rows only.
    inline bool UseConfirmsByState(std::string_view note)
    {
        std::string_view const key = "confirm=state";
        auto const word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        for (size_t at = note.find(key); at != std::string_view::npos; at = note.find(key, at + 1))
        {
            bool const before = at == 0 || !word(note[at - 1]);
            size_t const end = at + key.size();
            bool const after = end >= note.size() || !word(note[end]);
            if (before && after)
                return true;
        }
        return false;
    }

    enum class UseGate : uint8_t
    {
        Use,             // use the object now
        WaitSelectable,  // the object cannot be used yet: wait, bounded by the event wait
        AlreadyDone,     // the object is out of its spawn state already: the step is done
    };

    // `alreadyDone`: the object is already out of its spawn state (used by a player, or saved so
    // and loaded again). It comes first: such an object may well be not selectable, and waiting for
    // it would fail a step whose effect is in the world.
    inline UseGate DecideUseGate(bool confirmsByState, bool selectable, bool alreadyDone)
    {
        if (!confirmsByState)
            return UseGate::Use;
        if (alreadyDone)
            return UseGate::AlreadyDone;
        return selectable ? UseGate::Use : UseGate::WaitSelectable;
    }

    // `objectSeen`: the used object is found in the world; `stateReady`: it is still in its spawn
    // state. An object that is not there is not confirmation.
    inline bool UseStateConfirmed(bool objectSeen, bool stateReady)
    {
        return objectSeen && !stateReady;
    }

    // ---------------------------------------------------------------------------------------
    // Interaction / gating (DungeonInteractionController)
    // ---------------------------------------------------------------------------------------
    //
    // A route can be blocked by something that walking and pulling can't solve. Requested is not
    // done: success is only ever the world confirming it (the door is open). Bounded by a timeout,
    // and a failure is reported with its reason instead of the walk thrashing against it.

    enum class InteractionType : uint8_t
    {
        None,
        Door,  // a closed door/gate in the way: wait for its event/key/boss to open it
    };

    enum class InteractionState : uint8_t
    {
        None,
        Resolving,             // find the object
        WaitingPrerequisite,   // found, closed - waiting for whatever opens it
        Interacting,           // we act on it ourselves (no type uses this yet)
        WaitingConfirmation,   // acted, waiting for the world to show the result
        Complete,
        Failed,
    };

    inline char const* ToString(InteractionType t)
    {
        switch (t)
        {
            case InteractionType::None: return "none";
            case InteractionType::Door: return "door";
        }
        return "unknown";
    }

    inline char const* ToString(InteractionState s)
    {
        switch (s)
        {
            case InteractionState::None:                return "none";
            case InteractionState::Resolving:           return "resolving";
            case InteractionState::WaitingPrerequisite: return "waiting_prerequisite";
            case InteractionState::Interacting:         return "interacting";
            case InteractionState::WaitingConfirmation: return "waiting_confirmation";
            case InteractionState::Complete:            return "complete";
            case InteractionState::Failed:              return "failed";
        }
        return "unknown";
    }

    inline bool InteractionActive(InteractionState s)
    {
        return s != InteractionState::None && s != InteractionState::Complete && s != InteractionState::Failed;
    }

    struct InteractionFacts
    {
        InteractionState current = InteractionState::None;
        uint32_t msInInteraction = 0;  // since it started (one budget for the whole interaction)
        bool targetFound = false;      // the object still exists
        bool satisfied = false;        // the world shows it done (door open)
        bool canAct = false;           // we can perform it ourselves
    };

    // The interaction's own clock only runs while the leader is actually holding at it: time spent
    // fighting, waiting for the party or recovering a straggler must not use up the door's budget.
    inline uint32_t AdvanceInteractionClock(uint32_t activeMs, uint32_t deltaMs, bool holdingAtIt)
    {
        return holdingAtIt ? activeMs + deltaMs : activeMs;
    }

    // Whether the controller may act on the object now (Use a lever, a bot's key). The
    // world is observed regardless; acting waits while paused or fighting, and happens once.
    inline bool InteractionMayAct(bool alreadyActed, bool paused, bool inCombat)
    {
        return !alreadyActed && !paused && !inCombat;
    }

    inline InteractionState DecideInteraction(InteractionFacts const& f, uint32_t timeoutMs)
    {
        if (!InteractionActive(f.current))
            return f.current;
        if (f.satisfied)
            return InteractionState::Complete;  // confirmed by the world, however it came about
        if (!f.targetFound)
            return f.current == InteractionState::Resolving && f.msInInteraction < timeoutMs ? InteractionState::Resolving
                                                                                            : InteractionState::Failed;
        if (f.msInInteraction >= timeoutMs)
            return InteractionState::Failed;
        switch (f.current)
        {
            case InteractionState::Resolving:
            // A prerequisite observed missing (no key/lever reachable) is not sticky - the
            // next tick's canAct may already be true (a party member picked up the key, someone
            // freed the lever), and WaitingPrerequisite must act on that immediately rather than
            // wait for the door to open externally or the whole interaction to time out.
            case InteractionState::WaitingPrerequisite:
                return f.canAct ? InteractionState::Interacting : InteractionState::WaitingPrerequisite;
            case InteractionState::Interacting:
                return InteractionState::WaitingConfirmation;
            default:
                return f.current;
        }
    }

    // A route door that is not at its spot. Absence alone is not "nothing in the way" - bad
    // route data, an unloaded object and a door that despawned after opening all look the same.
    // Only the instance's saved state for that spawn (InstanceScript::GetStoredGameObjectState)
    // proves the last case: 0 = GO_STATE_ACTIVE, 2 = GO_STATE_ACTIVE_ALTERNATIVE (opened);
    // 1 = closed; anything above 2 = no saved state. Some doors despawn on map load when saved
    // ACTIVE (e.g. instance_deadmines.cpp). Otherwise the door is waited for, then failed.
    enum class MissingDoorStep : uint8_t
    {
        Satisfied,  // the instance saved it open: nothing is in the way
        Wait,       // look again (late load), within the step's wait budget
        Fail,       // budget spent: the objective failure policy decides
    };

    inline MissingDoorStep DecideMissingDoor(bool haveSpawn, uint8_t storedState, bool waitExpired)
    {
        if (haveSpawn && (storedState == 0 || storedState == 2))
            return MissingDoorStep::Satisfied;
        return waitExpired ? MissingDoorStep::Fail : MissingDoorStep::Wait;
    }

    // The context a run was made in, so two runs are only compared or counted together
    // when the stack under them is the same. Digests are FNV-1a 64 over normalized text; "unknown"
    // where a part could not be read - never a guess.
    inline uint64_t Fnv1a64(std::string const& s, uint64_t h = 14695981039346656037ULL)
    {
        for (unsigned char c : s)
        {
            h ^= c;
            h *= 1099511628211ULL;
        }
        return h;
    }

    inline std::string Hex64(uint64_t v)
    {
        static char const digits[] = "0123456789abcdef";
        std::string out(16, '0');
        for (int i = 15; i >= 0; --i, v >>= 4)
            out[size_t(i)] = digits[v & 0xf];
        return out;
    }

    struct RunContext
    {
        std::string moduleSha = "unknown";      // DUNGEONLEAD_COMMIT_SHA ("-dirty" = uncommitted sources)
        std::string coreSha = "unknown";        // GitRevision::GetHash()
        std::string playerbotsSha = "unknown";  // DUNGEONLEAD_PLAYERBOTS_SHA (from the build host)
        std::string routeDigest = "unknown";    // playerbots_dungeon_route as loaded
        uint32_t routeRows = 0;
        std::string configDigest = "unknown";   // AiPlayerbot.DungeonLead.* keys set in config files
        uint32_t configKeys = 0;
        std::string mmapDigest = "unknown";     // mmaps file names and sizes
        uint32_t mmapFiles = 0;

        // One id for the whole context: equal ids = same module, core, playerbots, routes, config
        // and mmaps.
        std::string Id() const
        {
            return Hex64(Fnv1a64(moduleSha + "|" + coreSha + "|" + playerbotsSha + "|" + routeDigest + "|" +
                                 configDigest + "|" + mmapDigest));
        }

        // True when any part is unknown or the module tree was dirty: such a run is evidence, but
        // not for a qualification.
        bool Incomplete() const
        {
            for (std::string const* v : {&moduleSha, &coreSha, &playerbotsSha, &routeDigest, &configDigest, &mmapDigest})
                if (*v == "unknown")
                    return true;
            return moduleSha.find("-dirty") != std::string::npos;
        }
    };

    // A bound on one route step: walking time spent on it (consecutive route-walk ticks, gaps over
    // 15 s - a fight, a wait, a pause - not counted). A walk that keeps making a little progress
    // never trips the stuck check, and a recovery can reopen as a new episode every cycle. Past the
    // limit the step fails through the objective policy (optional: skipped; mandatory: retried,
    // then partial).
    inline uint32_t AdvanceStepWalkClock(uint32_t walkedMs, uint32_t deltaMs)
    {
        return deltaMs < 15000 ? walkedMs + deltaMs : walkedMs;
    }

    // Run-time cost of a periodic controller pass, summarised once a minute (heartbeat).
    // Samples in microseconds; Summary() sorts a copy, Reset() starts the next window.
    struct DurationWindow
    {
        std::vector<uint32_t> samplesUs;

        void Add(uint32_t us) { samplesUs.push_back(us); }

        struct Summary
        {
            uint32_t count = 0, p50 = 0, p95 = 0, max = 0;
        };

        Summary Summarize() const
        {
            Summary out;
            if (samplesUs.empty())
                return out;
            std::vector<uint32_t> v = samplesUs;
            std::sort(v.begin(), v.end());
            auto at = [&](double q) { return v[std::min(v.size() - 1, size_t(q * double(v.size() - 1) + 0.5))]; };
            out.count = uint32_t(v.size());
            out.p50 = at(0.50);
            out.p95 = at(0.95);
            out.max = v.back();
            return out;
        }

        void Reset() { samplesUs.clear(); }
    };

    // The strategy components a session owns on one engine (non-combat or combat): each
    // name that must be on or off. StrategyDelta gives only what differs from what the bot has, as
    // a ChangeStrategy() string ("+cc,-rpg"), empty when nothing does - so a partial external reset
    // (a lost "cc", a "rpg" put back) is repaired and a stable session is not touched.
    struct OwnedStrategy
    {
        char const* name;
        bool on;
    };

    template <class HasFn>
    inline std::string StrategyDelta(std::vector<OwnedStrategy> const& owned, HasFn has)
    {
        std::string out;
        for (OwnedStrategy const& o : owned)
            if (has(o.name) != o.on)
            {
                if (!out.empty())
                    out += ",";
                out += (o.on ? "+" : "-");
                out += o.name;
            }
        return out;
    }

    // Only what the bot's class can have: "cc" exists for mage, priest, druid, hunter, rogue and a
    // few more, not for a warrior - an "on" entry its context cannot create is not owned for that
    // bot (else it would be re-added on every guard pass). "Off" entries always apply.
    template <class CanCreateFn>
    inline std::vector<OwnedStrategy> AvailableStrategies(std::vector<OwnedStrategy> const& owned, CanCreateFn canCreate)
    {
        std::vector<OwnedStrategy> out;
        for (OwnedStrategy const& o : owned)
            if (!o.on || canCreate(o.name))
                out.push_back(o);
        return out;
    }

    // The whole owned set as one ChangeStrategy() string (session start: everything is applied).
    inline std::string StrategyAll(std::vector<OwnedStrategy> const& owned)
    {
        std::string out;
        for (OwnedStrategy const& o : owned)
        {
            if (!out.empty())
                out += ",";
            out += (o.on ? "+" : "-");
            out += o.name;
        }
        return out;
    }

    // What a session sets: followers on "+follow" (and the run back's walk orders) with RPG, looting,
    // grinding and staying off, and
    // "+cc" in combat; the leader on "+dungeon lead,+grind" with the same off-list, and
    // "+dungeon lead,+cc,+mark rti" in combat.
    inline std::vector<OwnedStrategy> const& FollowerNonCombatStrategies()
    {
        static std::vector<OwnedStrategy> const v = {{"follow", true},  {"passive", false}, {"stay", false},
                                                     {"grind", false},  {"dungeon lead", false},
                                                     {"new rpg", false}, {"rpg", false},     {"loot", false},
                                                     {"dungeon lead run back", true}};
        return v;
    }
    inline std::vector<OwnedStrategy> const& FollowerCombatStrategies()
    {
        static std::vector<OwnedStrategy> const v = {{"cc", true}};
        return v;
    }
    // Dead state, leader and followers alike: the session's run back decides release and the ghost's
    // way back (upstream's corpse run stays off while it walks a ghost outside the dungeon). The
    // followers' non-combat engine has it too: their own follow waits while a walk order runs.
    inline std::vector<OwnedStrategy> const& DeadStrategies()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead run back", true}};
        return v;
    }
    inline std::vector<OwnedStrategy> const& LeaderNonCombatStrategies()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", true}, {"grind", true}, {"passive", false},
                                                     {"stay", false},        {"new rpg", false}, {"rpg", false},
                                                     {"loot", false}};
        return v;
    }
    inline std::vector<OwnedStrategy> const& LeaderCombatStrategies()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", true}, {"cc", true}, {"mark rti", true}};
        return v;
    }

    // mod-playerbots adds its `avoid aoe` combat strategy (a bot standing in a harmful ground effect
    // steps out of it) only to a bot whose master is a real player, so a party without one has none.
    // A session owns it when the module's switch is on and the server's own (`Playerbots.AutoAvoidAoe`)
    // does not forbid it; otherwise the bot's own set is left alone.
    inline bool SessionKeepsAvoidAoe(bool moduleSwitch, bool serverAutoAvoidAoe)
    {
        return moduleSwitch && serverAutoAvoidAoe;
    }

    inline std::vector<OwnedStrategy> WithAvoidAoe(std::vector<OwnedStrategy> owned, bool keep)
    {
        if (keep)
            owned.push_back({"avoid aoe", true});
        return owned;
    }

    // The combat strategy that moves a member out of a boss's cast cone (DungeonConeDodge): on every
    // party bot of a session when ConeDodge is not 0, never otherwise.
    inline std::vector<OwnedStrategy> WithConeDodge(std::vector<OwnedStrategy> owned, uint32_t mode)
    {
        if (mode != kConeDodgeOff)
            owned.push_back({"dungeon lead dodge", true});
        return owned;
    }

    // A talk NPC that offers no option yet is waiting on its event; a creature of that event can
    // stand idle out of reach, nobody engages, and the NPC's option never comes. The leader goes
    // for one only if the route itself names its entry as event content of this dungeon, it is
    // alive and attackable, and it stands within kEventCreatureRadius of the NPC. Nearest first.
    constexpr float kEventCreatureRadius = 60.0f;

    struct EventCreatureCandidate
    {
        bool routeEventEntry = false;
        bool alive = false;
        bool attackable = false;
        float distToNpc = 0.f;
        float distToLeader = 0.f;
    };

    inline int ChooseEventCreature(std::vector<EventCreatureCandidate> const& c)
    {
        int best = -1;
        for (size_t i = 0; i < c.size(); ++i)
        {
            EventCreatureCandidate const& e = c[i];
            if (!e.routeEventEntry || !e.alive || !e.attackable || e.distToNpc > kEventCreatureRadius)
                continue;
            if (best < 0 || e.distToLeader < c[size_t(best)].distToLeader)
                best = int(i);
        }
        return best;
    }

    // Who uses a key on a route object or door. Only a bot the module may act through
    // (not a real player, not a player's self-bot) is ever made to cast, Use or loot; a key held only
    // by a player is asked for, and the world is watched for the player using it.
    struct KeyCandidate
    {
        bool hasKey = false;
        bool alive = false;
        bool sameMap = false;
        bool botActor = false;  // !IsRealPlayer && !IsSelfBot
    };

    enum class KeyUse : uint8_t
    {
        BotUses,         // `index` names the bot that uses it
        PlayerMustUse,   // only a player has it: ask, watch the world, never act through them
        NobodyHasKey,
    };

    inline KeyUse ChooseKeyUser(std::vector<KeyCandidate> const& members, int& index)
    {
        index = -1;
        bool playerHasIt = false;
        for (size_t i = 0; i < members.size(); ++i)
        {
            KeyCandidate const& m = members[i];
            if (!m.hasKey || !m.alive || !m.sameMap)
                continue;
            if (m.botActor)
            {
                index = int(i);
                return KeyUse::BotUses;
            }
            playerHasIt = true;
        }
        return playerHasIt ? KeyUse::PlayerMustUse : KeyUse::NobodyHasKey;
    }

    // 2D distance from point P to the segment A-B. Used to tell a door in the way (near the line
    // from the leader to where it is going) from a side-room door that just happens to be close.
    inline float DistanceToSegment2D(float px, float py, float ax, float ay, float bx, float by)
    {
        float const dx = bx - ax, dy = by - ay;
        float const len2 = dx * dx + dy * dy;
        float t = len2 > 0.f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.f;
        t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
        float const cx = ax + t * dx - px, cy = ay + t * dy - py;
        return std::sqrt(cx * cx + cy * cy);
    }

    // A closed door is checked against the walk's path when it is near the leader or near where the
    // walk goes: a walk issued from farther away (one long path) passes a door by the destination
    // before the leader ever comes near it again - and bots are not stopped by closed doors.
    // A door by the destination only once the leader is within kDoorNearDestLeaderRange of it, so the
    // party stops at a door, not where the walk began.
    constexpr float kDoorNearDestLeaderRange = 40.0f;
    inline bool DoorOnPathCandidate(float distToLeader, float distToDestination, float range)
    {
        return distToLeader <= range || (distToDestination <= range && distToLeader <= kDoorNearDestLeaderRange);
    }

    // Whether the walk segment A-B goes through a door at P facing `orientation` (a door object's
    // orientation is the normal of its plane, e.g. cell doors lining a wall have their orientation
    // perpendicular to it): A and B on opposite sides of the plane, and the
    // crossing point within `halfWidth` of the door. A path along a wall of closed doors (cells)
    // never crosses their planes.
    inline bool SegmentCrossesDoor(float px, float py, float orientation, float ax, float ay, float bx, float by,
                                   float halfWidth, float* crossingT = nullptr)
    {
        float const nx = std::cos(orientation), ny = std::sin(orientation);
        float const da = (ax - px) * nx + (ay - py) * ny;
        float const db = (bx - px) * nx + (by - py) * ny;
        if ((da > 0.f && db > 0.f) || (da < 0.f && db < 0.f) || da == db)
            return false;
        float const t = da / (da - db);
        float const cx = ax + t * (bx - ax) - px, cy = ay + t * (by - ay) - py;
        if (crossingT)
            *crossingT = t;
        return cx * cx + cy * cy <= halfWidth * halfWidth;
    }

    // Which lever opens a door. Neighbouring doors (cells in a row) each have a lever close by, and the
    // database says which door a lever works: a lever script that activates a game object by its spawn
    // names it. The lever nearest the door is not always the right one for the walk's side of it, and
    // the path test below it (the leader can reach the lever without going through the door) can fail
    // on the right lever for an approach from one side, which left the lever of the next cell as the
    // only one standing, and that lever opens another door.
    enum class LeverLink
    {
        Unknown,    // no script names a door: judged by distance and reach, as it always was
        ThisDoor,   // a script of the lever activates this very door
        OtherDoor,  // scripts of the lever activate doors, and not this one
    };
    // A lever script's target tells which door the lever opens only when the target is a door (game object
    // type 0); a lever that activates a chest, another lever or a trap keeps its old judgement.
    constexpr uint32_t kGameObjectTypeDoor = 0;
    inline bool LinkTargetIsDoor(uint32_t gameObjectType) { return gameObjectType == kGameObjectTypeDoor; }
    inline LeverLink LeverLinkOf(bool hasLinks, bool linksThisDoor)
    {
        return !hasLinks ? LeverLink::Unknown : linksThisDoor ? LeverLink::ThisDoor : LeverLink::OtherDoor;
    }
    // Signed distance of a point from the plane of a door, along the door's normal. A door object's
    // orientation is its normal (the models of the doors of the five-man maps are thin along their own
    // x axis, which the orientation turns: GameObjectDisplayInfo geometry boxes, and the cell doors of
    // Shadowfang Keep, which stand in a row along their planes).
    inline float DoorSide(float doorX, float doorY, float doorOrientation, float x, float y)
    {
        return (x - doorX) * std::cos(doorOrientation) + (y - doorY) * std::sin(doorOrientation);
    }
    // Whether the leader and a lever are on the same side of the door's plane. A lever (or leader) within
    // `margin` of the plane is taken to be on both sides: levers are mounted in the wall the door is
    // set in, the thickness of the doors is up to a yard, and the door's origin is not its middle.
    constexpr float kDoorPlaneMargin = 0.3f;
    inline bool SameSideOfDoor(float leaderSide, float leverSide, float margin = kDoorPlaneMargin)
    {
        if (std::fabs(leaderSide) <= margin || std::fabs(leverSide) <= margin)
            return true;
        return (leaderSide > 0.f) == (leverSide > 0.f);
    }
    struct LeverCandidate
    {
        float distToDoor = 0.f;
        bool reachable = false;  // the leader can walk to it without going through the door
        bool sameSide = false;   // the leader is on the lever's side of the door (SameSideOfDoor)
        LeverLink link = LeverLink::Unknown;
    };
    // The nearest lever of the best kind, or -1: one that is linked to this door and reachable; else one
    // of unknown link that is reachable (the way it was chosen before the database was asked); else a
    // linked one the path test refused, when the leader is on its side of the door (a lever is used from
    // where the leader stands, so a refused path is no proof it cannot be pulled, but one behind the
    // closed door is not to be pulled from here). A lever of another door is never taken.
    inline int ChooseLever(std::vector<LeverCandidate> const& levers)
    {
        auto const rank = [](LeverCandidate const& c) -> int
        {
            if (c.link == LeverLink::OtherDoor)
                return -1;
            if (c.link == LeverLink::ThisDoor)
                return c.reachable ? 0 : c.sameSide ? 2 : -1;
            return c.reachable ? 1 : -1;
        };
        int best = -1;
        for (size_t i = 0; i < levers.size(); ++i)
        {
            int const r = rank(levers[i]);
            if (r < 0)
                continue;
            if (best < 0 || r < rank(levers[best]) ||
                (r == rank(levers[best]) && levers[i].distToDoor < levers[best].distToDoor))
                best = int(i);
        }
        return best;
    }

    // ---- Run back on foot -------------------------------------------------------------------
    // A dead bot of the party comes back the way a player does: a party member who can resurrect
    // brings it back where it fell; otherwise it releases, walks as a ghost from the graveyard to
    // the dungeon's portal, enters (the instance revives a ghost whose corpse is inside) and walks
    // to the party. A living straggler gets a walk order to the leader while the leader waits. A
    // teleport is only the fallback when the walk fails within its bound, and it always says why.

    // Release is held this long at most for a resurrection in place, and after the party's fight
    // has ended a resurrecter gets this long to cast it.
    constexpr uint32_t kRezHoldMaxMs = 120000;
    constexpr uint32_t kRezCastWindowMs = 60000;

    struct RezFacts
    {
        bool resurrecterAlive = false;  // a living party bot with a resurrection spell, on this map
        bool partyInCombat = false;
        uint32_t msDead = 0;
        uint32_t msOutOfCombat = 0;  // since the party's last fight ended (0 while in combat)
    };

    // Keep a dead bot from releasing while someone can still resurrect it in place: during the
    // fight (bounded by kRezHoldMaxMs) and for kRezCastWindowMs after it.
    inline bool HoldRelease(RezFacts const& f)
    {
        if (!f.resurrecterAlive || f.msDead >= kRezHoldMaxMs)
            return false;
        return f.partyInCombat || f.msOutOfCombat < kRezCastWindowMs;
    }

    // Out of combat the leader orders the party's resurrecter to bring a held dead bot back now
    // (instead of waiting for the healer's own idle logic, which often drinks first): at most every
    // kRezOrderGapMs, never into a fight or over a cast already running.
    constexpr uint32_t kRezOrderGapMs = 6000;
    inline bool RezOrderDue(bool partyInCombat, bool resurrecterCasting, bool orderedBefore, uint32_t msSinceLastOrder)
    {
        if (partyInCombat || resurrecterCasting)
            return false;
        return !orderedBefore || msSinceLastOrder >= kRezOrderGapMs;
    }

    // Why a resurrecter is not ordered right now (None = order it); the last answer of a held bot is
    // written when its hold ends without an order.
    enum class RezOrderWhy : uint8_t
    {
        None,
        PartyInCombat,  // the party is in a fight
        NotItsTarget,   // the dead bot is not the resurrecter's own "party member to resurrect" (another dead
                        // member comes first, someone else is casting on it, or it is out of the resurrecter's
                        // sight or reach)
        InCombat,       // the resurrecter itself is in combat (its spell cannot be cast)
        Casting,        // a cast is running
        Gap,            // ordered less than kRezOrderGapMs ago
        Moving,         // walking: the cast is refused
        OutOfRange,     // farther than the spell reaches; its own logic walks up to the corpse
        NoMana,         // not enough mana for the cast: a bot that is drinking is not stood up for it
    };

    inline char const* ToString(RezOrderWhy w)
    {
        switch (w)
        {
            case RezOrderWhy::None:          return "none";
            case RezOrderWhy::PartyInCombat: return "party_in_combat";
            case RezOrderWhy::NotItsTarget:  return "not_its_target";
            case RezOrderWhy::InCombat:      return "in_combat";
            case RezOrderWhy::Casting:       return "casting";
            case RezOrderWhy::Gap:           return "gap";
            case RezOrderWhy::Moving:        return "moving";
            case RezOrderWhy::OutOfRange:    return "out_of_range";
            case RezOrderWhy::NoMana:        return "no_mana";
        }
        return "?";
    }

    struct RezOrderFacts
    {
        bool partyInCombat = false;
        bool ownTarget = false;        // the dead bot is the resurrecter's own "party member to resurrect"
        bool resurrecterInCombat = false;
        bool casting = false;
        bool moving = false;
        bool orderedBefore = false;
        uint32_t msSinceOrder = 0;
        float dist = 0.f;              // resurrecter to the dead bot
        float range = 0.f;             // reach of its resurrection
        bool manaEnough = true;        // for one cast of it
    };

    inline RezOrderWhy RezOrderBlocked(RezOrderFacts const& f)
    {
        if (f.partyInCombat)
            return RezOrderWhy::PartyInCombat;
        if (!f.ownTarget)
            return RezOrderWhy::NotItsTarget;
        if (f.resurrecterInCombat)
            return RezOrderWhy::InCombat;
        if (f.casting)
            return RezOrderWhy::Casting;
        if (!RezOrderDue(f.partyInCombat, f.casting, f.orderedBefore, f.msSinceOrder))
            return RezOrderWhy::Gap;
        if (f.moving)
            return RezOrderWhy::Moving;
        if (f.dist > f.range)
            return RezOrderWhy::OutOfRange;
        if (!f.manaEnough)
            return RezOrderWhy::NoMana;
        return RezOrderWhy::None;
    }

    // Progress: the walk counts as moving on when it gets this much closer to its target within
    // kWalkProgressMs; the time limit is the distance at the walker's speed with a detour factor,
    // plus slack, within [min, max].
    constexpr float kWalkProgressYd = 3.0f;
    constexpr uint32_t kWalkProgressMs = 20000;
    constexpr float kWalkDetourFactor = 1.6f;
    constexpr uint32_t kWalkSlackMs = 45000;
    constexpr uint32_t kRunBackMinMs = 60000;
    constexpr uint32_t kRunBackMaxMs = 240000;   // a ghost run back to the portal
    constexpr uint32_t kRejoinMaxMs = 300000;    // a walk inside the dungeon to the party
    // A bot on its way back for longer than all of its bounds together is no longer held for.
    // A walk held up by a bot's own combat flag while the party is in no fight (an enemy it cannot get rid
    // of) this long in all is given up: the fallback brings the bot.
    constexpr uint32_t kRunBackPauseCapMs = 60000;
    constexpr uint32_t kRunBackPauseGapMs = 6000;  // passes further apart than this are not one hold-up
    constexpr uint32_t kRunBackEntryMaxMs = kRezHoldMaxMs + kRunBackMaxMs + kRejoinMaxMs + 60000;
    // Close enough to the portal to step in.
    constexpr float kPortalReachYd = 5.0f;

    // A ghost's way from an outdoor graveyard to a portal runs far round the straight line (down a
    // ravine's ramp, along a cliff to its foot): a larger detour factor for it.
    constexpr float kGhostDetourFactor = 3.0f;

    inline uint32_t WalkLimitMs(float distance, float speed, uint32_t maxMs, float detourFactor = kWalkDetourFactor)
    {
        if (speed <= 0.1f)
            return maxMs;
        double const ms = double(distance) * detourFactor / speed * 1000.0 + kWalkSlackMs;
        if (ms < kRunBackMinMs)
            return kRunBackMinMs;
        return ms > maxMs ? maxMs : uint32_t(ms);
    }

    enum class WalkFallback : uint8_t
    {
        None,
        NoPath,      // the navmesh has no path from the walker to its target
        Stuck,       // no progress for kWalkProgressMs
        TimeLimit,   // still walking after its limit
        NoPortal,    // no portal of this dungeon on the ghost's map
        OtherMap,    // a living member outside the dungeon: nowhere to walk from
        RejoinDeaths,  // the bot died on this walk before: brought to the leader, not walked again
    };

    inline char const* ToString(WalkFallback r)
    {
        switch (r)
        {
            case WalkFallback::None:      return "none";
            case WalkFallback::NoPath:    return "no_path";
            case WalkFallback::Stuck:     return "stuck";
            case WalkFallback::TimeLimit: return "time_limit";
            case WalkFallback::NoPortal:  return "no_portal";
            case WalkFallback::OtherMap:  return "other_map";
            case WalkFallback::RejoinDeaths: return "rejoin_deaths";
        }
        return "?";
    }

    struct WalkFacts
    {
        bool pathFound = true;        // the last path search found a way (complete or partial onward)
        uint32_t msWalking = 0;
        uint32_t limitMs = 0;
        uint32_t msSinceProgress = 0;
    };

    // Whether a walk order has failed and the fallback (teleport) takes over, and why. A walk without
    // a navmesh path is not given up at once: the bot's own follow movement may still bring it
    // closer; only no progress ends it (reason no_path when the last search found no way).
    inline WalkFallback DecideWalk(WalkFacts const& f)
    {
        if (f.msSinceProgress >= kWalkProgressMs)
            return f.pathFound ? WalkFallback::Stuck : WalkFallback::NoPath;
        if (f.limitMs && f.msWalking >= f.limitMs)
            return WalkFallback::TimeLimit;
        return WalkFallback::None;
    }

    // A ghost's walk to a portal outdoors is measured by the ground it covers as well as by the straight
    // line to the portal: the way to a portal in a ravine or on a plateau first leads away from it
    // (to a ramp, round a cliff), so a walk that is under way is no walk that makes no progress. The
    // ground is counted in cells; a walk gets credit for entering a cell it has not been in, so a
    // walker that stands, or goes back and forth over ground it has covered, still runs out of time
    // after kWalkProgressMs.
    constexpr float kWalkExploreCellYd = 16.0f;
    constexpr float kWalkExploreBandYd = 24.0f;   // floors above one another count apart
    constexpr size_t kWalkExploreMaxCells = 512;  // the memory of one walk is bounded

    inline int64_t WalkCell(float x, float y, float z)
    {
        auto const index = [](float v, float size) { return int64_t(std::floor(v / size)) & 0xFFFFF; };
        return (index(x, kWalkExploreCellYd) << 40) | (index(y, kWalkExploreCellYd) << 20) |
               index(z, kWalkExploreBandYd);
    }

    // Records the cell `cells` (sorted) holds for this position; true when the walk has not been in it.
    inline bool WalkExplores(std::vector<int64_t>& cells, float x, float y, float z)
    {
        int64_t const cell = WalkCell(x, y, z);
        auto const at = std::lower_bound(cells.begin(), cells.end(), cell);
        if (at != cells.end() && *at == cell)
            return false;
        if (cells.size() >= kWalkExploreMaxCells)
            return false;
        cells.insert(at, cell);
        return true;
    }

    // Where a ghost whose walk to the portal failed goes: next to the leader (the instance revives a
    // ghost whose corpse lies in it, wherever it enters), so that it does not walk the dungeon alone
    // from the entrance; to the entrance when the leader is not there to be brought to (dead, on the
    // way back after a wipe: the party gathers at the entrance then); and not while the party is in a
    // fight or a pull is under way, which it would be dropped into (it waits where it is, a ghost is safe there).
    enum class GhostFallback : uint8_t
    {
        Hold,
        Leader,
        Entrance,
    };

    inline char const* ToString(GhostFallback g)
    {
        switch (g)
        {
            case GhostFallback::Hold:     return "hold";
            case GhostFallback::Leader:   return "leader";
            case GhostFallback::Entrance: return "entrance";
        }
        return "?";
    }

    inline GhostFallback GhostFallbackTarget(bool leaderAlive, bool leaderOnDungeonMap, bool partyInCombat,
                                             bool pullUnderWay)
    {
        if (!leaderAlive || !leaderOnDungeonMap)
            return GhostFallback::Entrance;
        return partyInCombat || pullUnderWay ? GhostFallback::Hold : GhostFallback::Leader;
    }

    // A pull is on its way (attack ordered, fight not established; the boss preparation): a bot put
    // beside the leader now would be dropped into the fight about to start.
    inline bool PullUnderWay(PullState pull, LeadState state)
    {
        return pull == PullState::Initiating || pull == PullState::Establishing || state == LeadState::Pulling ||
               state == LeadState::BossPrep;
    }

    // A bot that dies on its way back to the party - walking alone from the entrance through mobs
    // the party did not clear - and comes back to walk it again dies there again. After this many
    // deaths on the walk, within the window, it is brought to the leader instead of walked. The
    // count starts over when a walk gets through, and when its last death is older than the window
    // (a cycle - the hold for a resurrection, release, ghost walk, walk back - is bounded by about
    // eleven minutes, kRezHoldMaxMs + kRunBackMaxMs + kRejoinMaxMs).
    constexpr uint8_t kRejoinDeathsBeforeBring = 2;
    constexpr uint32_t kRejoinDeathWindowMs = 20u * 60u * 1000u;

    // The count after one more death on the walk. `previous` is the count so far (0 = none),
    // `msSincePrevious` the time since the death before.
    inline uint8_t CountRejoinDeath(uint8_t previous, uint32_t msSincePrevious)
    {
        uint8_t const kept = previous && msSincePrevious < kRejoinDeathWindowMs ? previous : uint8_t(0);
        return kept < 255 ? uint8_t(kept + 1) : kept;
    }

    // Whether a death counts as a death alone on the way back: a bot's walk (not a living straggler's
    // walk order) that ended where the party is not - the leader alive, no fight of the party's
    // to die in, the body beyond the soft range.
    inline bool RejoinDeathCounts(bool straggler, bool leaderAlive, bool partyInCombat, bool sameMap,
                                  float distanceToLeader, float softRange)
    {
        return !straggler && leaderAlive && !partyInCombat && sameMap && distanceToLeader > softRange;
    }

    // Whether a bot that is about to walk back is brought to the leader instead. A living straggler's
    // walk order is not a rejoin and is bounded by the recovery's own count of brought bots.
    inline bool BringInsteadOfWalk(uint8_t deaths, uint32_t msSinceLastDeath, bool straggler)
    {
        return !straggler && deaths >= kRejoinDeathsBeforeBring && msSinceLastDeath < kRejoinDeathWindowMs;
    }

    // Where a dead or straggling bot is on its way back.
    enum class RunBackPhase : uint8_t
    {
        None,
        Held,       // dead, release held for a resurrection in place
        Released,   // a ghost outside the dungeon, walking to the portal
        Entered,    // stepped into the portal; the instance revives it
        Rejoining,  // alive inside, walking to the party
    };

    inline char const* ToString(RunBackPhase p)
    {
        switch (p)
        {
            case RunBackPhase::None:      return "none";
            case RunBackPhase::Held:      return "held";
            case RunBackPhase::Released:  return "released";
            case RunBackPhase::Entered:   return "at_entrance";
            case RunBackPhase::Rejoining: return "rejoining";
        }
        return "?";
    }

    // Whether a party bot's entry still holds the recovery for it. A dead bot's hold ends for good
    // once it has been dead for longer than all its bounds together (`gaveUp` keeps that while it
    // stays dead - a fresh entry would restart the bound for a ghost that never revives; it ends
    // when the bot is alive). A living bot's walk - paused by fights or not - is bounded by its own
    // walk limit and fallback, not by the time since its death.
    inline bool RunBackHolds(bool gaveUp, bool dead, uint32_t msDead)
    {
        return !gaveUp && (!dead || msDead < kRunBackEntryMaxMs);
    }

    // A bot walking back alive after a death (not a straggler's walk order).
    inline bool ReturningAfterDeath(bool straggler, RunBackPhase phase)
    {
        return !straggler && phase == RunBackPhase::Rejoining;
    }

    // ... whose far fights are still exempt from the party's combat (`apartSpent`: the time is up).
    inline bool FightExemptReturning(bool straggler, bool apartSpent, RunBackPhase phase)
    {
        return ReturningAfterDeath(straggler, phase) && !apartSpent;
    }

    // AiPlayerbot.DungeonLead.RunBackOnFoot = 0 turns the run back off: a dead bot released outside
    // the dungeon is put back at the entrance as before (upstream's own corpse run does the rest),
    // stragglers are brought by the recovery. The return happens at most every kTeleportReturnGapMs
    // per session, so a bot dying again and again is not moved every pass.
    constexpr uint32_t kTeleportReturnGapMs = 15000;
    inline bool TeleportReturnDue(bool runBackOnFoot, bool deadOutside, bool returnedBefore, uint32_t msSinceLastReturn)
    {
        return !runBackOnFoot && deadOutside && (!returnedBefore || msSinceLastReturn >= kTeleportReturnGapMs);
    }

    // A bot's own follow movement waits while the run back walks it: a ghost outside the dungeon, or
    // a walk order to the leader that found a navmesh path (without one, its follow may still bring
    // it closer).
    inline bool FollowWaits(RunBackPhase p, bool onInstanceMap, bool walkHasPath)
    {
        return (p == RunBackPhase::Rejoining && walkHasPath) ||
               (p == RunBackPhase::Released && !onInstanceMap);
    }

    // A rejoining member counts as back with the party within this distance of the leader.
    inline bool Rejoined(float distanceToLeader, float softRange) { return distanceToLeader <= softRange; }

    // Upstream's own corpse run (find corpse, spirit healer, revive from corpse) - and any follow
    // movement - stays off while the run back walks a ghost outside the dungeon; inside it is free to
    // reclaim its corpse.
    inline bool RunBackOwnsGhost(RunBackPhase p, bool onInstanceMap)
    {
        return p == RunBackPhase::Released && !onInstanceMap;
    }

    // How many whole parties a faction's free characters still make: `free[i]` characters of a class
    // the party needs `need[i]` of. The scarcest class decides (a party needs two warriors: tank, dps).
    inline uint32_t PartiesLeft(uint32_t const* free, uint32_t const* need, size_t n)
    {
        uint32_t parties = UINT32_MAX;
        for (size_t i = 0; i < n; ++i)
            if (need[i])
                parties = std::min(parties, free[i] / need[i]);
        return parties == UINT32_MAX ? 0 : parties;
    }

    // A validation party is of one faction: the one whose free characters make more whole parties
    // (PartiesLeft), so both factions' pools are used and no party comes up short of its scarcest
    // class. Numbered as TeamId: 0 Alliance (also a tie), 1 Horde, 2 neither makes a whole party.
    inline int ChoosePartyTeam(uint32_t partiesAlliance, uint32_t partiesHorde)
    {
        if (!partiesAlliance && !partiesHorde)
            return 2;
        return partiesAlliance >= partiesHorde ? 0 : 1;
    }

    // The talent spec of a validation party's damage dealer. The randomizer picks a spec by the
    // class's own odds, and for a warrior, paladin, priest, shaman or druid that is often one that
    // tanks or heals: a party with a second tank does not deal the damage the route data is
    // measured against. `tab` is the talent tab the bot's points are mostly in (AiFactory::
    // GetPlayerSpecTab: 0-2 in the order of the class's tabs), `tanking` whether the bot's spec makes
    // it a tank (PlayerbotAI::IsTank with bySpec - for a druid and a death knight the tab does not
    // tell). The result is kKeepSpec (the spec is a damage spec: leave it) or the premade spec index
    // of Playerbots.PremadeSpec*.<class>.<index> to apply (PlayerbotFactory::InitTalentsBySpecNo),
    // a damage spec of that class. For a druid, IsTank says a Feral druid tanks when it is in bear form
    // or has Thick Hide (aura 16931); only such a druid is given the cat spec, and a Feral druid that
    // does neither is kept - the change does not promise a druid that never takes the bear's form.
    constexpr int kKeepSpec = -1;

    inline int DpsSpecNoFor(uint8_t classId, int tab, bool tanking)
    {
        // class ids of SharedDefines.h; premade indexes of playerbots.conf
        constexpr uint8_t kWarrior = 1, kPaladin = 2, kPriest = 5, kDeathKnight = 6, kShaman = 7, kDruid = 11;
        switch (classId)
        {
            case kWarrior:  // tabs Arms, Fury, Protection
                return tab == 2 || tanking ? 0 : kKeepSpec;      // Arms
            case kPaladin:  // Holy, Protection, Retribution
                return tab != 2 || tanking ? 2 : kKeepSpec;      // Retribution
            case kPriest:  // Discipline, Holy, Shadow
                return tab != 2 ? 2 : kKeepSpec;                 // Shadow
            case kDeathKnight:  // Blood, Frost, Unholy
                return tab == 0 || tanking ? 2 : kKeepSpec;      // Unholy
            case kShaman:  // Elemental, Enhancement, Restoration
                return tab == 2 ? 0 : kKeepSpec;                 // Elemental
            case kDruid:  // Balance, Feral, Restoration
                if (tab == 2)
                    return 0;                                    // Balance
                return tab == 1 && tanking ? 3 : kKeepSpec;      // Feral: the cat, not the bear
            default:  // hunter, rogue, mage, warlock: every spec deals damage
                return kKeepSpec;
        }
    }

    // ---- Validation party set (test tool) ---------------------------------------------------
    // The parties a validation campaign can send in. Party 0 is the one every campaign used before
    // the set existed (warrior tank, priest healer, warrior + mage + rogue, specs by the rules above);
    // parties 1-5 are the set: every seat names its class and the premade spec index of
    // Playerbots.PremadeSpec*.<class>.<index> (a hunter, mage, rogue or warlock keeps the randomizer's
    // spec: every spec of those classes deals damage).
    //
    //   P1 warrior (prot) | priest (holy)     | warrior (arms), mage, rogue
    //   P2 paladin (prot) | shaman (resto)    | hunter, warlock, warrior (fury)
    //   P3 druid (bear)   | paladin (holy)    | druid (balance), rogue, priest (shadow)
    //   P4 warrior (prot) | druid (resto)     | paladin (ret), shaman (enh), warrior (arms)
    //   P5 death knight (blood) | shaman (resto) | hunter, mage, death knight (unholy)
    enum class SeatRole : uint8_t { Tank, Healer, Dps };

    struct PartySeat
    {
        SeatRole role;
        uint8_t classId;  // SharedDefines.h class id
        int specNo;       // premade spec index, kKeepSpec: the randomizer's spec
    };

    constexpr int kPartyLegacy = 0;
    constexpr int kPartyMax = 5;

    inline std::vector<PartySeat> PartySeats(int party)
    {
        constexpr uint8_t warrior = 1, paladin = 2, hunter = 3, rogue = 4, priest = 5, dk = 6, shaman = 7, mage = 8,
                          warlock = 9, druid = 11;
        constexpr SeatRole T = SeatRole::Tank, H = SeatRole::Healer, D = SeatRole::Dps;
        switch (party)
        {
            case 1:
                return {{T, warrior, 2}, {H, priest, 1}, {D, warrior, 0}, {D, mage, kKeepSpec}, {D, rogue, kKeepSpec}};
            case 2:
                return {{T, paladin, 1}, {H, shaman, 2}, {D, hunter, kKeepSpec}, {D, warlock, kKeepSpec}, {D, warrior, 1}};
            case 3:
                return {{T, druid, 1}, {H, paladin, 0}, {D, druid, 0}, {D, rogue, kKeepSpec}, {D, priest, 2}};
            case 4:
                return {{T, warrior, 2}, {H, druid, 2}, {D, paladin, 2}, {D, shaman, 1}, {D, warrior, 0}};
            case 5:
                return {{T, dk, 0}, {H, shaman, 2}, {D, hunter, kKeepSpec}, {D, mage, kKeepSpec}, {D, dk, 2}};
            default:
                return {};
        }
    }

    // The lowest level a party can be formed at: a seat's spec or pull tool does not exist below it.
    // P2: a Protection paladin has Righteous Fury and Hand of Reckoning from 16. P3: the bear is learned
    // at 10, and 16 is the lowest level a dungeon of the campaigns is run at; below level 20 there is no
    // cat form and a Feral druid is a bear for mod-playerbots, at 20 and 21 the talents are set so that
    // Thick Hide keeps it one (BearTalentLink), from 22 the premade build has it. P5: death knights
    // start at 55.
    constexpr uint32_t kPartyMinLevel[kPartyMax + 1] = {0, 0, 16, 16, 0, 55};

    inline bool PartyUsableAt(int party, uint32_t level)
    {
        return party >= 0 && party <= kPartyMax && level >= kPartyMinLevel[party];
    }

    // "P1".."P5" for telemetry; empty for the legacy party.
    inline std::string PartyName(int party)
    {
        return party >= 1 && party <= kPartyMax ? "P" + std::to_string(party) : std::string();
    }

    // party_id of a run's records: P1-P5, "legacy" for a campaign that has a party set when none of its slots
    // could be formed at the dungeon's level (the single party was sent in), empty for a campaign without a set.
    inline std::string PartyId(int party, bool setNamed)
    {
        return party >= 1 && party <= kPartyMax ? PartyName(party) : setNamed ? std::string("legacy") : std::string();
    }

    // scenario_id's profile part: the legacy party keeps its name, so a campaign without a party set
    // reads as before.
    inline std::string PartyProfile(int party)
    {
        if (party < 1 || party > kPartyMax)
            return "bot5-wtank-phealer-wmr-dps-lfg-target-level";
        return "p" + std::to_string(party) + "-bot5-lfg-target-level";
    }

    // The party number in a scenario_id's profile ("p2-bot5-..." -> 2), 0 for any other profile.
    inline int PartyOfProfile(std::string_view profile)
    {
        if (profile.size() >= 3 && profile[0] == 'p' && profile[1] >= '1' && profile[1] <= char('0' + kPartyMax) &&
            profile[2] == '-')
            return profile[1] - '0';
        return 0;
    }

    // ValidationPartySet: the slots of the rotation, e.g. "1 2 3 4/5" - a slot is a party, or "a/b": party
    // b where b can be formed at the dungeon's level, else a. Numbers 1-5, separated by blanks or
    // commas; an entry that is none of these is not a slot (`bad` counts them).
    struct PartySlot
    {
        int party;        // 1-5
        int replacement;  // 0 = none, else 1-5
    };

    inline std::vector<PartySlot> ParsePartySet(std::string_view text, uint32_t* bad = nullptr)
    {
        std::vector<PartySlot> slots;
        uint32_t invalid = 0;
        size_t i = 0;
        while (i < text.size())
        {
            while (i < text.size() && (text[i] == ' ' || text[i] == ',' || text[i] == '\t'))
                ++i;
            size_t const start = i;
            while (i < text.size() && text[i] != ' ' && text[i] != ',' && text[i] != '\t')
                ++i;
            std::string_view const tok = text.substr(start, i - start);
            if (tok.empty())
                continue;
            auto const digit = [](char c) { return c >= '1' && c <= char('0' + kPartyMax); };
            if (tok.size() == 1 && digit(tok[0]))
                slots.push_back({tok[0] - '0', 0});
            else if (tok.size() == 3 && digit(tok[0]) && tok[1] == '/' && digit(tok[2]) && tok[0] != tok[2])
                slots.push_back({tok[0] - '0', tok[2] - '0'});
            else
                ++invalid;
        }
        if (bad)
            *bad = invalid;
        return slots;
    }

    // The party of one run: the slots that can be formed at `level` (a slot "a/b" is b when b can be,
    // else a), taken in turn by the run's pass number, shifted by the dungeon's place in the
    // campaign's list so the first runs of a campaign do not all send the same party. The party is a
    // function of the run (dungeon, pass) alone: no order in which runs end, and no retry, moves it,
    // and over passes 1..4n of a dungeon with n usable slots every slot has exactly 4 runs. 0 = no slot
    // can be formed at that level (the caller uses the legacy party).
    inline int PartyForRun(std::vector<PartySlot> const& slots, uint32_t level, uint32_t pass, uint32_t dungeonIndex)
    {
        std::vector<int> usable;
        for (PartySlot const& s : slots)
        {
            int const party = s.replacement && PartyUsableAt(s.replacement, level) ? s.replacement
                              : PartyUsableAt(s.party, level)                      ? s.party
                                                                                   : 0;
            if (party)
                usable.push_back(party);
        }
        if (usable.empty())
            return 0;
        uint32_t const turn = (pass ? pass - 1 : 0) + dungeonIndex;
        return usable[turn % usable.size()];
    }

    // Whether a bot whose spec points are mostly in `tab` already has the seat's spec, so the spec is
    // not set again (and the gear for it not made again). The bear and the cat share the Feral tab:
    // the bear needs to be one (DruidBears), the other seats to be a tank (PlayerbotAI::IsTank with bySpec).
    inline bool SeatSpecMet(uint8_t classId, int specNo, int tab, bool tanking)
    {
        if (specNo < 0)
            return true;
        if (classId == 11 && specNo == 1)  // druid bear
            return tab == 1 && tanking;
        return tab == specNo;
    }

    // Whether mod-playerbots makes a Feral druid a bear (AiFactory::AddDefaultCombatStrategies): it plays the cat
    // when it knows Cat Form (level 20) and has not got Thick Hide 3/3 (aura 16931), the bear otherwise.
    inline bool DruidBears(bool knowsCatForm, bool hasThickHide)
    {
        return !knowsCatForm || hasThickHide;
    }

    // Thick Hide 3/3 (Feral tab, row 1, column 2, behind five points in the tab) comes at 13 talent points (level
    // 22) in the premade bear build. At 20 and 21 (11 and 12 points) the build is set from this link instead:
    // Ferocity 5, Feral Instinct 3, (Savage Fury 1 at 21), Thick Hide 3, in PlayerbotAIConfig::
    // ParseTempTalentsOrder's order, the Feral tab sorted by row and column (Ferocity, Feral Aggression, Feral
    // Instinct, Savage Fury, Thick Hide, ...). Empty where the premade build does it.
    inline std::string BearTalentLink(uint32_t level)
    {
        if (level == 20)
            return "-50303";
        if (level == 21)
            return "-50313";
        return std::string();
    }

    // A damage dealer that is ready: neither a tank nor a healer by its spec.
    inline bool DpsSpecReady(bool tanking, bool healing)
    {
        return !tanking && !healing;
    }

    // The talents of a spec that was set are on the bot: a premade spec that has no link for the class
    // (Playerbots.PremadeSpecLink.<class>.<index> unset) applies nothing and leaves the bot with no
    // points spent - a bot that then reads as no tank and no healer would pass DpsSpecReady. Below
    // level 10 there are no talent points to spend.
    inline bool DpsTalentsApplied(uint32_t level, uint32_t pointsSpent)
    {
        return level < 10 || pointsSpent > 0;
    }

    // ---- Simulated player (test tool) -------------------------------------------------------
    // What the simulated player of a validation party does next. Once a minute the script draws a
    // number in [0, 1000) and picks an action with these chances (per mille); the durations keep
    // every absence under two minutes at the default absence scale - below the shortest bound a
    // session sets for a missing real player (the recovery abort after act + escalate, 120 s by
    // default; a session that waits for its player waits longer) - so a scripted absence does not
    // end the run, except leaving the group, which ends it as it would for a player. The absence
    // scale of the test tool stretches the durations to exercise those bounds on purpose.
    enum class SimAction : uint8_t
    {
        Follow,   // plays along (its own follow and class AI)
        Lag,      // stays behind for a while
        Still,    // stands still briefly
        Away,     // marked away (AFK) and standing
        Die,      // dies; comes back after a while (accepts a resurrection)
        Logout,   // logs out and back in
        Leave,    // leaves the group (ends the run)
        Rest,     // runs out of mana: says so in party chat, stands, drinks, says when it is ready
    };

    inline char const* ToString(SimAction a)
    {
        switch (a)
        {
            case SimAction::Follow: return "follow";
            case SimAction::Lag:    return "lag";
            case SimAction::Still:  return "still";
            case SimAction::Away:   return "away";
            case SimAction::Die:    return "die";
            case SimAction::Logout: return "logout";
            case SimAction::Leave:  return "leave";
            case SimAction::Rest:   return "rest";
        }
        return "?";
    }

    constexpr uint32_t kSimDecideMs = 60000;
    // per mille per decision, in this order: lag, still, away, die, logout, leave, rest (rest is
    // last: the ranges before it do not depend on it)
    constexpr uint32_t kSimChances[7] = {60, 50, 30, 20, 15, 3, 50};

    inline SimAction ChooseSimAction(uint32_t roll, bool partyInCombat)
    {
        uint32_t edge = 0;
        SimAction const order[7] = {SimAction::Lag, SimAction::Still, SimAction::Away, SimAction::Die,
                                    SimAction::Logout, SimAction::Leave, SimAction::Rest};
        for (int i = 0; i < 7; ++i)
        {
            edge += kSimChances[i];
            if (roll < edge)
            {
                // a player does not walk away, log out or sit down to drink in the middle of a fight
                if (partyInCombat && order[i] != SimAction::Die)
                    return SimAction::Follow;
                return order[i];
            }
        }
        return SimAction::Follow;
    }

    // What the simulated player types when it rests, from its seeded draw: the spellings a player uses
    // (case and a mark after the word vary), to be read by the same parser as a real player's words.
    inline char const* SimRestSay(uint32_t roll)
    {
        static constexpr char const* kSays[] = {"oom", "OOM!", "Mana", "drinking", "Drinking."};
        return kSays[roll % 5];
    }
    inline char const* SimReadySay(uint32_t roll)
    {
        static constexpr char const* kSays[] = {"ready", "Ready!", "READY.", "Ready"};
        return kSays[roll % 4];
    }
    // The mana it has left when it says so, in percent: well under kPlayerRestManaPct.
    inline uint32_t SimRestManaPct(uint32_t roll) { return 5 + roll % 21; }

    // Where a simulated player's event goes: into its session's record when the session's leader can be
    // resolved right now, held for a while when the session still exists but its leader cannot be
    // resolved at this instant (the leader's AI is momentarily gone), logged only when no session
    // exists. A held event is written as soon as the leader resolves, and dropped (logged) after the
    // bound below.
    enum class SimEventRoute : uint8_t
    {
        Write,
        Hold,
        LogOnly,
    };

    constexpr uint32_t kSimEventHoldMs = 60000;
    constexpr uint32_t kSimEventHoldMax = 16;

    inline SimEventRoute RouteSimEvent(bool leaderResolved, bool sessionExists)
    {
        return leaderResolved ? SimEventRoute::Write : sessionExists ? SimEventRoute::Hold : SimEventRoute::LogOnly;
    }

    inline bool SimEventHoldExpired(uint32_t heldMs)
    {
        return heldMs >= kSimEventHoldMs;
    }

    // The test tool's absence scale (AiPlayerbot.DungeonLead.ValidationSimAbsenceScale), in percent of
    // the durations below: 100 = as drawn (the default, and what earlier seeds reproduce); more
    // stretches every action's duration, so a campaign can exercise absences of several minutes.
    // Never below 100: the script does not play shorter than its own base.
    constexpr uint32_t kSimAbsenceScaleMin = 100;
    constexpr uint32_t kSimAbsenceScaleMax = 2000;

    inline uint32_t ClampSimAbsenceScale(uint32_t scalePct)
    {
        return scalePct < kSimAbsenceScaleMin ? kSimAbsenceScaleMin
               : scalePct > kSimAbsenceScaleMax ? kSimAbsenceScaleMax : scalePct;
    }

    // How long an action lasts, from a second draw in [0, 1000): min + draw spread over the range,
    // then scaled. At the default scale (100) the durations are 10 s to 90 s - below the shortest
    // bound a session sets for a missing player; a larger scale deliberately exceeds it.
    inline uint32_t SimActionMs(SimAction a, uint32_t roll, uint32_t scalePct = kSimAbsenceScaleMin)
    {
        uint32_t lo = 0, hi = 0;
        switch (a)
        {
            case SimAction::Lag:    lo = 20000; hi = 60000; break;
            case SimAction::Still:  lo = 10000; hi = 30000; break;
            case SimAction::Away:   lo = 30000; hi = 90000; break;
            case SimAction::Die:    lo = 15000; hi = 50000; break;
            case SimAction::Logout: lo = 30000; hi = 90000; break;
            case SimAction::Rest:   lo = 15000; hi = 45000; break;
            default: return 0;
        }
        uint32_t const base = lo + (hi - lo) * (roll % 1000) / 1000;
        uint32_t const scale = ClampSimAbsenceScale(scalePct);
        return scale == kSimAbsenceScaleMin ? base : uint32_t(uint64_t(base) * scale / 100);
    }

    // ---- Start from the dungeon queue (AiPlayerbot.DungeonLead.QueueAutoStart) ---------------
    struct QueueStartFacts
    {
        bool lfgGroup = false;         // a group the dungeon finder formed
        bool inDungeon = false;        // the player is inside the group's dungeon
        bool routeKnown = false;       // the module has a route for it
        bool playerPresent = false;    // at least one real player (or simulated player) in the group
        bool tankIsPlayer = false;     // the group's tank is a real player
        bool tankBotReady = false;     // a bot tank is in the dungeon with the player
        bool sessionRunning = false;   // someone in the group already leads a session
        bool inCombat = false;
    };

    enum class QueueStart : uint8_t
    {
        Nothing,        // not a dungeon-finder group with a player in its dungeon
        SessionSeen,    // a session of any origin leads the group: the queue start never starts one there
        Wait,           // not yet: the tank is not in, or a fight is on
        Start,          // the bot tank leads the run (origin queue)
        PlayerTanks,    // the player is the tank: they lead, the module does nothing
        NotSupported,   // no route for this dungeon: one short message to the party
    };

    inline QueueStart DecideQueueStart(QueueStartFacts const& f)
    {
        if (!f.lfgGroup || !f.playerPresent || !f.inDungeon)
            return QueueStart::Nothing;
        if (f.sessionRunning)
            return QueueStart::SessionSeen;
        if (f.tankIsPlayer)
            return QueueStart::PlayerTanks;
        if (!f.routeKnown)
            return QueueStart::NotSupported;
        if (!f.tankBotReady || f.inCombat)
            return QueueStart::Wait;
        return QueueStart::Start;
    }

    // Whether a running session takes one of the CanaryMaxConcurrent slots: an auto-canary session
    // always does; a test session does when its master is a simulated player (a validation party,
    // however it was started). A real player's own `startdungeon test` never does.
    inline bool SessionHoldsCanarySlot(bool autoCanaryOrigin, bool testMode, bool masterIsSimulated)
    {
        return autoCanaryOrigin || (testMode && masterIsSimulated);
    }

    // A validation party waiting in the dungeon finder holds a concurrency slot only while its tank is
    // still leased and it has not waited past the bound; a released or timed-out party holds none.
    inline bool QueuedPartyStale(bool tankLeased, uint32_t waitedMs, uint32_t timeoutMs)
    {
        return !tankLeased || waitedMs >= timeoutMs;
    }

    // After the dungeon finder reports a queue session's dungeon finished, the bots leave the group
    // after this long (the player has the loot window and the dungeon finder's teleport out).
    constexpr uint32_t kQueueBreakupDelayMs = 30000;

    // How the end of a queue session's route is told and handled. The bots leave the group only when
    // the dungeon finder itself reports the dungeon finished: a route that ends short of the
    // dungeon's real end (a partial model, a mandatory stop that failed) or ends before the finder
    // credits the last boss leaves the party in place with the lead handed back.
    enum class QueueRunEnd : uint8_t
    {
        Finished,       // the finder reports the dungeon finished: thank, hand back, bots leave later
        RouteDone,      // the whole dungeon is modeled and its route done, the finder does not show it finished yet
        ModelDone,      // the modeled route is done, parts of the dungeon are not modeled
        RouteEnded,     // the route ended short: a mandatory stop failed or nothing could be checked
    };

    inline char const* ToString(QueueRunEnd e)
    {
        switch (e)
        {
            case QueueRunEnd::Finished:  return "finished";
            case QueueRunEnd::RouteDone: return "route_done";
            case QueueRunEnd::ModelDone: return "model_done";
            case QueueRunEnd::RouteEnded: return "route_ended";
        }
        return "?";
    }

    inline QueueRunEnd DecideQueueRunEnd(bool finderFinished, bool routeComplete, bool fullScope)
    {
        if (finderFinished)
            return QueueRunEnd::Finished;
        if (!routeComplete)
            return QueueRunEnd::RouteEnded;
        return fullScope ? QueueRunEnd::RouteDone : QueueRunEnd::ModelDone;
    }

    // ---- Session hygiene -------------------------------------------------------------------
    // A session exists as one entry per leader, created by StartSession only; strategies are the
    // session's marks on the bot. These decide what happens where the two disagree.

    // A bot that carries the leader strategy ("dungeon lead") without a session of its own - it
    // came back from a logout with the strategies the bot store kept, or a session ended without
    // taking them off. It must not act on them: what a session adds is taken off (the Orphan*Strips
    // lists) and the cleaned set is saved, so it does not come back. A follower's own mark
    // ("dungeon lead run back") is inert without a session and is left alone on a follower.
    enum class OrphanStep : uint8_t
    {
        Keep,
        StripStrategies,
    };

    inline OrphanStep DecideOrphan(bool hasSession, bool leaderStrategyOn)
    {
        return !hasSession && leaderStrategyOn ? OrphanStep::StripStrategies : OrphanStep::Keep;
    }

    // What a session adds that a bot without a session has no use for, per engine: the leader
    // strategy in the non-combat and combat engines, the pull strategy ("grind") and the mark
    // strategy ("mark rti") it switches on, and the dead engine's run back. What a session switched
    // off ("loot", "rpg", ...) cannot be told from what the bot had off before, and the combat
    // strategy "cc" is a stock one: both stay as they are. Used with StrategyDelta, so only what the
    // bot actually has is named.
    inline std::vector<OwnedStrategy> const& OrphanNonCombatStrips()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", false}, {"grind", false}};
        return v;
    }
    inline std::vector<OwnedStrategy> const& OrphanCombatStrips()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", false}, {"mark rti", false}};
        return v;
    }
    inline std::vector<OwnedStrategy> const& OrphanDeadStrips()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead run back", false}};
        return v;
    }

    // What "stopdungeon" does for the bot that heard it. Nothing may be written for a bot that has
    // no session: no event, no run row, no reset.
    enum class StopRequest : uint8_t
    {
        Nothing,      // no session, no leader strategy
        CleanOrphan,  // no session, but the leader strategy is on
        StopSession,
    };

    inline StopRequest DecideStopRequest(bool hasSession, bool leaderStrategyOn)
    {
        if (hasSession)
            return StopRequest::StopSession;
        return DecideOrphan(false, leaderStrategyOn) == OrphanStep::StripStrategies ? StopRequest::CleanOrphan
                                                                                      : StopRequest::Nothing;
    }

    // A session whose leader has left the world (logged out, or gone from the object map): no AI is
    // left to stop it, so its run is closed out from the state alone. A session that was already
    // stopped (only the leader handback was pending) has its result written - it is just dropped.
    // The leader's logout ends the session at once; the logout of a member bot or of the session's
    // player does not (the party's own recovery and the wait for the player decide).
    enum class GoneLeaderStep : uint8_t
    {
        Nothing,   // no session
        DropOnly,  // Stopping: the result is written already
        CloseOut,
    };

    inline GoneLeaderStep DecideGoneLeader(bool hasSession, LeadState state)
    {
        if (!hasSession)
            return GoneLeaderStep::Nothing;
        return state == LeadState::Stopping ? GoneLeaderStep::DropOnly : GoneLeaderStep::CloseOut;
    }

    // A "startdungeon" heard in the bot's map thread starts its session in the world thread. The
    // same facts decide it when it is heard and again when it runs; the order is the order of the
    // messages the player gets.
    struct DeferredStartFacts
    {
        bool botPresent = false;       // online, in the world, with an AI
        bool masterPresent = false;    // the player who asked is still online
        bool hasGroup = false;
        bool inFiveMan = false;
        bool requesterMayLead = false; // the bot already leads the group, or the asker does
    };

    enum class DeferredStart : uint8_t
    {
        Start,
        BotGone,
        MasterGone,
        NoGroup,
        NotInDungeon,
        NotLeader,
    };

    inline DeferredStart DecideDeferredStart(DeferredStartFacts const& f)
    {
        if (!f.botPresent)
            return DeferredStart::BotGone;
        if (!f.masterPresent)
            return DeferredStart::MasterGone;
        if (!f.hasGroup)
            return DeferredStart::NoGroup;
        if (!f.inFiveMan)
            return DeferredStart::NotInDungeon;
        return f.requesterMayLead ? DeferredStart::Start : DeferredStart::NotLeader;
    }

    // The list of requests waiting for the world thread is bounded. A request is a duplicate when the
    // last request waiting for the same bot is of the same kind: a whisper repeated at once is the
    // same request, but start, stop, start is three requests - the last one is not the first again.
    constexpr uint32_t kMaxDeferredRequests = 64;

    struct DeferredKey
    {
        uint8_t kind = 0;   // 0 start, 1 stop
        uint64_t bot = 0;   // raw guid
    };

    inline bool IsDuplicateRequest(std::vector<DeferredKey> const& waiting, DeferredKey const& key)
    {
        for (auto it = waiting.rbegin(); it != waiting.rend(); ++it)
            if (it->bot == key.bot)
                return it->kind == key.kind;
        return false;
    }

    enum class DeferredEnqueue : uint8_t
    {
        Queue,
        Duplicate,
        Full,
    };

    inline DeferredEnqueue DecideDeferredEnqueue(uint32_t pending, bool duplicate)
    {
        if (duplicate)
            return DeferredEnqueue::Duplicate;
        return pending >= kMaxDeferredRequests ? DeferredEnqueue::Full : DeferredEnqueue::Queue;
    }

    // A request waits for the bot it is for: one that is mid-teleport is out of the world for a moment
    // and is tried again, for at most kDeferredWaitMs; then the asker is told.
    constexpr uint32_t kDeferredWaitMs = 10000;

    struct DeliveryFacts
    {
        bool connected = false;  // the bot is logged in
        bool inWorld = false;
        bool hasAi = false;
        uint32_t waitedMs = 0;
    };

    enum class Delivery : uint8_t
    {
        Run,
        Retry,
        GiveUp,  // out of the world past the limit: tell the asker
        Gone,    // logged out, or not a bot: nobody to run it for
    };

    inline Delivery DecideDelivery(DeliveryFacts const& f)
    {
        if (!f.connected)
            return Delivery::Gone;
        if (f.inWorld)
            return f.hasAi ? Delivery::Run : Delivery::Gone;
        return f.waitedMs < kDeferredWaitMs ? Delivery::Retry : Delivery::GiveUp;
    }

    // The next-step action is asked "useful?" on every AI tick and that answer drives the brain. It
    // is evaluated once per world tick: a second question in the same tick gets the first answer and
    // repeats nothing. `tickMs` is -1 until the first evaluation.
    struct TickMemo
    {
        int64_t tickMs = -1;
        bool verdict = false;
    };

    inline bool MemoHolds(TickMemo const& memo, int64_t tickMs)
    {
        return memo.tickMs == tickMs;
    }

    inline void MemoRemember(TickMemo& memo, int64_t tickMs, bool verdict)
    {
        memo.tickMs = tickMs;
        memo.verdict = verdict;
    }

    // ---------------------------------------------------------------------------------------
    // What the enemies cast in a fight
    // ---------------------------------------------------------------------------------------
    // The casts of the hostile creatures that fight a dungeon session's party are noted by the core's spell hooks, in
    // one small book per instance that has a session: a cast with a cast time (or a channel) when it begins, when it
    // completes (the spell goes off, a channel starts), and when it is cancelled before that; a channel when it is cut
    // short; a cast without a cast time only when it goes off. The cancel of a cast is credited to a member's interrupt
    // (who, with which spell) when that interrupt was cast at the unit a moment before, to a member's stun or silence
    // that is on the caster, or to nothing in particular; the caster's death comes first. The notes of a fight are
    // written as one `enemy_casts` event when it ends, with the completed casts shortly before a member's death marked.
    enum class CastKind : uint8_t { Start, Done, Cancel, Cut };
    enum class CastEnd : uint8_t { None, Interrupted, Controlled, Other, Self, CasterDied };
    // Whom a cast can hit: anyone near (an area, a cone, no unit target), a named unit, or the caster itself.
    enum class CastAim : uint8_t { Area, Unit, Self };

    constexpr uint32_t kCastNotesMax = 1024;          // per instance; the oldest go first
    constexpr uint32_t kCastKicksMax = 16;            // interrupt spells seen and not yet matched, per instance
    constexpr uint32_t kCastNoteMaxAgeMs = 600000;    // notes of a fight that nobody wrote down
    constexpr uint32_t kCastInterruptMatchMs = 100;   // the interrupt's effect cancels the cast inside the interrupt's own cast
    constexpr uint32_t kCastBeforeDeathMs = 4500;     // a completed cast this close before a death is "before a death"
    constexpr uint32_t kCastChannelSpanMaxMs = 30000;
    constexpr uint32_t kCastFoughtMs = 15000;         // a caster with a note this recent was fighting a moment ago
    constexpr uint32_t kCastRowsMax = 12;
    constexpr uint32_t kCastSlots = 128;              // instances with a session that are looked at at the same time

    // The core's Spell states, as the cancel hook sees them (the state the spell was in when it was cancelled).
    constexpr uint32_t kSpellStatePreparing = 1;  // the cast bar
    constexpr uint32_t kSpellStateCasting = 2;    // a channel in progress
    constexpr uint32_t kSpellStateDelayed = 5;    // gone off, the projectile is in flight

    // A member (or its pet) that interrupted or held a caster.
    struct CastBy
    {
        std::string name;
        std::string role;
        std::string cls;
        std::string spell;
        std::string how;  // "interrupt" or "control"
        bool operator==(CastBy const& o) const
        {
            return name == o.name && role == o.role && cls == o.cls && spell == o.spell && how == o.how;
        }
    };

    struct CastNote
    {
        uint32_t ts = 0;
        CastKind kind = CastKind::Start;
        CastEnd end = CastEnd::None;
        uint32_t casterEntry = 0;
        uint64_t casterGuid = 0;
        uint32_t spellId = 0;
        CastAim aim = CastAim::Area;
        uint64_t targetGuid = 0;  // the explicit unit target, for CastAim::Unit
        bool timed = true;        // a cast time or a channel (a note with a start), not an instant cast
        bool harmful = true;      // a positive spell cannot kill a member
        uint32_t spanMs = 0;      // a channel: how long it works (the planned length, then the real one when cut)
        CastBy by;                // the interrupter or holder, for Interrupted and Controlled
        bool preDeath = false;
    };

    struct CastKick
    {
        uint32_t ts = 0;
        uint64_t targetGuid = 0;
        CastBy by;
    };

    struct CastBook
    {
        std::deque<CastNote> notes;
        std::vector<CastKick> kicks;
        uint32_t dropped = 0;       // notes lost to the bound
        uint32_t droppedKicks = 0;  // interrupt spells lost to the bound
    };

    inline uint64_t CastInstanceKey(uint32_t mapId, uint32_t instanceId) { return (uint64_t(mapId) << 32) | instanceId; }

    // The caster's last note of this spell is a start: the cast is under way.
    inline bool CastUnderWay(CastBook const& book, uint64_t caster, uint32_t spellId)
    {
        for (auto it = book.notes.rbegin(); it != book.notes.rend(); ++it)
            if (it->casterGuid == caster && it->spellId == spellId)
                return it->kind == CastKind::Start;
        return false;
    }

    // A cast that went off while its caster is alive and no longer in combat: the core clears the combat flag with the
    // death of the last member, before the spell's own hook runs. It belongs to the fight when its start was noted, or
    // when it is harmful and was aimed at a player or its caster has a note of the last seconds.
    inline bool CastEndsFight(CastBook const& book, CastNote const& n, bool atPlayer)
    {
        if (n.timed && CastUnderWay(book, n.casterGuid, n.spellId))
            return true;
        if (!n.harmful)
            return false;
        if (atPlayer)
            return true;
        for (auto it = book.notes.rbegin(); it != book.notes.rend() && n.ts - it->ts <= kCastFoughtMs; ++it)
            if (it->casterGuid == n.casterGuid)
                return true;
        return false;
    }

    inline void CastPushRaw(CastBook& book, CastNote const& n)
    {
        if (book.notes.size() >= kCastNotesMax)
        {
            book.notes.pop_front();
            ++book.dropped;
        }
        book.notes.push_back(n);
    }

    // The end of a cast whose start is not in the book (it began before the creature was in combat, or the start went
    // with the fight before) brings its start with it, so every end has one.
    inline void CastPush(CastBook& book, CastNote const& n)
    {
        if (n.timed && (n.kind == CastKind::Done || n.kind == CastKind::Cancel) && !CastUnderWay(book, n.casterGuid, n.spellId))
        {
            CastNote start = n;
            start.kind = CastKind::Start;
            start.end = CastEnd::None;
            start.by = {};
            CastPushRaw(book, start);
        }
        CastPushRaw(book, n);
    }

    // Takes the notes of the fight that began at `fightStartTs` (0 = all) from the book; notes too old for any fight go.
    inline std::vector<CastNote> CastTakeFight(CastBook& book, uint32_t now, uint32_t fightStartTs)
    {
        std::vector<CastNote> taken;
        std::deque<CastNote> rest;
        for (CastNote& n : book.notes)
        {
            if (int32_t(now - n.ts) > int32_t(kCastNoteMaxAgeMs))
                continue;
            if (!fightStartTs || int32_t(n.ts - fightStartTs) >= -3000)
                taken.push_back(std::move(n));
            else
                rest.push_back(std::move(n));
        }
        book.notes.swap(rest);
        return taken;
    }

    // An interrupt spell of a member is about to be cast at `target`. Expired records go, fresh ones of other casters
    // stay; when the book is full the new record is dropped (and counted).
    inline void CastNoteKick(CastBook& book, uint32_t now, uint64_t target, CastBy const& by)
    {
        book.kicks.erase(std::remove_if(book.kicks.begin(), book.kicks.end(),
                                        [&](CastKick const& k) { return now - k.ts > kCastInterruptMatchMs || k.targetGuid == target; }),
                         book.kicks.end());
        if (book.kicks.size() >= kCastKicksMax)
        {
            ++book.droppedKicks;
            return;
        }
        book.kicks.push_back({now, target, by});
    }

    // A cast of `target` was cancelled: the interrupt aimed at it within the match window, taken from the book.
    inline bool CastClaimKick(CastBook& book, uint32_t now, uint64_t target, CastBy& out)
    {
        for (auto it = book.kicks.begin(); it != book.kicks.end(); ++it)
            if (it->targetGuid == target)
            {
                bool const fresh = now - it->ts <= kCastInterruptMatchMs;
                if (fresh)
                    out = it->by;
                book.kicks.erase(it);
                return fresh;
            }
        return false;
    }

    // The interrupt spell finished its own cast: whatever it cancelled is cancelled by now, the record is spent.
    inline void CastSpendKick(CastBook& book, uint64_t target, CastBy const& by)
    {
        book.kicks.erase(std::remove_if(book.kicks.begin(), book.kicks.end(),
                                        [&](CastKick const& k) { return k.targetGuid == target && k.by == by; }),
                         book.kicks.end());
    }

    struct CastCancelFacts
    {
        bool casterDead = false;
        bool kicked = false;      // a member's interrupt aimed at it a moment before
        bool controlled = false;  // a member's stun or silence is on it
        bool bySelf = false;
    };

    inline CastEnd ClassifyCastCancel(CastCancelFacts const& f)
    {
        if (f.casterDead)
            return CastEnd::CasterDied;
        if (f.kicked)
            return CastEnd::Interrupted;
        if (f.controlled)
            return CastEnd::Controlled;
        return f.bySelf ? CastEnd::Self : CastEnd::Other;
    }

    // What a cancel is, by the state the spell was in: the cast bar cancelled (a cast that does not complete), a
    // channel cut short (it counted as completed when it began), or a spell that had gone off already (a projectile
    // in flight; nothing to count again).
    enum class CastCancelRole : uint8_t { Ignore, Abort, Cut };

    inline CastCancelRole CastCancelRoleFor(bool channeled, uint32_t spellState)
    {
        if (spellState == kSpellStatePreparing)
            return CastCancelRole::Abort;
        if (spellState == kSpellStateCasting && channeled)
            return CastCancelRole::Cut;
        return CastCancelRole::Ignore;
    }

    // A channel was cut: the cut is noted and the channel's own note learns how long it really worked.
    inline void CastPushCut(CastBook& book, CastNote const& cut)
    {
        for (auto it = book.notes.rbegin(); it != book.notes.rend(); ++it)
            if (it->kind == CastKind::Done && it->casterGuid == cut.casterGuid && it->spellId == cut.spellId && it->spanMs)
            {
                it->spanMs = std::min<uint32_t>(it->spanMs, cut.ts - it->ts);
                break;
            }
        CastPush(book, cut);
    }

    // A member died at `deathTs`: the completed harmful casts that could have killed it are marked - aimed at it or
    // at nobody in particular (an area, a cone: whoever it was aimed at), not at the caster itself - from
    // kCastBeforeDeathMs before the death, a channel until that long after it ended.
    template <typename Notes>
    inline void MarkCastsBeforeDeath(Notes& notes, uint64_t memberGuid, uint32_t deathTs)
    {
        for (CastNote& n : notes)
        {
            if (n.kind != CastKind::Done || n.preDeath || !n.harmful || n.aim == CastAim::Self)
                continue;
            if (n.aim == CastAim::Unit && n.targetGuid != memberGuid)
                continue;
            int32_t const since = int32_t(deathTs - n.ts);
            if (since >= 0 && uint32_t(since) <= n.spanMs + kCastBeforeDeathMs)
                n.preDeath = true;
        }
    }

    struct CastByCount
    {
        CastBy by;
        uint32_t n = 0;
    };

    struct CastRow
    {
        uint32_t casterEntry = 0;
        uint32_t spellId = 0;
        uint32_t started = 0;       // casts with a cast time or a channel that began
        uint32_t completed = 0;     // ... that went off (a channel: began)
        uint32_t instant = 0;       // casts without a cast time that went off
        uint32_t interrupted = 0;
        uint32_t controlled = 0;
        uint32_t other = 0;
        uint32_t self = 0;
        uint32_t died = 0;
        uint32_t cut = 0;           // channels cut short
        uint32_t cutInterrupted = 0;
        uint32_t cutControlled = 0;
        uint32_t noOutcome = 0;     // began and neither went off nor was cancelled: failed its last check, or still on
        uint32_t preDeath = 0;
        std::vector<CastByCount> by;  // who interrupted or held, with what
    };

    struct CastSummary
    {
        std::vector<CastRow> rows;  // the kCastRowsMax most telling
        uint32_t omitted = 0;       // rows left out
        CastRow total;
    };

    inline void CastCredit(CastRow& r, CastBy const& by)
    {
        auto b = std::find_if(r.by.begin(), r.by.end(), [&](CastByCount const& e) { return e.by == by; });
        if (b == r.by.end())
            r.by.push_back({by, 1});
        else
            ++b->n;
    }

    inline CastSummary AggregateCasts(std::vector<CastNote> const& notes)
    {
        std::vector<CastRow> all;
        CastSummary out;
        auto const add = [](CastRow& r, CastNote const& n)
        {
            switch (n.kind)
            {
                case CastKind::Start:
                    ++r.started;
                    break;
                case CastKind::Done:
                    ++(n.timed ? r.completed : r.instant);
                    r.preDeath += n.preDeath;
                    break;
                case CastKind::Cancel:
                case CastKind::Cut:
                {
                    bool const cut = n.kind == CastKind::Cut;
                    r.cut += cut;
                    switch (n.end)
                    {
                        case CastEnd::Interrupted:
                            ++(cut ? r.cutInterrupted : r.interrupted);
                            CastCredit(r, n.by);
                            break;
                        case CastEnd::Controlled:
                            ++(cut ? r.cutControlled : r.controlled);
                            CastCredit(r, n.by);
                            break;
                        case CastEnd::Other:      r.other += !cut; break;
                        case CastEnd::Self:       r.self += !cut; break;
                        case CastEnd::CasterDied: r.died += !cut; break;
                        case CastEnd::None:       break;
                    }
                    break;
                }
            }
        };
        for (CastNote const& n : notes)
        {
            auto it = std::find_if(all.begin(), all.end(),
                                   [&](CastRow const& r) { return r.casterEntry == n.casterEntry && r.spellId == n.spellId; });
            if (it == all.end())
            {
                all.push_back({});
                it = all.end() - 1;
                it->casterEntry = n.casterEntry;
                it->spellId = n.spellId;
            }
            add(*it, n);
            add(out.total, n);
        }
        auto const settle = [](CastRow& r)
        {
            uint32_t const ended = r.completed + r.interrupted + r.controlled + r.other + r.self + r.died;
            r.noOutcome = r.started > ended ? r.started - ended : 0;
        };
        for (CastRow& r : all)
            settle(r);
        settle(out.total);
        // the telling rows first: a cast before a death, an interrupt or a cut; then the busy ones
        auto const telling = [](CastRow const& r) { return r.preDeath || r.interrupted || r.cutInterrupted || r.controlled || r.cutControlled; };
        std::stable_sort(all.begin(), all.end(), [&](CastRow const& a, CastRow const& b)
                         {
                             if (telling(a) != telling(b))
                                 return telling(a);
                             uint32_t const wa = a.started + a.instant, wb = b.started + b.instant;
                             return wa != wb ? wa > wb : a.completed > b.completed;
                         });
        if (all.size() > kCastRowsMax)
        {
            out.omitted = uint32_t(all.size() - kCastRowsMax);
            all.resize(kCastRowsMax);
        }
        out.rows = std::move(all);
        return out;
    }

    // What is noted with a start: a cast that takes time, or a channel. Anything else is noted when it goes off.
    inline bool CastIsTimed(int32_t castTimeMs, bool channeled) { return castTimeMs > 0 || channeled; }
}

#endif
