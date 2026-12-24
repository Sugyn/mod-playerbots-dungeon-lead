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
#include "DungeonThreat.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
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
        // The party does not wait for this member's mana, for this rest: a bot damage dealer that has not sat down to drink
        // kDpsDrinkGiveUpMs after it was first held for (no drink, a form that cannot), or a real player who said `ready`.
        bool manaGateOff = false;
        float healthPct = 100.0f;
        // What the harmful periodic damage auras on the member take, in % of its maximum health per second
        // (0 = none): an aura that damages by itself, out of combat, as King Dred's bite does.
        float dotPctPerSec = 0.0f;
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
        // The real player is in the water, far from the party, and the party holds on the ground it stands on (WaterHoldNext):
        // for the readiness the player is too far however near the leash is, so that nobody swims out to fetch him.
        bool waterHold = false;
        // The leader is waiting for a real player who was too far (MasterWaitNext): the player counts as too far
        // until he is back within the soft range, not just inside the leash.
        bool masterWaiting = false;
        // An enemy that counts (alive, no pet, totem or trigger, not one the session left out of its combat rule, within
        // kStaleCombatFarYd of a member that is not walking back from afar) has a party member as its victim, and it is not
        // stale (EnemyOnPartyHolds): nobody walks on or pulls while it does, whatever the combat flags say.
        bool enemyOnParty = false;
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
        float playerHealerManaPct = 50.0f;  // the same gate for a healer that is a real player (PlayerHealerManaPct)
        float dpsManaPct = 30.0f;           // a member who uses mana and is no healer: below this the party waits (0 = off)
    };

    // The mana a healer needs before the party goes on: a bot's is the lowest it fights with, a real
    // player's is higher (nothing makes him drink, and a pull with an empty healer is the party's
    // loss, not a bot's rule to keep).
    inline float HealerManaGate(PartyMemberFacts const& m, ReadinessPolicy const& p)
    {
        return m.isBot ? p.healerManaPct : p.playerHealerManaPct;
    }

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
        LowDpsMana,         // a member who uses mana and is no healer is below DpsManaPct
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
            case ReadyStatus::LowDpsMana:        return "a damage dealer is low on mana";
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
        // Drinking, LowHealth, LowHealerMana and LowDpsMana: the wait is for a real player only (no bot sits, is hurt or is a
        // healer low on mana). A resource wait of a player is bounded as a wait for the player is (DecidePlayerWait,
        // LivenessWaitsForPlayer), not by the recovery windows or the stall limit.
        bool byPlayer = false;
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

    // A validation run that never got going (a bot short, a party that did not assemble) goes back to
    // the queue, `requeues` times so far, at most `cap` times; the run after that counts as lost. A
    // party that started is never queued again.
    inline bool RunRequeued(bool started, uint32_t requeues, uint32_t cap)
    {
        return !started && requeues < cap;
    }

    // A test bot of the pool waiting for its party (a lease that is Ready and in no group) stands where
    // its character was left, often among creatures that are many levels above it, and is killed there
    // before the party comes. A cross-map teleport of a dead character is refused by the core without a
    // word (MapMgr::PlayerCannotEnter, unless its corpse lies in the instance), and the party then
    // misses the member. So the idle bot is kept alive and out of creatures' reach, and a bot that is
    // taken for a party is made alive and reachable again before it is sent anywhere.
    struct IdleBotFacts
    {
        bool reachable = true;  // logged in and not in the middle of a teleport: nothing can be done otherwise
        bool idle = true;       // Ready and in no group: waiting for a party
        bool alive = true;
        bool calmed = false;    // the pool made it immune to creatures
    };
    enum class IdleCare
    {
        Nothing,
        Revive,   // stand it up, then calm it
        Calm,     // immune to creatures until a party takes it
        Uncalm,   // a party took it (or it has a group): creatures may attack it again
    };
    inline IdleCare JudgeIdleBot(IdleBotFacts const& f)
    {
        if (!f.reachable)
            return IdleCare::Nothing;
        if (!f.idle)
            return f.calmed ? IdleCare::Uncalm : IdleCare::Nothing;
        if (!f.alive)
            return IdleCare::Revive;
        return f.calmed ? IdleCare::Nothing : IdleCare::Calm;
    }

    // A bot waits for a party while it is Ready, or while it is taken for the solo queue fill and stands in the
    // dungeon finder's queue (the finder brings it in: until it has a group it is as idle as a Ready bot, and
    // attackable creatures around its character would kill it or keep it in combat, so that it declines the
    // finder's proposal). A bot with a group, or one already on its way into a dungeon, is not waiting.
    inline bool BotWaitsForParty(bool ready, bool takenForQueue, bool inGroup, bool entering)
    {
        return (ready || takenForQueue) && !inGroup && !entering;
    }

    // What a bot of the queue fill needs before it can answer the finder's proposal: a dead bot or one in combat
    // declines it (the answer of the bot AI is a decline then), so it is stood up, or taken out of combat.
    enum class QueueBotCare
    {
        Nothing,
        StandUp,
        ClearCombat,
    };
    inline QueueBotCare JudgeQueueBot(bool alive, bool inCombat)
    {
        return !alive ? QueueBotCare::StandUp : inCombat ? QueueBotCare::ClearCombat : QueueBotCare::Nothing;
    }

    // What a bot needs before the pool teleports it into a dungeon (the first try and every retry): to be
    // alive, and to be attackable again (the dungeon is no place for a bot immune to creatures).
    struct TeleportPrep
    {
        bool revive = false;
        bool uncalm = false;
    };
    inline TeleportPrep PrepareForTeleport(bool alive, bool calmed)
    {
        return {!alive, calmed};
    }

    // A lease of the pool as a candidate for a party. A dead one is stood up, not left out: the party
    // would otherwise be one short (a dead bot was skipped, which cost whole runs).
    enum class PoolCandidate
    {
        Skip,
        Use,
        UseAfterRevive,
    };
    inline PoolCandidate JudgePoolCandidate(bool online, bool hasAi, bool grouped, bool alive)
    {
        if (!online || !hasAi || grouped)
            return PoolCandidate::Skip;
        return alive ? PoolCandidate::Use : PoolCandidate::UseAfterRevive;
    }

    // The group of a test party that is still gathering. Every member has to be in it for the core to
    // let the party into one instance: a far teleport into a dungeon is refused when the member stands
    // in a group other than that of the member already inside (the entry check of the instance map), and
    // a member that stands outside any group is sent out of the instance again after a minute. A bot of
    // the pool can be out of the party's group because it was still in a group of its own when the party
    // was formed (the core then leaves it in that one, and the party's group only holds its place), or
    // because it left the group afterwards, which can take the whole group with it (a group of two is
    // gone with the next leaver). What is done about it, for one bot at a time.
    struct PartyGroupFacts
    {
        bool groupExists = true;      // the party's group is still there
        bool inGroup = false;         // the bot's group is the party's
        bool inOtherGroup = false;    // the bot is in a group that is not the party's
        bool otherForeign = false;    // that group is not the party's own to change (see PartyGroupForeign)
        bool slotInGroup = false;     // the party's group still counts the bot as a member
        bool groupFull = false;       // and has no room for it
        bool isTank = false;          // the one that forms the group again when it is gone
    };
    enum class PartyGroupAfter
    {
        Nothing,
        Relink,   // the party's group has its slot: only the bot's own link to it is made again
        Join,     // added to the party's group
        Form,     // the group is gone: the tank makes it again
        Blocked,  // not the pool's to change, or no room: left as it is, and said
    };
    struct PartyGroupStep
    {
        bool leaveOther = false;  // out of the other group first
        PartyGroupAfter after = PartyGroupAfter::Nothing;
    };
    // A group a bot of the party stands in is the pool's to leave only when every one of its slots is a
    // member of this party: a slot of a player (online or not, a player who logged off keeps his place),
    // of another party's bot, of any other bot, or a battleground group makes it foreign, and leaving it
    // could disband a group of two that is not ours.
    inline bool PartyGroupForeign(bool battlegroundGroup, uint32_t slots, uint32_t slotsOfThisParty)
    {
        return battlegroundGroup || slotsOfThisParty < slots;
    }
    inline PartyGroupStep JudgePartyGroup(PartyGroupFacts const& f)
    {
        if (f.groupExists && f.inGroup)
            return {};
        // the others wait for the tank to make the group again; a bot that is no tank has nothing to do
        if (!f.groupExists && !f.isTank)
            return {};
        if (f.inOtherGroup && f.otherForeign)
            return {false, PartyGroupAfter::Blocked};
        if (!f.groupExists)
            return {f.inOtherGroup, PartyGroupAfter::Form};
        if (f.slotInGroup)
            return {f.inOtherGroup, PartyGroupAfter::Relink};
        if (f.groupFull)
            return {false, PartyGroupAfter::Blocked};
        return {f.inOtherGroup, PartyGroupAfter::Join};
    }

    inline bool MasterUnavailable(PartyFacts const& f)
    {
        MasterFacts const& m = f.master;
        return m.assigned && (!m.online || !m.alive || !m.inGroup);
    }

    // Hysteresis of the wait for a real player who is too far (beyond the leash, or on another map): the leader
    // stands still and goes on waiting until the player is within the soft range (not above the leash), so
    // that a player who is back inside the leash does not send the leader off on a walk that takes it
    // away from him again. Without it the wait ended the moment the distance fell under the leash and
    // began again a few yards later.
    inline float MasterWaitRelease(ReadinessPolicy const& p) { return std::min(p.softRange, p.leash); }
    // A player who is back within the leash and stands still (looting, at a vendor, reading a quest) does not come
    // any closer: the wait ends when he has stood still for kMasterStillMs, having moved under kMasterStillYd.
    constexpr uint32_t kMasterStillMs = 10u * 1000u;
    constexpr float kMasterStillYd = 3.0f;
    struct StillClock
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;  // where it stood when the clock last started
        uint32_t since = 0;                  // 0 = not running
    };
    // One pass: how long the player has stood within kMasterStillYd of the spot the clock started at (a move starts it
    // again there); 0 while `watching` is false.
    inline uint32_t StepStill(StillClock& c, bool watching, float x, float y, float z, uint32_t now)
    {
        uint32_t const stamp = now ? now : 1;
        if (!watching)
        {
            c = StillClock();
            return 0;
        }
        float const dx = x - c.x, dy = y - c.y, dz = z - c.z;
        if (!c.since || dx * dx + dy * dy + dz * dz >= kMasterStillYd * kMasterStillYd)
        {
            c.x = x;
            c.y = y;
            c.z = z;
            c.since = stamp;
        }
        return stamp - c.since;
    }
    inline bool MasterWaitNext(bool waiting, bool sameMap, float distanceYd, ReadinessPolicy const& p, uint32_t stillMs = 0)
    {
        if (!sameMap)
            return true;
        if (waiting && distanceYd <= p.leash && stillMs >= kMasterStillMs)
            return false;  // back inside the leash and standing still: he is not coming closer
        return distanceYd > (waiting ? MasterWaitRelease(p) : p.leash);
    }

    inline bool MasterTooFar(PartyFacts const& f, ReadinessPolicy const& p)
    {
        MasterFacts const& m = f.master;
        if (!m.assigned || !m.alive)
            return false;
        return !m.sameMap || m.distance > p.leash || f.waterHold ||
               (f.masterWaiting && m.distance > MasterWaitRelease(p));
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
    // A resource wait that is a real player's own (Readiness::byPlayer: he drinks, is hurt or is a healer low on mana) is
    // exempt for as long as it has lasted (`resourceMs`, PlayerResourceWaitMs) is under the same bound.
    inline uint32_t PlayerResourceWaitMs(uint32_t& since, bool byPlayerWait, uint32_t now)
    {
        if (!byPlayerWait)
        {
            since = 0;
            return 0;
        }
        if (!since)
            since = now ? now : 1;
        return (now ? now : 1) - since;
    }

    inline bool LivenessWaitsForPlayer(bool sessionRequestedByPlayer, PartyFacts const& f, ReadinessPolicy const& p,
                                       uint32_t absentMs = 0, uint32_t afkMs = 0, bool resourceByPlayer = false,
                                       uint32_t resourceMs = 0)
    {
        if (!sessionRequestedByPlayer || !f.master.assigned || !f.master.inGroup)
            return false;  // a player who left the group is not waited for
        if (resourceByPlayer && resourceMs < kPlayerWaitMaxMs)
            return true;
        // A master too far from a leader that is not the party's position is not waited for: the
        // leader's own run back is, and it is watched (it moves, or it stalls).
        if (MasterUnavailable(f) || (MasterTooFar(f, p) && LeaderIsReference(f)))
            return absentMs < kPlayerWaitMaxMs;
        return f.master.away && afkMs < kPlayerWaitMaxMs;
    }

    // ---- water -------------------------------------------------------------------------------------------------------
    // The party does not swim out after a player who is in the water: with a real player in the water more than
    // `softRange` away the party holds where it stands (on dry ground; a leader that is in the water is led out of it), until the
    // player is out of the water or within softRange less kWaterHoldReleaseYd, so that a distance that jitters at the edge does not
    // start and end the hold every pass. A player who is out of the water is the leash's business as before.
    constexpr float kWaterHoldReleaseYd = 10.0f;
    // A hold, and the time without it, last at least this long before the other begins: a player who swims along the edge of the
    // range does not start and end the hold (and its records) every pass.
    constexpr uint32_t kWaterHoldMinStateMs = 5000;
    inline bool WaterHoldSettled(bool next, bool current, bool everChanged, uint32_t msInState)
    {
        return next != current && everChanged && msInState < kWaterHoldMinStateMs ? current : next;
    }
    inline bool WaterHoldNext(bool holding, bool playerInWater, float distanceYd, float softRangeYd)
    {
        if (!playerInWater)
            return false;
        return distanceYd > softRangeYd - (holding ? kWaterHoldReleaseYd : 0.0f);
    }

    // The search for dry ground from the water (DungeonLead::NearestDryGround): candidate spots in Detour order (y, z, x), tried
    // from the nearest; a yard up or down counts as two along the ground. A spot under at most kDrySpotWadeYd of water is dry.
    constexpr float kDrySpotWadeYd = 0.5f;

    struct DrySpot
    {
        float score = 0.f;
        float pt[3] = {0.f, 0.f, 0.f};
    };

    inline DrySpot MakeDrySpot(float const* from, float const* pt)
    {
        DrySpot s;
        float const dx = pt[2] - from[2], dy = pt[0] - from[0], dz = pt[1] - from[1];
        s.score = dx * dx + dy * dy + 4.f * dz * dz;
        for (int k = 0; k < 3; ++k)
            s.pt[k] = pt[k];
        return s;
    }

    inline void SortDrySpots(std::vector<DrySpot>& spots)
    {
        std::sort(spots.begin(), spots.end(), [](DrySpot const& a, DrySpot const& b) { return a.score < b.score; });
    }

    // The first spot of the sorted list that is dry; -1 when none is (the bot stays where it is, the event says no_ground).
    template <typename IsDry>
    int FirstDrySpot(std::vector<DrySpot> const& spots, IsDry&& isDry)
    {
        for (size_t i = 0; i < spots.size(); ++i)
            if (isDry(spots[i]))
                return int(i);
        return -1;
    }

    // The drowning guard: a bot that is under the water for kDrownUnderMs, or whose breath (read from what the core does: the
    // breath lasts kDrownBreathMaxMs under water and comes back ten times as fast at the surface) is down to kDrownBreathLowMs,
    // is put on dry ground. One bot is moved at most once in kDrownRepeatMs; a bot that is not under the water does not count.
    constexpr uint32_t kDrownUnderMs = 15000;
    constexpr uint32_t kDrownBreathLowMs = 30000;
    constexpr uint32_t kDrownBreathMaxMs = 180000;
    constexpr uint32_t kDrownBreathRegen = 10;
    constexpr uint32_t kDrownRepeatMs = 10000;
    struct DrownTrack
    {
        uint32_t underMs = 0;                  // under the water without a break
        uint32_t breathMs = kDrownBreathMaxMs;  // what is left of the breath
        uint32_t movedMs = 0;                  // since the last move of this bot out of the water (kDrownRepeatMs)
        bool moved = false;
    };
    enum class DrownVerdict : uint8_t { None, Move };
    // `underRule` false (a route step that is under the water on purpose): only the breath counts. A bot with water breathing is
    // not under the water for the guard at all (the caller passes false for `underWater`).
    inline DrownVerdict StepDrownTrack(DrownTrack& t, uint32_t dtMs, bool underWater, bool underRule = true)
    {
        if (t.moved)
            t.movedMs += dtMs;
        if (underWater)
        {
            t.underMs += dtMs;
            t.breathMs = t.breathMs > dtMs ? t.breathMs - dtMs : 0;
        }
        else
        {
            t.underMs = 0;
            t.breathMs = std::min<uint32_t>(kDrownBreathMaxMs, t.breathMs + kDrownBreathRegen * dtMs);
            return DrownVerdict::None;
        }
        if ((!underRule || t.underMs < kDrownUnderMs) && t.breathMs > kDrownBreathLowMs)
            return DrownVerdict::None;
        if (t.moved && t.movedMs < kDrownRepeatMs)
            return DrownVerdict::None;
        return DrownVerdict::Move;
    }
    // A route step whose note says it is under the water ("underwater" as a word of the note): the party swims there on purpose.
    inline bool NoteMarksUnderwater(std::string_view note)
    {
        std::string_view const key = "underwater";
        auto const word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        for (size_t i = note.find(key); i != std::string_view::npos; i = note.find(key, i + 1))
        {
            bool const before = i == 0 || !word(note[i - 1]);
            bool const after = i + key.size() >= note.size() || !word(note[i + key.size()]);
            if (before && after)
                return true;
        }
        return false;
    }

    // The step whose note decides for a party that is on step `index` of `count`: a party that has done the whole route stands
    // where its last step was.
    inline size_t WaterStep(size_t index, size_t count)
    {
        return count && index >= count ? count - 1 : index;
    }

    // One record (or chat line) of a kind at most once in `minMs`: `ever` is whether one was made, `sinceMs` how long ago.
    inline bool ThrottleOpen(bool ever, uint32_t sinceMs, uint32_t minMs)
    {
        return !ever || sinceMs >= minMs;
    }
    constexpr uint32_t kNoGroundEventMs = 30000;  // drown_guard / water_hold no_ground, per bot and per session
    constexpr uint32_t kFarTellMinMs = 30000;     // "waiting for you" in party chat, per session
    constexpr uint32_t kDrownMovesPerPass = 3;    // bots moved out of the water in one pass of the guard; the rest wait a second

    // After the move: the bot is on the ground; its breath is whatever the core gives it, the clock of the move starts.
    inline void DrownTrackMoved(DrownTrack& t)
    {
        t.underMs = 0;
        t.moved = true;
        t.movedMs = 0;
    }

    // After a session ends, how long the guard still watches the bots of its party while they are in the same instance, and how long
    // the bots hold on the ground (without the default follow) when a real player of the party is in the water at that time. The
    // hold ends earlier when no real player of the party has been in the water for kWaterTailDryMs.
    constexpr uint32_t kDrownTailMs = 5u * 60u * 1000u;
    constexpr uint32_t kWaterTailHoldMs = 2u * 60u * 1000u;
    constexpr uint32_t kWaterTailDryMs = 5000;
    inline bool WaterTailHolds(uint32_t sinceEndMs, uint32_t dryMs)
    {
        return sinceEndMs < kWaterTailHoldMs && dryMs < kWaterTailDryMs;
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
    // The player types one of the words in party chat (alone or in a short message). `oom`, `mana` or `drinking` makes the party wait, for
    // the walk and for the pull alike (EvaluateReadiness: PlayerResting), until the player is back
    // at kPlayerRestManaPct and standing, or for kPlayerRestMaxMs; `ready` ends it at once.
    // The player's own mana is the measure, not HealerManaPct: that is the lowest mana a healer bot
    // fights with, which is a poor point to send a player into a fight at.

    enum class ChatWord : uint8_t
    {
        None,   // anything else a player says: none of the module's business
        Rest,   // oom, mana, drinking
        Ready,  // ready (not `go`: mod-playerbots reads a bare `go` as an order to walk to the nearest NPC or player)
        Release,  // release: the dead bots that are held for a resurrection release now
    };

    struct ParsedChat
    {
        ChatWord kind = ChatWord::None;
        char const* word = "";  // the word, lower case
    };

    // A short message (at most kChatMaxWords words, kChatMaxChars characters) that has one of the words in it, in any
    // case, anywhere: "oom", "oom piju", "jsem oom", "need mana", "drinking now", "OOM!!". Not a message that
    // asks (a question mark anywhere: "ready?"), denies (a negation word: "not ready", "no oom", "nejsem ready"), says
    // words of both kinds, starts like a command (`!`, `/`, `.`, `#`) or has a control character. A word
    // is a run of letters, digits and apostrophes; a character above 127 belongs to a word and is never part of
    // one of the module's words. ASCII only, no locale.
    constexpr size_t kChatMaxWords = 6;
    constexpr size_t kChatMaxChars = 64;

    inline bool ChatNegation(std::string_view w)
    {
        static constexpr std::string_view kNo[] = {"no",   "not",  "nope", "never", "dont",   "cant", "wont",
                                                   "isnt", "aint", "ne",   "nie",   "neni",   "nejsem", "nemam"};
        for (std::string_view n : kNo)
            if (w == n)
                return true;
        // "don't", "can't", "isn't"; the Czech "neni" and "nemam" with their accents (UTF-8)
        if (w.size() > 3 && w.substr(w.size() - 3) == "n't")
            return true;
        return w == "nen\xc3\xad" || w == "nem\xc3\xa1m";
    }

    inline ParsedChat ParseChatWord(std::string_view msg)
    {
        if (msg.empty() || msg.size() > kChatMaxChars)
            return {};
        size_t first = 0;
        while (first < msg.size() && (msg[first] == ' ' || msg[first] == '\t'))
            ++first;
        if (first == msg.size())
            return {};
        if (msg[first] == '!' || msg[first] == '/' || msg[first] == '.' || msg[first] == '#')
            return {};
        // the words of the message, lower case, apostrophes dropped (the first kChatMaxWords + 1 are enough to tell it is too long)
        std::vector<std::string> words;
        std::vector<bool> stops;  // parallel: a punctuation mark (not only a space) follows the word
        std::string word;
        auto const flush = [&]()
        {
            if (!word.empty() && words.size() <= kChatMaxWords)
            {
                words.push_back(word);
                stops.push_back(false);
            }
            word.clear();
        };
        for (char const raw : msg)
        {
            unsigned char const u = static_cast<unsigned char>(raw);
            if (raw == '?' || (u < 0x20 && raw != '\t') || u == 0x7f)
                return {};
            bool const part = (raw >= 'a' && raw <= 'z') || (raw >= 'A' && raw <= 'Z') || (raw >= '0' && raw <= '9') ||
                              raw == '\'' || u >= 0x80;
            if (!part)
            {
                flush();
                if (raw != ' ' && raw != '\t' && !stops.empty())
                    stops.back() = true;
            }
            else if (raw != '\'')
                word += (raw >= 'A' && raw <= 'Z') ? char(raw + ('a' - 'A')) : raw;
            else
                word += raw;
        }
        flush();
        if (words.empty() || words.size() > kChatMaxWords)
            return {};
        ParsedChat found;
        for (size_t i = 0; i < words.size(); ++i)
        {
            std::string plain;
            for (char c : words[i])
                if (c != '\'')
                    plain += c;
            // "no mana", "has no more mana", "nemam mana": the mana is gone, which is the word and no denial of it
            // ("no, mana is fine": a punctuation mark between the two words ends the phrase, the "no" is a denial)
            bool const noMana = (words[i] == "no" || words[i] == "nemam" || words[i] == "nem\xc3\xa1m") && !stops[i] &&
                                ((i + 1 < words.size() && words[i + 1] == "mana") ||
                                 (i + 2 < words.size() && words[i + 1] == "more" && words[i + 2] == "mana" && !stops[i + 1]));
            if (!noMana && (ChatNegation(words[i]) || ChatNegation(plain)))
                return {};
            struct Entry
            {
                char const* word;
                ChatWord kind;
            };
            static constexpr Entry kWords[] = {{"oom", ChatWord::Rest},     {"mana", ChatWord::Rest},
                                               {"drinking", ChatWord::Rest}, {"ready", ChatWord::Ready},
                                               {"release", ChatWord::Release}};
            for (Entry const& e : kWords)
                if (plain == e.word)
                {
                    if (found.kind != ChatWord::None && found.kind != e.kind)
                        return {};
                    found = {e.kind, e.word};
                }
        }
        return found;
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
        bool buffHoldOn = false;             // the start hold (BuffUpHold) is on: "ready" ends it
        bool rezHoldOn = false;              // a dead bot is held for a resurrection: "release" ends it
        bool manaWaitOn = false;             // the party waits for a real player's mana (a healer's or a damage dealer's): "ready" ends it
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
        if (f.word == ChatWord::Release)
        {
            if (!f.senderAlive)
                return ChatWhy::PlayerDead;  // a dead player resurrects nobody: the bots do not release on his word
            return f.rezHoldOn ? ChatWhy::Accepted : ChatWhy::NoHold;
        }
        return f.holdOn || f.buffHoldOn || f.manaWaitOn ? ChatWhy::Accepted : ChatWhy::NoHold;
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

    // At most one order to drink in kDrinkOrderMs for a bot.
    constexpr uint32_t kDrinkOrderMs = 5000;

    // Whether a member that sits is eating or drinking. Food and drink come with one of two kinds of aura: a fixed amount per tick
    // (most items), or a share of the pool per second (the meal the bots take, some feasts). The second kind runs on for its whole
    // time after the pools are full and a bot next to the leader stays seated, so a member with nothing left to fill is not waited for.
    inline bool EatsOrDrinks(bool sits, bool regenAura, bool shareAura, bool poolsFull)
    {
        return sits && (regenAura || (shareAura && !poolsFull));
    }

    // A bot damage dealer that is held for its mana and has not sat down in this long (no drink to take, a druid in a form that
    // cannot drink, a bot that does not drink at that mana) is no longer waited for in this rest: the wait would run through the
    // recovery windows and end the run. The clock starts when the hold does, with the order to drink.
    constexpr uint32_t kDpsDrinkGiveUpMs = 30000;
    inline bool DpsDrinkGivenUp(uint32_t msHeld) { return msHeld >= kDpsDrinkGiveUpMs; }

    // The time the party has waited for a damage dealer's mana: added only for the time since the last look, and no more than
    // kDpsGateStepMaxMs of it at once (a look after a long gap says nothing about the time between).
    constexpr uint32_t kDpsGateStepMaxMs = 2000;
    inline uint32_t DpsGateAdvance(uint32_t waitedMs, uint32_t sinceLastLookMs)
    {
        return waitedMs + (sinceLastLookMs < kDpsGateStepMaxMs ? sinceLastLookMs : kDpsGateStepMaxMs);
    }

    // Whether a member's mana is a wait of the party's as a damage dealer's: a bot or player who uses mana, is no healer and
    // stands out of a fight and below the line. (The readiness' own test, kept in one place for the clock and the order.)
    inline bool DpsManaLow(PartyMemberFacts const& m, float dpsManaPct)
    {
        return dpsManaPct > 0.0f && !m.isSelf && m.alive && m.sameMap && !m.returningFar && !m.isHealerRole && !m.gameMaster &&
               m.usesMana && !m.inCombat && m.manaPct < dpsManaPct;
    }

    // The order to drink for a damage dealer bot held for its mana (ReadyStatus::LowDpsMana); always on, since the wait has its
    // way out in DpsDrinkGivenUp.
    inline bool DpsDrinkOrderDue(ReadyStatus status, PartyMemberFacts const& m, bool blockedForm, float dpsManaPct, bool everOrdered,
                                 uint32_t msSinceOrder)
    {
        if (status != ReadyStatus::LowDpsMana || !m.isBot || m.sitting || blockedForm || m.manaGateOff || !DpsManaLow(m, dpsManaPct))
            return false;
        return !everOrdered || msSinceOrder >= kDrinkOrderMs;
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

    // An enemy on a party member holds the walk and the pull only while something about it changes: a fight that makes no
    // progress for this long (the same enemies at the same health, e.g. one that stands where nobody can reach it) is stale, and
    // the walk is held by the combat flags and the fight watch alone.
    constexpr uint32_t kEnemyOnPartyStaleMs = 60u * 1000u;

    struct EnemyOnPartyClock
    {
        uint64_t key = 0;   // what the enemies looked like when the clock was last restarted
        uint32_t since = 0;
    };

    // `key` summarises the counting enemies (their guids and health), `now` is never 0. True while the enemies hold.
    inline bool EnemyOnPartyHolds(EnemyOnPartyClock& c, bool present, uint64_t key, uint32_t now)
    {
        if (!present)
        {
            c = EnemyOnPartyClock();
            return false;
        }
        if (!c.since || c.key != key)
        {
            c.key = key;
            c.since = now;
        }
        return uint32_t(now - c.since) < kEnemyOnPartyStaleMs;
    }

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

        if (f.enemyOnParty && (purpose == ReadyPurpose::Pull || !AnyInCombat(f)))
            return {ReadyStatus::PartyInCombat, -1};
        if (purpose == ReadyPurpose::Walk && AnyInCombat(f))
        {
            // who is fighting - a fight nobody can see the end of has to be traceable to a member
            for (size_t i = 0; i < f.members.size(); ++i)
                if (MemberHoldsFight(f.members[i]))
                    return {ReadyStatus::PartyInCombat, int(i)};
            return {ReadyStatus::PartyInCombat, -1};
        }

        bool lowPlayerMana = false, lowBotMana = false, lowPlayerDps = false, lowBotDps = false;
        for (PartyMemberFacts const& m : f.members)
        {
            // A far rejoiner is judged by its distance alone: its mana and meals are no wait of
            // the party's (a resource wait aborts after the recovery windows; the walk back has
            // its own bounds).
            if (m.isSelf || !m.alive || m.returningFar)
                continue;
            if (m.sitting && m.sameMap)
            {
                bool otherSits = false;  // whether a bot sits as well: then it is not only the player's wait
                for (PartyMemberFacts const& o : f.members)
                    otherSits = otherSits || (o.isBot && !o.isSelf && o.alive && !o.returningFar && o.sitting && o.sameMap);
                return {ReadyStatus::Drinking, -1, !m.isBot && !otherSits};
            }
            if (m.manaGateOff)
                continue;
            if (m.isHealerRole && !m.gameMaster && m.manaPct < HealerManaGate(m, p))
                (m.isBot ? lowBotMana : lowPlayerMana) = true;
            // a member who uses mana and is no healer (a mage, a warlock, a hunter, a priest in shadow): the same wait, with its
            // own line; one in a fight is not waited for (nobody can drink there)
            else if (p.dpsManaPct > 0.0f && !m.isHealerRole && !m.gameMaster && m.usesMana && m.sameMap && !m.inCombat &&
                     m.manaPct < p.dpsManaPct)
                (m.isBot ? lowBotDps : lowPlayerDps) = true;
        }
        {
            int lowHealth = -1;
            bool lowHealthBot = false, lowHealthPlayer = false;
            for (size_t i = 0; i < f.members.size(); ++i)
            {
                PartyMemberFacts const& m = f.members[i];
                if (m.alive && m.sameMap && !m.inCombat && !m.returningFar && m.healthPct < p.minHealthPct)
                {
                    if (lowHealth < 0)
                        lowHealth = int(i);
                    (m.isBot ? lowHealthBot : lowHealthPlayer) = true;
                }
            }
            if (lowHealth >= 0)
                return {ReadyStatus::LowHealth, lowHealth, !lowHealthBot && lowHealthPlayer};
        }
        if (lowBotMana || lowPlayerMana)
            return {ReadyStatus::LowHealerMana, -1, !lowBotMana};
        if (lowBotDps || lowPlayerDps)
            return {ReadyStatus::LowDpsMana, -1, !lowBotDps};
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
        return event == "waiting" || event == "leader_hold" || event == "pull_stay" || event == "own_pull" || event == "pull_end_early" || event == "pack_state" ||
               event == "pack_resolution" || event == "pull_state" ||
               event == "leash_hold" || event == "walk_cut" || event == "pickup_hold" || event == "pickup_hold_end" ||
               event == "target_plan" || event == "mark_moon" ||
               event == "combat_unit_joined" || event == "mob_fleeing" || event == "flee_guard" || event == "cc_outcome" ||
               event == "cc_landed" || event == "cc_released" ||
               event == "dead_member_state" || event == "strategy_restored" || event == "pull_gate" ||
               event == "boss_state" || event == "boss_state_conflict" || event == "unit_evaded" ||
               event == "recovery_clock_restart" || event == "drink_order" || event == "fight_opener" || event == "first_hit" ||
               event == "mark_hold" || event == "boss_open" || event == "boss_fight_sample" || event == "boss_phase" ||
               event == "encounter_nudge" || event == "encounter_nudge_result" || event == "enemy_casts" ||
               event == "fall_rescue" || event == "rest_hold" || event == "heal_probe" || event == "cone_dodge" || event == "ground_hazard" || event == "arrival_hold" ||
               event == "cc_open_plan" || event == "cc_open" || event == "sap_open" || event == "trap_open" || event == "interrupt" ||
               event == "pre_pull" || event == "mesh_end" || event == "water_hold" || event == "drown_guard" || event == "event_hold";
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
    constexpr uint32_t kStuckStepMs = 10 * 1000;             // cut off and untouched this long: its victim walks to it ...
    constexpr uint32_t kStuckStepEveryMs = 5 * 1000;         // ... again after this long ...
    constexpr uint8_t kStuckStepAttempts = 4;                // ... at most this often, until the unit reaches somebody again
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

    // An enemy that stands right over (or under) the member it fights and out of its reach - a floor between
    // them, as on a ramp that runs under a ledge - is cut off as much as one the core cannot path for: the
    // core keeps no such flag for it (it stands where its victim is on the map), and neither side moves.
    constexpr float kOverVictimFlatYd = 3.0f;
    constexpr float kOverVictimHeightYd = 5.0f;
    inline bool StandsOverVictim(float flatYd, float heightYd, bool victimInReach)
    {
        return !victimInReach && flatYd <= kOverVictimFlatYd && std::fabs(heightYd) > kOverVictimHeightYd;
    }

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
        bool struck = false;             // a member that can reach it has swung at it ...
        uint32_t struckTs = 0;           // ... the last pass that was so, whatever excused the unit
        StuckRung rung = StuckRung::None;
        uint32_t rungTs = 0;
        uint8_t attempts = 0;
        uint8_t reports = 0;             // snapshots written for it
        uint8_t steps = 0;               // walks of its victim to it while it has been cut off
        uint32_t stepTs = 0;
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
        bool const firstPass = !t.set;
        if (firstPass)
        {
            t.set = true;
            t.seenTs = t.damageTs = t.swingSinceTs = now;
            t.lastHealth = t.lowHealth = s.health;
            t.bestYd = s.nearestPartyYd;
            t.closeTs = 0;
        }
        // the flag drops for a pass whenever the core retries: for that long the unit stays cut off, for the
        // health it loses and for the swings at it alike
        bool const cutOff = s.unreachable || (t.unreachableOn && now - t.unreachableSeenTs <= kStuckUnreachableGapMs);
        if (!cutOff)
            t.steps = 0;
        if (!firstPass)
        {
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
        // a shield explains hits that take no health; a unit that nobody strikes is not shielded from anything, however
        // often it renews its shield
        if (s.partyAttacking && !cutOff)
        {
            t.struck = true;
            t.struckTs = now;
        }
        StuckEnemySample without = s;
        without.partyAttacking = false;
        without.shielded = s.shielded && t.struck && now - t.struckTs <= kStuckSwingGapMs;
        t.excuse = StuckExcuseOf(without);
        bool const swingNow = t.excuse == StuckExcuse::None && s.partyAttacking && !cutOff;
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
        if (t.swinging && t.excuse == StuckExcuse::None && !cutOff && now - t.lastSwingTs <= kStuckSwingGapMs)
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
        StepTo,        // its victim, a bot, walks to where it stands (beside the ladder, which stays as it is)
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
        bool victimCanStep = false;      // it fights a bot of the party that can walk to it now
        uint8_t restores = 0;            // how often it was left out and came back
    };

    // A unit that cannot reach its victim stands right beside it as a rule, and only the spot the victim
    // is on (a step of a staircase, the top of a crate) is one it finds no way to. The core lets no hit
    // through it there, so the cure is the victim's: it walks to the unit, on ground the unit stands on.
    inline bool StuckStepDue(StuckEnemyTracker const& t, StuckEnemyFacts const& f, bool victimCanStep, uint32_t now)
    {
        return victimCanStep && f.sample.unreachable && !StuckExcused(f.sample) && f.othersActive == 0 &&
               f.msUnreachable >= kStuckStepMs && f.msNoDamage >= kStuckStepMs && t.steps < kStuckStepAttempts &&
               (!t.steps || now - t.stepTs >= kStuckStepEveryMs);
    }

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
        uint8_t attempt = 0;             // Retarget, StepTo: which one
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
            f.sample.shielded = t->excuse == StuckExcuse::Shielded;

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
            if (action == StuckAction::None && StuckStepDue(*t, f, u.victimCanStep, now))
                action = StuckAction::StepTo;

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
                case StuckAction::StepTo:
                    ++t->steps;
                    t->stepTs = now;
                    d.attempt = t->steps;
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

    // ---------------------------------------------------------------------------------------
    // The buff-up hold at the start of a run
    // ---------------------------------------------------------------------------------------
    //
    // The bots of mod-playerbots cast their party buffs (Fortitude, Mark of the Wild, Arcane Intellect,
    // the blessings) only while they stand idle, and a leader that walks off at once leaves them
    // no time to. A session with a real player therefore holds at the entrance when the party is ready
    // for the walk, and the bots get time to buff. The hold ends at the first of
    //  - the party has buffed for a while and has been quiet since: at least kBuffUpMinMs have passed
    //    and nobody has cast a friendly buff for kBuffUpQuietMs,
    //  - the bound (AiPlayerbot.DungeonLead.StartBuffSeconds) is reached,
    //  - the session's player says "ready" in party chat,
    //  - something else takes the party (a fight, a pull, a recovery, the leader's death).
    // The readiness checks (health, mana, drinking, spread) apply before and during the hold as always: while
    // the party is not ready the state is the readiness's, and the hold's clock starts when it is ready for the
    // first time. A session of bots alone (a test run, a validation campaign, an unattended canary) has no one
    // to wait for and no hold: its timing is the same as without this setting.
    constexpr uint32_t kBuffUpMinMs = 5000;    // the shortest hold
    constexpr uint32_t kBuffUpQuietMs = 4000;  // no friendly buff cast for this long ends it (after the shortest)
    constexpr uint32_t kBuffUpMaxSeconds = 120;

    // Whether a session gets the hold: the key is on and a real player is waiting (the master is a player, not a bot: a party
    // that a bot leads, whatever started it, has no one to wait for).
    inline bool BuffUpApplies(uint32_t maxSeconds, bool testMode, bool campaign, bool autoCanary, bool masterIsPlayer)
    {
        return maxSeconds > 0 && !testMode && !campaign && !autoCanary && masterIsPlayer;
    }

    enum class BuffUpEnd : uint8_t
    {
        None,
        Quiet,        // buffed, and nothing has been cast for kBuffUpQuietMs
        Bound,        // StartBuffSeconds reached
        PlayerReady,  // the session's player said "ready"
        Interrupted,  // a fight, a pull, a recovery or the leader's death
    };

    inline char const* ToString(BuffUpEnd e)
    {
        switch (e)
        {
            case BuffUpEnd::None:        return "none";
            case BuffUpEnd::Quiet:       return "quiet";
            case BuffUpEnd::Bound:       return "bound";
            case BuffUpEnd::PlayerReady: return "player_ready";
            case BuffUpEnd::Interrupted: return "interrupted";
        }
        return "unknown";
    }

    struct BuffUpHold
    {
        bool armed = false;    // the hold is wanted (set at the start of a run, or after a wipe recovery)
        bool running = false;  // the party was ready: the clock runs
        bool playerReady = false;
        uint32_t heldMs = 0;   // since the party was ready for the first time
        uint32_t quietMs = 0;  // since the last friendly buff (or since the clock started)
        uint32_t buffs = 0;    // passes that saw a friendly buff
    };

    // One pass: `dtMs` since the last, `partyReady` (the readiness for a walk says Ready), `buffSeen` (a member
    // cast a friendly buff since the last pass), `interrupted`. Returns the end when the hold ends in this pass
    // (the hold is disarmed then), None while it goes on.
    inline BuffUpEnd StepBuffUp(BuffUpHold& h, bool partyReady, bool buffSeen, bool interrupted, uint32_t dtMs,
                                uint32_t maxMs)
    {
        if (!h.armed)
            return BuffUpEnd::None;
        BuffUpEnd end = BuffUpEnd::None;
        if (interrupted)
            end = BuffUpEnd::Interrupted;
        else if (h.playerReady)
            end = BuffUpEnd::PlayerReady;
        else
        {
            if (!h.running && partyReady)
                h.running = true;
            if (h.running)
            {
                h.heldMs += dtMs;
                if (buffSeen)
                {
                    h.quietMs = 0;
                    ++h.buffs;
                }
                else
                    h.quietMs += dtMs;
                if (h.heldMs >= maxMs)
                    end = BuffUpEnd::Bound;
                else if (h.heldMs >= kBuffUpMinMs && h.quietMs >= kBuffUpQuietMs)
                    end = BuffUpEnd::Quiet;
            }
        }
        if (end != BuffUpEnd::None)
        {
            h.armed = false;
            h.running = false;
            h.playerReady = false;
        }
        return end;
    }

    // The hold begins (again): a fresh clock.
    inline void ArmBuffUp(BuffUpHold& h)
    {
        h = BuffUpHold{};
        h.armed = true;
    }

    // The session's player said "ready": ends a hold that is on.
    inline void BuffUpPlayerReady(BuffUpHold& h)
    {
        if (h.armed)
            h.playerReady = true;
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
        BuffUp,
        BuffUpDone,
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
            case TransitionReason::BuffUp:              return "buff_up";
            case TransitionReason::BuffUpDone:          return "buff_up_done";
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
        bool buffHold = false;            // the start hold is on (BuffUpHold armed): stand and let the party buff
        bool buffHoldEnded = false;       // ... and it ended in this pass: the walk it held goes on for that reason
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
        if (f.buffHold)
            return {LeadState::WaitingReady, TransitionReason::BuffUp};
        if (f.preparingPull)
            return {f.bossPack ? LeadState::BossPrep : LeadState::PrePull, TransitionReason::PullPreparing};
        return {LeadState::Travelling, f.buffHoldEnded ? TransitionReason::BuffUpDone : TransitionReason::PartyReady};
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

    // A harmful periodic damage aura that does not end by itself and is no small thing: it takes at
    // least this much of the member's maximum health per second (1 % = a member at full health is
    // dead in under 100 seconds). A weak poison or disease takes far less and is not counted.
    constexpr float kBleedMinPctPerSec = 1.0f;
    // The rest is held for a bleeding member below this health, the half a heroic party must not walk on with.
    constexpr float kBleedRestHealthPct = 50.0f;
    // A healer that can act on it: alive, with at least this much mana (or none to spend), and within
    // this distance of the leader (the healer's own reach is some 40 yards).
    constexpr float kBleedHealerMinManaPct = 20.0f;
    constexpr float kBleedHealerReachYd = 40.0f;

    inline bool IsBleeding(PartyMemberFacts const& m)
    {
        return m.dotPctPerSec >= kBleedMinPctPerSec;
    }

    inline bool HealerCanAct(PartyMemberFacts const& m)
    {
        return m.isHealerRole && !m.gameMaster && m.alive && m.online && m.sameMap && !m.returningFar &&
               m.distance <= kBleedHealerReachYd && (!m.usesMana || m.manaPct >= kBleedHealerMinManaPct);
    }

    // Whether the bleed hold exists at all under these settings: a rest is asked for (`restMaxMs` and `restHealthPct`
    // above 0, the two keys that switch the rest off) and the bleed bound is longer than the rest bound. A key that
    // is set to off is off.
    inline bool BleedHoldEnabled(uint32_t restMaxMs, uint32_t bleedMaxMs, float restHealthPct)
    {
        return restMaxMs > 0 && restHealthPct > 0.0f && bleedMaxMs > restMaxMs;
    }

    // The rest after a fight is kept for a member that bleeds out: out of combat, below
    // kBleedRestHealthPct, with a harmful periodic damage aura (IsBleeding) while a healer is alive and
    // able to act. Without such a healer the hold would only wait for a death, so it is not made.
    // Once made it goes on up to full health: a bleed does not stop at half health, nor at the healer's own 85 %
    // (a bite like King Dred's ends only when the target is at full health), and a party that walked on with the
    // member still bleeding would leave the healer following instead of healing.
    inline bool BleedRestHold(PartyFacts const& f, bool alreadyHeld = false)
    {
        float const line = alreadyHeld ? 100.0f : kBleedRestHealthPct;
        bool bleeding = false;
        bool healer = false;
        for (PartyMemberFacts const& m : f.members)
        {
            healer = healer || HealerCanAct(m);
            if (m.alive && m.online && m.sameMap && !m.inCombat && !m.returningFar && m.healthPct < line &&
                IsBleeding(m))
                bleeding = true;
        }
        return bleeding && healer;
    }

    // The shortest pause after a fight: `baseMs` as always, and in a heroic dungeon `restMaxMs` while
    // a member needs rest (the caller asks again each pass, so the pause ends the pass the party is
    // rested, and at `restMaxMs` at the latest, counted from the end of the fight). While a member
    // bleeds (BleedRestHold) the bound is `bleedMaxMs` when that is longer, whether or not anyone is
    // below the rest health: its own upper bound, so a member that cannot be saved does not hold the
    // party for good. No rest asked for (`restMaxMs` 0) asks for no bleed hold either.
    inline uint32_t PostCombatPauseMs(uint32_t baseMs, bool heroicMap, bool needsRest, uint32_t restMaxMs,
                                      bool bleedHold = false, uint32_t bleedMaxMs = 0)
    {
        if (!heroicMap || restMaxMs == 0 || (!needsRest && !bleedHold))
            return baseMs;
        uint32_t pause = restMaxMs > baseMs ? restMaxMs : baseMs;
        if (bleedHold && bleedMaxMs > pause)
            pause = bleedMaxMs;
        return pause;
    }

    // ---------------------------------------------------------------------------------------
    // The heal probe: why does a member that is hurt out of combat not get healed?
    // ---------------------------------------------------------------------------------------
    //
    // Telemetry only. While a member stands below kHealProbeBelowPct out of combat with a healer near,
    // and has done so for kHealProbeAfterMs (an ordinary heal takes a few seconds, so a member that
    // is healed never gets here), the leader writes one `heal_probe` every kHealProbeEveryMs, at
    // most kHealProbeCapBleed (20) in a run for a member that bleeds and kHealProbeCapPlain (5) for any other: what the healer and the member are doing and what the
    // healer's own AI says about it. It decides nothing.
    constexpr float kHealProbeBelowPct = 50.0f;
    constexpr uint32_t kHealProbeAfterMs = 5000;
    // below the guard pass's 2 s, which a pass delayed under load would otherwise skip every other time
    constexpr uint32_t kHealProbeEveryMs = 1500;
    // A run's probes: 20 for a member that bleeds (kBleedMinPctPerSec), the case the probe is for, and 5 for any
    // other, so that the wipes of an earlier fight do not use up the budget before the bleed comes.
    constexpr uint32_t kHealProbeCapBleed = 20;
    constexpr uint32_t kHealProbeCapPlain = 5;
    inline uint32_t HealProbeCap(bool bleeding)
    {
        return bleeding ? kHealProbeCapBleed : kHealProbeCapPlain;
    }

    // The member a probe is about: a member that bleeds first, else the lowest-health one; alive, on the map, out
    // of combat and not on its way back from far, below kHealProbeBelowPct, while nobody is in combat and a healer
    // is alive, on the map and within kBleedHealerReachYd. -1 = none.
    inline int HealProbeSubject(PartyFacts const& f)
    {
        if (AnyInCombat(f))
            return -1;
        bool healer = false;
        int pick = -1;
        bool pickBleeds = false;
        float lowest = kHealProbeBelowPct;
        for (size_t i = 0; i < f.members.size(); ++i)
        {
            PartyMemberFacts const& m = f.members[i];
            healer = healer || (m.isHealerRole && !m.gameMaster && m.alive && m.online && m.sameMap && !m.returningFar &&
                                m.distance <= kBleedHealerReachYd);
            if (!(m.alive && m.online && m.sameMap && !m.inCombat && !m.returningFar && m.healthPct < kHealProbeBelowPct))
                continue;
            bool const bleeds = IsBleeding(m);
            if (pick < 0 || (bleeds && !pickBleeds) || (bleeds == pickBleeds && m.healthPct < lowest))
            {
                lowest = m.healthPct;
                pick = int(i);
                pickBleeds = bleeds;
            }
        }
        return healer ? pick : -1;
    }

    // Whether a probe is written now. `lowMs`: how long a subject has stood below the line (0 = none),
    // `sinceLastMs`: since the last probe (ignored when none was written yet in this low spell),
    // `written`: probes of this run of the subject's kind (`bleeding`), `writtenThisSpell`: of this low spell.
    inline bool HealProbeDue(uint32_t lowMs, uint32_t sinceLastMs, uint32_t written, uint32_t writtenThisSpell,
                             bool bleeding)
    {
        if (lowMs == 0 || written >= HealProbeCap(bleeding) || lowMs < kHealProbeAfterMs)
            return false;
        return writtenThisSpell == 0 || sinceLastMs >= kHealProbeEveryMs;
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

    // The named casts, normal and heroic: Smash and Dark Smash of Ingvar the Plunderer in Utgarde Keep, and Pound of
    // Anub'arak in Azjol-Nerub (a 120 degree cone of 15 yd at a random member within 10 yd; he is rooted and cannot turn
    // meanwhile, and whoever is in it when the cast ends is stunned and takes more than a healer's whole health on heroic).
    struct NamedCone
    {
        uint32_t spellId;
        uint32_t mapId;
    };
    constexpr NamedCone kNamedCones[] = {{42669, 574}, {59706, 574}, {42723, 574}, {59709, 574},
                                         {53472, 601}, {59433, 601}};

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
    constexpr float kConeStepBackYd = 1.0f;    // beyond the zone's radius, where a member who steps back stops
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
    // farther around behind it, or straight back out of the cast's reach (the short way for a healer or a caster who stands
    // far in front, where the way around is longer than the cast). Every point is outside the zone; whether the way to it is open is the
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
        if (z.halfDeg < 180.0f && own >= kConeRingYd)
        {
            float const f = (z.radius + kConeStepBackYd) / own;
            out.push_back({z.x + (px - z.x) * f, z.y + (py - z.y) * f});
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

    // mod-playerbots' own dodges of the named casts: the Utgarde Keep tank dodge, which ends 2 yd behind the boss, on the
    // ring's edge, and the Azjol-Nerub one, which sends everybody in front of the boss through it, however far away they stand.
    inline bool IsUpstreamConeDodge(std::string const& name)
    {
        return name == "ingvar dodge smash" || name == "ingvar smash return" || name == "dodge pound";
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
    // A hazard on the ground: members leave the circle around a creature that hurts whoever stands in it
    // ---------------------------------------------------------------------------------------
    //
    // Utgarde Keep's Ingvar, in his second form, throws his axe every 35 s: a dummy creature (the table
    // below) runs to the place a random party member stands at, and for about 11.5 s a periodic spell of
    // the creature hits everyone within 5 yd of it with shadow damage that is more than a member's
    // health over the ten seconds it stands. Nobody walks away from it: it is no aura on the member (so
    // mod-playerbots' `avoid aoe` does not see it) and no cast of the boss's. The creature is on the
    // ground, so the zone to leave is a circle, known in advance: the creature's place when it stands,
    // and the place it runs to while it is on its way (the target does not wait for it to arrive).
    // The same strategy as the cone dodge moves the members (DungeonConeDodge, same key); the decisions
    // below are functions of the circle, the member and the boss.

    struct HazardCreature
    {
        uint32_t entry;
        uint32_t mapId;
        float radiusYd;   // the damage radius of the creature's spell
        bool bursts = false;  // the damage comes once, after a while or as soon as the creature is killed
        float heroicRadiusYd = 0.0f;  // the radius of the heroic spell when it is another one; 0 = the same

        float RadiusYd(bool heroic) const { return heroic && heroicRadiusYd > 0.0f ? heroicRadiusYd : radiusYd; }
    };
    // The axe of Utgarde Keep's Ingvar; the Corrupted Nova Totem of Mennu the Betrayer in the Slave Pens, whose Fire Nova
    // goes off when it is killed, or by itself 5 s (heroic: 15 s) after it was put down, and on heroic takes the whole
    // health of everyone but the tank (heroic casts another spell, with a reach of 20 yd instead of 15).
    constexpr HazardCreature kHazardCreatures[] = {{23997, 574, 5.0f}, {18179, 547, 15.0f, true, 20.0f}};

    inline HazardCreature const* FindHazardCreature(uint32_t mapId, uint32_t entry)
    {
        for (HazardCreature const& h : kHazardCreatures)
            if (h.entry == entry && h.mapId == mapId)
                return &h;
        return nullptr;
    }

    // Whether a creature that bursts when it is killed is left alone for now: while a member other than the tank stands
    // where the burst would reach. `nearestYd`: of the living members but the tanks, negative for none.
    inline bool BurstHoldsTarget(HazardCreature const* h, float nearestYd, bool heroic)
    {
        return h && h->bursts && nearestYd >= 0.0f && nearestYd <= h->RadiusYd(heroic) + 1.0f;
    }

    // Whether any hazard can be on the map (the cheap question that comes first).
    inline bool HazardMapHas(uint32_t mapId)
    {
        for (HazardCreature const& h : kHazardCreatures)
            if (h.mapId == mapId)
                return true;
        return false;
    }

    constexpr float kHazardMarginYd = 2.0f;     // added to the damage radius: positions are read between two ticks
    constexpr float kHazardHoldYd = 2.0f;       // a member this far beyond the zone's edge keeps its place
    constexpr float kHazardSpotGapYd = 1.0f;    // the nearest spots lie this far beyond the zone's edge
    constexpr float kHazardSpotGap2Yd = 4.0f;   // and a second ring of them this far
    constexpr float kHazardSpotClearYd = 0.5f;  // no spot is closer than this to the edge of any zone
    constexpr float kHazardTankStepYd = 2.0f;   // the boss walks this far to the tank's new place
    constexpr uint32_t kHazardMaxLifeMs = 20000;  // a creature seen longer than this is no hazard (a safety bound)
    constexpr uint32_t kHazardMaxGapMs = 600;   // the longest time one sighting of a member inside counts for
    constexpr uint8_t kHazardMaxCircles = 4;
    constexpr size_t kHazardMaxSpots = 24;

    struct HazardCircle
    {
        float x = 0.0f;
        float y = 0.0f;
        float r = 0.0f;   // yards, the damage radius with the margin
    };

    // What the dodge knows of the hazards on the map for one tick: the zones to leave, and the boss they came
    // from (its place is kept free, and a tank only moves to a spot the boss still reaches).
    struct HazardField
    {
        HazardCircle circles[kHazardMaxCircles];
        uint8_t count = 0;
        bool bossKnown = false;
        float bossX = 0.0f;
        float bossY = 0.0f;
        // The line the creature runs along on its way out (spawn point to the place it runs to): not a zone to
        // leave, but spots on it are tried last.
        bool hasPath = false;
        float pathX0 = 0.0f, pathY0 = 0.0f, pathX1 = 0.0f, pathY1 = 0.0f;
        float pathR = 0.0f;
    };

    // The distance from a point to a segment.
    inline float SegmentDistance(float x0, float y0, float x1, float y1, float px, float py)
    {
        float const dx = x1 - x0, dy = y1 - y0;
        float const len2 = dx * dx + dy * dy;
        float t = len2 > 0.0f ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0.0f;
        t = std::min(1.0f, std::max(0.0f, t));
        return std::hypot(px - (x0 + t * dx), py - (y0 + t * dy));
    }

    // Whether the point is on the creature's way out: within the zone's radius of the line it runs along.
    inline bool OnHazardPath(HazardField const& f, float px, float py)
    {
        return f.hasPath && SegmentDistance(f.pathX0, f.pathY0, f.pathX1, f.pathY1, px, py) < f.pathR + kHazardSpotClearYd;
    }

    inline HazardCircle MakeHazardCircle(float x, float y, float damageRadiusYd)
    {
        HazardCircle c;
        c.x = x;
        c.y = y;
        c.r = damageRadiusYd + kHazardMarginYd;
        return c;
    }

    inline void AddHazardCircle(HazardField& f, HazardCircle const& c)
    {
        if (f.count < kHazardMaxCircles)
            f.circles[f.count++] = c;
    }

    // The point's distance beyond the nearest zone's edge (negative inside it); a large value for no zone.
    inline float HazardEdgeDistance(HazardField const& f, float px, float py)
    {
        float best = 1.0e9f;
        for (uint8_t i = 0; i < f.count; ++i)
            best = std::min(best, std::hypot(px - f.circles[i].x, py - f.circles[i].y) - f.circles[i].r);
        return best;
    }

    inline bool InHazardField(HazardField const& f, float px, float py)
    {
        return HazardEdgeDistance(f, px, py) < 0.0f;
    }

    // The boss's own ring: no spot is chosen next to the boss's body.
    inline bool InBossRing(HazardField const& f, float px, float py)
    {
        return f.bossKnown && std::hypot(px - f.bossX, py - f.bossY) < kConeRingYd;
    }

    // Whether the point is within the damage radius of the creature (the margin left off), for the record of
    // how long members stood in it.
    inline bool InHazardDamage(float cx, float cy, float damageRadiusYd, float px, float py)
    {
        return std::hypot(px - cx, py - cy) < damageRadiusYd;
    }

    inline uint32_t HazardExposureMs(uint32_t sinceLastSightMs)
    {
        return std::min(sinceLastSightMs, kHazardMaxGapMs);
    }

    // Where a member in a zone can stand: on rings just beyond the edge of each zone, outside every zone, the boss's
    // ring and the cone zone of a cast in progress (`cone`, may be null), nearest first. With `maxBossDist` > 0 (a
    // tank, which keeps the boss on it) only the spots within that distance of the boss, and none when the boss is
    // not known. Whether the way to a spot is open is the game side's to say.
    inline std::vector<ConePoint> HazardDodgeCandidates(HazardField const& f, ConeZone const* cone, float px, float py,
                                                        float maxBossDist)
    {
        constexpr float kPi = 3.14159265358979f;
        constexpr int kAngles = 16;
        std::vector<ConePoint> out;
        if (maxBossDist > 0.0f && !f.bossKnown)
            return out;
        for (uint8_t i = 0; i < f.count; ++i)
            for (float gap : {kHazardSpotGapYd, kHazardSpotGap2Yd})
                for (int a = 0; a < kAngles; ++a)
                {
                    float const rad = float(a) * (2.0f * kPi / float(kAngles));
                    ConePoint p;
                    p.x = f.circles[i].x + std::cos(rad) * (f.circles[i].r + gap);
                    p.y = f.circles[i].y + std::sin(rad) * (f.circles[i].r + gap);
                    if (HazardEdgeDistance(f, p.x, p.y) < kHazardSpotClearYd || InBossRing(f, p.x, p.y))
                        continue;
                    if (cone && InConeZone(*cone, p.x, p.y))
                        continue;
                    if (maxBossDist > 0.0f && std::hypot(p.x - f.bossX, p.y - f.bossY) > maxBossDist)
                        continue;
                    out.push_back(p);
                }
        std::stable_sort(out.begin(), out.end(), [&](ConePoint const& a, ConePoint const& b) {
            float const da = (a.x - px) * (a.x - px) + (a.y - py) * (a.y - py);
            float const db = (b.x - px) * (b.x - px) + (b.y - py) * (b.y - py);
            return da < db;
        });
        // the spots off the creature's way out first (each group nearest first): the way out is crossed in a moment,
        // but a spot on it is still one, when it is the only way a tank stays with the boss
        std::stable_partition(out.begin(), out.end(), [&](ConePoint const& p) { return !OnHazardPath(f, p.x, p.y); });
        if (out.size() > kHazardMaxSpots)
            out.resize(kHazardMaxSpots);
        return out;
    }

    // The spots to try for a member that has to leave a cone zone (`coneLeave`) and/or a hazard zone (`hazardLeave`),
    // nearest first, each outside every zone of both kinds: the cone's own spots that are clear of the hazards, and
    // the hazard spots that are clear of the cone. `cone` is the zone of a cast in progress, null when none is.
    inline std::vector<ConePoint> DodgeCandidates(ConeZone const* cone, bool coneLeave, HazardField const& f, bool hazardLeave,
                                                  float px, float py, float maxBossDist)
    {
        std::vector<ConePoint> out;
        if (hazardLeave)
            out = HazardDodgeCandidates(f, cone, px, py, maxBossDist);
        if (coneLeave && cone)
            for (ConePoint const& p : ConeDodgeCandidates(*cone, px, py))
                if (!InHazardField(f, p.x, p.y) && !InBossRing(f, p.x, p.y))
                    out.push_back(p);
        std::stable_sort(out.begin(), out.end(), [&](ConePoint const& a, ConePoint const& b) {
            float const da = (a.x - px) * (a.x - px) + (a.y - py) * (a.y - py);
            float const db = (b.x - px) * (b.x - px) + (b.y - py) * (b.y - py);
            return da < db;
        });
        std::stable_partition(out.begin(), out.end(), [&](ConePoint const& p) { return !OnHazardPath(f, p.x, p.y); });
        return out;
    }

    // How far a tank may stand from the boss after leaving a hazard zone: the boss's melee reach and the steps it takes.
    inline float HazardTankReachYd(float bossMeleeRangeYd)
    {
        return bossMeleeRangeYd + kHazardTankStepYd;
    }

    enum class HazardStep : uint8_t
    {
        Nothing,  // no hazard of concern to the member
        Leave,    // inside a zone and able to get out: move
        Hold,     // just outside a zone: no other movement while it lasts
    };

    struct HazardFacts
    {
        bool applies = false;   // a hazard of the map is on the ground
        bool alive = false;
        bool canMove = false;   // as ConeFacts::canMove
        bool inside = false;    // InHazardField
        bool givenUp = false;   // ConeGivenUp, of this member's walk for the hazard
        float edgeDist = 0.0f;  // HazardEdgeDistance
    };

    inline HazardStep DecideHazardStep(HazardFacts const& f)
    {
        if (!f.applies || !f.alive)
            return HazardStep::Nothing;
        if (f.inside)
            return !f.canMove || f.givenUp ? HazardStep::Nothing : HazardStep::Leave;
        return f.edgeDist <= kHazardHoldYd ? HazardStep::Hold : HazardStep::Nothing;
    }

    // Whether the multiplier keeps an action from a member (value 0): any movement and any jump or charge while the
    // member leaves or holds. A spell with a cast time is not kept (the hazard lasts about 11.5 s). Nothing is kept
    // from a member that was given up on while it is inside.
    inline bool HazardBlocksAction(HazardFacts const& f, ConeActionKind const& k)
    {
        if (!f.applies || (f.givenUp && f.inside))
            return false;
        if (DecideHazardStep(f) == HazardStep::Nothing)
            return false;
        return k.movement || k.gapCloser;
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
        // A living enemy that fights the party is displaced (under fear or confusion, running for help) and may be out of sight:
        // a pack with nothing left in sight is not cleared while it lives.
        bool displaced = false;
    };

    // Whether a creature is an enemy of the party for the target plan, the marks, the leash and the hold for an enemy on a member:
    // not a critter (a rat that an area spell drew into the fight), not a unit that is no enemy of the party, and in a fight one
    // that has threat on a member of the party (a totem or a ward has none and is the plan's own business).
    struct EnemyKind
    {
        bool critter = false;
        bool hostile = true;
        bool totemLike = false;
        bool inFight = false;        // the party is in a fight: a unit must be in it
        bool threatOnParty = false;  // it is on the threat list of a member (or its victim is one)
    };

    inline bool CountsAsEnemy(EnemyKind const& k)
    {
        if (k.critter || !k.hostile)
            return false;
        return !k.inFight || k.totemLike || k.threatOnParty;
    }

    // The facts of a unit as the plan reads them. A critter that has a party member as its victim is a fighter like any other. Before
    // a pull (`inFight` false) a unit the party may attack counts as hostile (a neutral route unit stays in the plan); in a fight a
    // unit that is not hostile counts as one when it has threat on a member.
    inline EnemyKind MakeEnemyKind(bool critterType, bool hostileTo, bool totemLike, bool inFight, bool victimOnParty,
                                   bool threatOnParty)
    {
        EnemyKind k;
        k.critter = critterType && !victimOnParty;
        k.totemLike = totemLike;
        k.inFight = inFight;
        k.threatOnParty = victimOnParty || threatOnParty;
        k.hostile = hostileTo || !inFight || (!k.critter && !totemLike && k.threatOnParty);
        return k;
    }

    // How far from a member a displaced enemy still counts (a feared unit runs 60 yards and more in its seconds of fear).
    constexpr float kDisplacedFarYd = 150.0f;
    inline bool DisplacedCounts(bool sameMap, float distance) { return sameMap && distance <= kDisplacedFarYd; }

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
        bool otherLevel = false;      // spawned above or below the pack's spot, on another floor (SpawnOnOtherLevel)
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
    // be dead, a living unit counts only if it plausibly belongs to the row - its spawn point is
    // within kPackLeadRadius of the row's position, or it stands right at the row (the member radius:
    // it would be met there anyway). A patrol of another group that only comes by, perhaps on the floor
    // above, is not the row's: pulling it brings its own group. Boss rows keep the nearest unit
    // of the entry, whatever its distance (a boss moves, patrols, has several spawn points).
    constexpr float kNoLeadLimit = 1.0e9f;
    constexpr float kPackLeadRadius = 30.0f;

    // A row with a stand spot is held to the member radius: the spot is picked for the row's own group, so a unit of the
    // next group is out of reach from it. Such a unit kept the row open with nothing to pull, and the party stood at the
    // spot until the idle limit. The next group has its own row, or is met on the way.
    inline float RowLeadLimit(bool bossPack, bool hasStand, float memberRadius)
    {
        return bossPack ? kNoLeadLimit : hasStand ? memberRadius : kPackLeadRadius;
    }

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

    inline bool SpawnedAtRow(PackUnitFacts const& u, float memberRadius)
    {
        return !u.otherLevel && u.spawnDistToPack <= memberRadius;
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
            if (!u.expectedEntry || !SpawnedAtRow(u, memberRadius))
                continue;
            if (u.alive)
                return false;
            evidence = true;
        }
        return evidence;
    }

    inline bool BelongsToRow(PackUnitFacts const& u, float memberRadius, float leadRadius)
    {
        return !u.otherLevel && (u.spawnDistToPack <= leadRadius || u.distToPack <= memberRadius);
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
            if (!u.expectedEntry || (limitLead && !BelongsToRow(u, memberRadius, leadRadius)))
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
                member = u.id == nearest || SpawnedAtRow(u, memberRadius) || (u.alive && u.attackingParty);
            else
                add = u.alive && u.attackingParty;

            if (!member && !add)
            {
                if (u.expectedEntry)
                {
                    ++r.rejected;
                    if (limitLead && u.alive && !BelongsToRow(u, memberRadius, leadRadius))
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
        if (o.displaced)
            return prev;  // nothing in sight, but an enemy of the fight is alive out there: the pack is not done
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
    // The whole fight at the stand spot: `fight=spot`
    // ---------------------------------------------------------------------------------------
    //
    // A stand spot decides where a pull is made. Archers and casters stay where they stand, though, and the tank and the
    // melee damage dealers run to them: into the camp the spot keeps the party out of. A row with `stand=` whose note
    // also carries `fight=spot` keeps them back for that row, whatever the settings TankStand and MeleeStand say: neither
    // goes to a unit that stands where an idle enemy would notice them, within the limits of those two rules.
    // Any other value, or a token that does not end the way tokens do, is no token.
    enum class FightNoteKind : uint8_t
    {
        None,       // no fight= token
        Spot,
        Malformed,  // a fight= token with another value: ignored
    };

    inline FightNoteKind ParseFightNote(std::string_view note)
    {
        std::string_view const key = "fight=";
        auto const word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        for (size_t i = note.find(key); i != std::string_view::npos; i = note.find(key, i + 1))
        {
            if (i != 0 && word(note[i - 1]))
                continue;
            size_t j = i + key.size();
            size_t const start = j;
            while (j < note.size() && note[j] >= 'a' && note[j] <= 'z')
                ++j;
            bool const ended = j >= note.size() || note[j] == ' ' || note[j] == ';' || note[j] == ',' || note[j] == ')';
            return ended && note.substr(start, j - start) == "spot" ? FightNoteKind::Spot : FightNoteKind::Malformed;
        }
        return FightNoteKind::None;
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

    // ---------------------------------------------------------------------------------------
    // A scripted boss pair that stops half way (Scarlet Monastery Cathedral: Scarlet Commander
    // Mograine and High Inquisitor Whitemane)
    // ---------------------------------------------------------------------------------------
    // Both are SmartAI creatures; the encounter is a chain of script steps. Mograine falls to 1 health
    // (an invincibility floor set whenever he enters combat) and feigns death; Whitemane comes in, puts
    // herself to sleep at half health, wakes and resurrects him; his "reached point 1" step lifts the
    // floor and he fights on. Two states are seen in which a step never comes and nothing in the
    // party's power moves the fight on:
    //  - HelperAsleep: Mograine stays unattackable (the feigned death) and Whitemane stays alive at
    //    almost no health, without a victim, not casting: her resurrection never started. The party has
    //    nothing to hit.
    //  - BossInvincible: after a wipe the encounter did not reset. Mograine's feigned death, a
    //    one-time step, is spent, his floor is set again on the new fight, and no Whitemane is there to
    //    lift it (dead, or not fighting): he is attackable at 1 health and cannot die.
    // The decision is made from what the world shows; the remedy is the script's own step, sent
    // again (Whitemane: her data message that starts the resurrection; Mograine: his "reached point 1"
    // event), at most kScriptStallMaxActs times a fight and kScriptStallMaxPerRun a run, and only
    // after the state has lasted longer than the script's own steps ever last.
    struct ScriptStallCase
    {
        uint32_t mapId;
        uint32_t bossEntry;
        uint32_t helperEntry;
        uint32_t helperField;  // the helper's data message (SetData field, value) that starts her step
        uint32_t helperValue;
        uint32_t bossPoint;    // the boss's movement-inform point whose script step lifts his floor
    };

    constexpr ScriptStallCase kScriptStallCases[] = {{189, 3976, 3977, 1, 1, 1}};

    inline ScriptStallCase const* FindScriptStallCase(uint32_t mapId, uint32_t bossEntry)
    {
        for (ScriptStallCase const& c : kScriptStallCases)
            if (c.mapId == mapId && c.bossEntry == bossEntry)
                return &c;
        return nullptr;
    }

    inline ScriptStallCase const* FindScriptStallCaseOnMap(uint32_t mapId)
    {
        for (ScriptStallCase const& c : kScriptStallCases)
            if (c.mapId == mapId)
                return &c;
        return nullptr;
    }

    // The pair can be in a stalled state with no fight record holding its boss: the party is in combat
    // with the helper alone, who has no victim, so no unit attacks a party member and no fight opens.
    // The watch then runs on a record of its own while the party is in combat and no fight record
    // holds the boss.
    constexpr float kScriptPairSeekYd = 150.0f;  // how far from the leader the boss is looked for
    inline bool ScriptPairWatchedOutsideFight(bool enabled, bool partyInCombat, bool fightWatchesBoss)
    {
        return enabled && partyInCombat && !fightWatchesBoss;
    }

    // Normal play: unattackable to attackable again takes 24 to 95 s (170 fights; median 34 s), the
    // helper sleeps for about 10 s, and the boss is attackable at its floor for a moment (never seen
    // in a sample outside the stall). The bounds stay clear of all three.
    constexpr uint32_t kScriptStallUnattackableMs = 100000;  // HelperAsleep: the boss unattackable at least this long
    constexpr uint32_t kScriptStallHelperIdleMs = 30000;     // ... and the helper idle (hurt, no victim, not casting) this long
    constexpr uint32_t kScriptStallFloorMs = 45000;          // BossInvincible: the boss attackable at its floor this long
    constexpr uint32_t kScriptStallFloorAnywayMs = 180000;   // ... with a helper that fights on: this long
    constexpr float kScriptStallFloorPct = 0.1f;             // a floor of 1 health is far below this on a boss
    constexpr float kScriptStallHelperHurtPct = 50.0f;       // the helper's own step starts at half health
    constexpr uint8_t kScriptStallMaxActs = 2;               // per boss and fight
    constexpr uint8_t kScriptStallMaxPerRun = 6;             // per session
    constexpr uint32_t kScriptStallActGapMs = 30000;         // between two acts of a fight
    constexpr uint32_t kScriptStallResultMs = 20000;         // how long after an act its result is read

    enum class ScriptStallKind : uint8_t { None, HelperAsleep, BossInvincible };

    // Elapsed ms since a clock value that 0 stands for "not running".
    inline uint32_t ElapsedMs(uint32_t since, uint32_t now)
    {
        return since == 0 ? 0 : uint32_t(now - since);
    }

    struct ScriptStallFacts
    {
        bool bossAttackable = true;
        float bossHealthPct = 100.0f;
        uint32_t bossUnattackableMs = 0;  // how long it has been unattackable without a break (0: attackable)
        uint32_t bossAtFloorMs = 0;       // how long it has been attackable at its floor without a break
        bool helperAlive = false;
        bool helperInCombat = false;
        float helperHealthPct = 100.0f;
        bool helperHasVictim = false;
        bool helperCasting = false;
        uint32_t helperIdleMs = 0;        // how long the helper has been alive, hurt, without a victim, not casting
        uint8_t actsThisFight = 0;
        uint8_t actsThisRun = 0;
        uint32_t msSinceAct = 0xFFFFFFFFu;  // since the last act of this fight (none yet: never)
    };

    // The helper is idle in the sense of HelperAsleep: alive, at or below half health, nobody to attack,
    // nothing being cast. The caller keeps the clock of it.
    inline bool ScriptHelperIdle(bool alive, float healthPct, bool hasVictim, bool casting)
    {
        return alive && healthPct <= kScriptStallHelperHurtPct && !hasVictim && !casting;
    }

    inline ScriptStallKind DecideScriptStall(ScriptStallFacts const& f)
    {
        if (f.actsThisFight >= kScriptStallMaxActs || f.actsThisRun >= kScriptStallMaxPerRun)
            return ScriptStallKind::None;
        if (f.actsThisFight > 0 && f.msSinceAct < kScriptStallActGapMs)
            return ScriptStallKind::None;
        if (!f.bossAttackable)
        {
            if (f.bossUnattackableMs >= kScriptStallUnattackableMs && f.helperAlive &&
                f.helperHealthPct <= kScriptStallHelperHurtPct && !f.helperHasVictim && !f.helperCasting &&
                f.helperIdleMs >= kScriptStallHelperIdleMs)
                return ScriptStallKind::HelperAsleep;
            return ScriptStallKind::None;
        }
        if (f.bossHealthPct <= kScriptStallFloorPct && f.bossAtFloorMs >= kScriptStallFloorMs &&
            (!f.helperAlive || !f.helperInCombat || f.bossAtFloorMs >= kScriptStallFloorAnywayMs))
            return ScriptStallKind::BossInvincible;
        return ScriptStallKind::None;
    }

    inline char const* ToString(ScriptStallKind k)
    {
        switch (k)
        {
            case ScriptStallKind::None:          return "none";
            case ScriptStallKind::HelperAsleep:  return "helper_asleep";
            case ScriptStallKind::BossInvincible: return "boss_invincible";
        }
        return "none";
    }

    // Did the act end the stall? HelperAsleep: the boss can be attacked again (or is dead). BossInvincible:
    // the boss is dead or has health above its floor again.
    inline bool ScriptStallResolved(ScriptStallKind kind, bool bossAlive, bool bossAttackable, float bossHealthPct)
    {
        if (!bossAlive)
            return true;
        if (kind == ScriptStallKind::HelperAsleep)
            return bossAttackable;
        if (kind == ScriptStallKind::BossInvincible)
            return bossHealthPct > kScriptStallFloorPct;
        return false;
    }

    struct LeashFacts
    {
        bool anchorSet = false;
        bool inCombat = false;
        bool hasTarget = false;
        bool targetAttackingParty = false;  // its victim is a party member
        float targetDistFromAnchor = 0.0f;
        float victimDistFromTank = kUnknownDist;  // that victim's distance from the tank
        bool holdPosition = false;  // the target is a fleeing unit the flee guard keeps the tank from chasing (FleeGuardHoldsTank)
    };

    // The facts of the tank's reach/chase decision from what the world says about the target. The
    // victim's distance from the tank only means something for a victim other than the tank: a mob
    // beating the tank itself is judged by its distance from the anchor alone.
    inline LeashFacts MakeLeashFacts(bool anchorSet, bool inCombat, bool hasTarget, float targetDistFromAnchor,
                                     bool victimInParty, bool victimIsTank, float victimDistFromTank, bool holdPosition = false)
    {
        LeashFacts f;
        f.anchorSet = anchorSet;
        f.inCombat = inCombat;
        f.hasTarget = hasTarget;
        f.targetDistFromAnchor = hasTarget ? targetDistFromAnchor : 0.0f;
        f.targetAttackingParty = hasTarget && victimInParty;
        f.victimDistFromTank = f.targetAttackingParty && !victimIsTank ? victimDistFromTank : kUnknownDist;
        // the flee guard never keeps the tank from a unit that is on a party member (one that fled and came back)
        f.holdPosition = hasTarget && holdPosition && !victimInParty;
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
        if (f.holdPosition && !f.targetAttackingParty)
            return false;
        return f.targetDistFromAnchor <= ChaseBound(f, leashRadius, pickupRadius) ||
               VictimNearTank(f.targetAttackingParty, f.victimDistFromTank, f.targetDistFromAnchor, leashRadius,
                            pickupRadius);
    }

    // ---------------------------------------------------------------------------------------
    // A charge of the leading tank in a fight
    // ---------------------------------------------------------------------------------------
    //
    // The class AI of a warrior and a bear asks for its charge after the run to the target, with less weight: whenever the leash
    // sets the run aside, the charge is the next thing it does. So the leash holds for both. And a charge takes the tank to the
    // unit at once, where a run gives the unit time to come: one at a unit that stands where an idle enemy would notice the
    // tank is not made, the tank runs instead.
    enum class ChargeVerdict : uint8_t { Charge, Leash, IdleNear };

    constexpr uint32_t kChargeLookMs = 500;   // the search for an idle enemy is good for this long

    inline char const* ToString(ChargeVerdict v)
    {
        switch (v)
        {
            case ChargeVerdict::Leash:    return "leash";
            case ChargeVerdict::IdleNear: return "idle_near";
            case ChargeVerdict::Charge:   break;
        }
        return "";
    }

    inline ChargeVerdict DecideLeaderCharge(bool inCombat, bool chaseAllowed, bool idleNearTarget)
    {
        if (!inCombat)
            return ChargeVerdict::Charge;  // a charge that opens a fight is the pull controller's
        if (!chaseAllowed)
            return ChargeVerdict::Leash;
        return idleNearTarget ? ChargeVerdict::IdleNear : ChargeVerdict::Charge;
    }

    // ---------------------------------------------------------------------------------------
    // The leading tank does not walk to a standing enemy beside an idle group (AiPlayerbot.DungeonLead.TankStand)
    // ---------------------------------------------------------------------------------------
    //
    // An enemy that stands still in a fight shoots or casts. When an idle enemy would notice the tank at its place, the walk
    // there opens the next pack in the middle of this fight. The tank stays where it is while a ranged damage dealer is up to
    // kill the unit, kTankStandMaxMs for one unit at most. It goes to one that beats another member, and to a boss.
    constexpr float kTankStandReachYd = 8.0f;
    constexpr float kPullStandAwayYd = 15.0f;       // a unit this far from the tank that hits a member shoots or casts (PullStand)
    constexpr uint32_t kTankStandMaxMs = 20000;
    // On a row that keeps its fight at the spot (`fight=spot`) the tank and the melee wait this long for one unit instead: a
    // healer or a caster that stays with its camp outlives the shorter limits, and the camp joined right after them.
    constexpr uint32_t kRowSpotMaxMs = 60000;
    constexpr uint32_t kTankStandQuietMs = 10000;   // not asked for this long: the next wait for the unit is a new one

    struct TankStandFacts
    {
        bool inCombat = false;
        bool boss = false;
        bool targetFights = false;
        bool targetMoves = false;
        bool targetOnMember = false;   // its victim is a member other than the tank
        bool targetBeatsMember = false;  // ... and it stands in melee range of that member
        bool rowKeepsSpot = false;     // the row says `fight=spot`
        bool rangedUp = false;         // a living ranged damage dealer of the party is near enough to hit it
        bool idleNearTarget = false;
        float targetYd = 0.0f;
        uint32_t msHeld = 0;           // since the tank was first kept from this unit
    };

    enum class TankStand : uint8_t { Stay, NoCase, Close, OnMember, NoRanged, Clear, TimeLimit };

    inline char const* ToString(TankStand v)
    {
        switch (v)
        {
            case TankStand::Stay:      return "stay";
            case TankStand::NoCase:    return "no_case";
            case TankStand::Close:     return "close";
            case TankStand::OnMember:  return "on_member";
            case TankStand::NoRanged:  return "no_ranged";
            case TankStand::Clear:     return "clear";
            case TankStand::TimeLimit: return "time_limit";
        }
        return "unknown";
    }

    inline TankStand DecideTankStand(TankStandFacts const& f)
    {
        if (!f.inCombat || f.boss || !f.targetFights)
            return TankStand::NoCase;
        // the two exceptions of such a row below are for a unit that shoots or walks off, not for one at a member's side
        if (f.rowKeepsSpot && f.targetBeatsMember)
            return TankStand::OnMember;
        // a unit that walks about far off (a patrol, one that runs for help) comes to the tank or leads it into the next group:
        // on a row that keeps the spot it is not followed there, whoever it is after
        if (f.targetMoves && !(f.rowKeepsSpot && f.targetYd > kPullStandAwayYd))
            return TankStand::NoCase;
        if (f.targetMoves)
            return !f.idleNearTarget ? TankStand::Clear : f.msHeld >= kRowSpotMaxMs ? TankStand::TimeLimit : TankStand::Stay;
        if (f.targetYd <= kTankStandReachYd)
            return TankStand::Close;
        // on a row that keeps the spot, a unit that stands far off and casts at a member is no reason to go
        if (f.targetOnMember && !(f.rowKeepsSpot && f.targetYd > kPullStandAwayYd))
            return TankStand::OnMember;
        if (!f.rangedUp)
            return TankStand::NoRanged;
        if (!f.idleNearTarget)
            return TankStand::Clear;
        return f.msHeld >= (f.rowKeepsSpot ? kRowSpotMaxMs : kTankStandMaxMs) ? TankStand::TimeLimit : TankStand::Stay;
    }

    // ---------------------------------------------------------------------------------------
    // A walk that outlived its reason
    // ---------------------------------------------------------------------------------------
    //
    // A walk is ordered for what was true then: the route goes on, or the marked boss stands down the hall. When a
    // fight begins on the way, an enemy at the tank's side gives it no reason for a new move, and the leash only
    // refuses new ones - so the old walk runs to its end, through whatever stands there. The leader's walk is cut when
    // it fights and the walk leads to none of its enemies.

    constexpr float kStaleWalkRestYd = 12.0f;    // a walk with less than this left ends by itself
    constexpr float kStaleWalkReachYd = 12.0f;   // a walk that ends this near to a unit (or to the fight's place) goes to it
    constexpr float kStaleWalkCloserYd = 3.0f;   // ... and so does one that ends this much nearer to the unit than the leader is

    struct WalkTarget
    {
        bool known = false;
        float leaderYd = 0.0f;       // from the leader to the unit
        float destYd = 0.0f;         // from the end of the walk to the unit
        bool chaseAllowed = true;    // the leash lets the leader go to it
    };

    struct StaleWalkFacts
    {
        bool fights = false;         // the leader fights an enemy
        bool walking = false;        // a walk is under way that an order started (no chase, no follow, no flight, no knockback)
        bool deliberate = false;     // the module or the pull sent it there for this fight: a dodge, a crowd control order, the
                                     // stand spot, the pull's way back; or it is in the water or in the air
        bool bossFight = false;      // a boss of the route is in the fight: its positioning is the encounter's
        float restYd = 0.0f;         // from the leader to the end of the walk
        float destAnchorYd = kUnknownDist;  // from the end of the walk to the fight's anchor
        WalkTarget victim;           // the unit it hits
        WalkTarget chosen;           // the unit it has chosen (may be the same)
    };

    enum class StaleWalk : uint8_t
    {
        Keep,
        NoTarget,    // it fights and has no unit of its own: the walk is the old one
        Leash,       // the walk goes to a unit the leash keeps it from
        PastTarget,  // the walk leads away from the unit it fights
    };

    inline char const* ToString(StaleWalk w)
    {
        switch (w)
        {
            case StaleWalk::Keep:       return "keep";
            case StaleWalk::NoTarget:   return "no_target";
            case StaleWalk::Leash:      return "leash";
            case StaleWalk::PastTarget: return "past_target";
        }
        return "keep";
    }

    inline bool WalkGoesTo(WalkTarget const& t)
    {
        return t.known && t.chaseAllowed &&
               (t.destYd <= kStaleWalkReachYd || t.destYd <= t.leaderYd - kStaleWalkCloserYd);
    }

    inline StaleWalk DecideStaleWalk(StaleWalkFacts const& f)
    {
        if (!f.fights || !f.walking || f.deliberate || f.bossFight || f.restYd <= kStaleWalkRestYd ||
            f.destAnchorYd <= kStaleWalkReachYd)
            return StaleWalk::Keep;
        if (WalkGoesTo(f.victim) || WalkGoesTo(f.chosen))
            return StaleWalk::Keep;
        if (!f.victim.known && !f.chosen.known)
            return StaleWalk::NoTarget;
        if ((f.victim.known && !f.victim.chaseAllowed) || (f.chosen.known && !f.chosen.chaseAllowed))
            return StaleWalk::Leash;
        return StaleWalk::PastTarget;
    }

    // A fight member running for help (flee for assistance, fleeing) is the first kill target only
    // while it is within the leash radius of the anchor: beyond it the party is not sent after it,
    // and the plan goes on with what is near.
    inline bool FleeingIsTarget(bool runningForHelp, float distFromAnchor, float leashRadius)
    {
        return runningForHelp && distFromAnchor <= leashRadius;
    }

    // ---------------------------------------------------------------------------------------
    // Flee guard (AiPlayerbot.DungeonLead.FleeGuard)
    // ---------------------------------------------------------------------------------------
    //
    // A creature that runs for help at the end of its health (flee for assistance, or fleeing) brings the next pack: the
    // party's way to stop it is to kill it where it runs, with what reaches, and not to walk after it out of the place the
    // fight is held in. A unit is guarded when the setting is on, it and the party fight, it runs for help and it has
    // kFleeGuardHealthPct of its health or less. What the guard changes:
    //   - the unit is the first kill target as far as the fight reaches (the fight radius, not the leash radius), so that
    //     the damage dealers with a ranged attack finish it;
    //   - the tank does not walk after it (the reach actions are held) while another enemy is still on the party;
    //   - a member that is no tank and no healer and has a root or a snare holds it (FleeHoldVerdict), and a root on it is
    //     no crowd control hold: the party goes on killing it.
    // Nothing here names a creature: the facts are the unit's state and health.
    constexpr uint32_t kFleeGuardHealthPct = 15;
    constexpr uint32_t kFleeHoldGapMs = 3000;    // one cast per guarded unit in this time, from the whole party

    struct FleeGuardFacts
    {
        bool enabled = false;         // AiPlayerbot.DungeonLead.FleeGuard
        bool alive = false;
        bool unitInCombat = false;
        bool partyInCombat = false;
        bool runningForHelp = false;  // flee for assistance or fleeing (the motion master / the unit state)
        uint32_t healthPct = 100;
    };

    inline bool FleeGuardActive(FleeGuardFacts const& f)
    {
        return f.enabled && f.alive && f.unitInCombat && f.partyInCombat && f.runningForHelp && f.healthPct <= kFleeGuardHealthPct;
    }

    // A guarded unit is a kill target as far as the fight reaches; an unguarded one running for help within the leash.
    inline bool FleeGuardIsTarget(bool guarded, float distFromAnchor, float fightRadius)
    {
        return guarded && distFromAnchor <= fightRadius;
    }

    // The tank holds its place against a guarded unit while another enemy is on the party; with nothing else left the walk to
    // the unit is the fight itself.
    inline bool FleeGuardHoldsTank(bool guarded, bool otherEnemiesOnParty)
    {
        return guarded && otherEnemiesOnParty;
    }

    // A root or snare cast around the caster (Frost Nova, Piercing Howl): the guarded unit is inside the radius with a margin
    // (it runs), and a spell that deals damage is not cast with a held unit inside the radius - a damage breaks the hold, a
    // spell without damage (the Howl) leaves it alone.
    constexpr float kFleeHoldAreaMarginYd = 1.5f;
    // An area spell also wakes a creature that has not noticed the party: no hostile creature that is alive, not in combat and not the
    // guarded unit may be within the radius and kFleeHoldAreaIdleYd (it would join the fight), whatever the spell does.
    constexpr float kFleeHoldAreaIdleYd = 2.0f;
    // Why an area spell is held back (the reason counters), in the order the rules are read.
    enum class FleeAreaVerdict : uint8_t
    {
        Ok,
        OutOfRadius,  // the unit is outside the radius less the margin (or the spell has no radius)
        Held,         // a damage spell with a crowd-controlled unit inside the radius
        Idle,         // a creature that has not noticed the party is near
    };

    inline FleeAreaVerdict JudgeFleeArea(bool spellDamages, float unitDistYd, float radiusYd, uint32_t heldInRadius, uint32_t idleNearby = 0)
    {
        if (!(radiusYd > 0.f) || unitDistYd > radiusYd - kFleeHoldAreaMarginYd)
            return FleeAreaVerdict::OutOfRadius;
        if (spellDamages && heldInRadius > 0)
            return FleeAreaVerdict::Held;
        return idleNearby == 0 ? FleeAreaVerdict::Ok : FleeAreaVerdict::Idle;
    }

    inline bool FleeAreaHoldOk(bool spellDamages, float unitDistYd, float radiusYd, uint32_t heldInRadius, uint32_t idleNearby = 0)
    {
        return JudgeFleeArea(spellDamages, unitDistYd, radiusYd, heldInRadius, idleNearby) == FleeAreaVerdict::Ok;
    }

    // The result of a hold cast that was recorded, read when the unit is looked at again. A result is written for a recorded hold
    // only: the unit that is gone (despawned, another map) or an entry older than kFleeResultStaleMs (a cast of an earlier session
    // whose unit has the same identifier) is dropped without one.
    constexpr uint32_t kFleeResultWaitMs = 2500;
    constexpr uint32_t kFleeResultStaleMs = 12000;
    enum class FleeResultVerdict : uint8_t
    {
        Wait,
        Drop,
        Landed,
        Immune,
        Resisted,
        UnitDied,
    };

    inline FleeResultVerdict JudgeFleeResult(bool unitFound, bool unitAlive, bool landed, bool immune, uint32_t ageMs)
    {
        if (!unitFound || ageMs > kFleeResultStaleMs)
            return FleeResultVerdict::Drop;
        if (landed)
            return FleeResultVerdict::Landed;
        if (!unitAlive)
            return FleeResultVerdict::UnitDied;
        if (ageMs < kFleeResultWaitMs)
            return FleeResultVerdict::Wait;
        return immune ? FleeResultVerdict::Immune : FleeResultVerdict::Resisted;
    }

    inline char const* ToString(FleeResultVerdict v)
    {
        switch (v)
        {
            case FleeResultVerdict::Wait:     return "wait";
            case FleeResultVerdict::Drop:     return "drop";
            case FleeResultVerdict::Landed:   return "landed";
            case FleeResultVerdict::Immune:   return "immune";
            case FleeResultVerdict::Resisted: return "resisted_or_missed";
            case FleeResultVerdict::UnitDied: return "unit_died";
        }
        return "drop";
    }

    enum class FleeHoldVerdict : uint8_t
    {
        Cast,
        NotGuarded,   // the unit is no guarded one
        Role,         // a tank or a healer holds its place
        Busy,         // the member casts already (or its bot is stunned or the like)
        Throttled,    // a member cast at the unit a moment ago
        Slowed,       // a root or a snare is on the unit already
        NoSpell,      // the member has no root or snare it knows
        Immune,       // the unit is immune to every root and snare of the member
        Cooldown,
        Mana,
        Reach,        // out of range or sight
    };

    inline char const* ToString(FleeHoldVerdict v)
    {
        switch (v)
        {
            case FleeHoldVerdict::Cast:       return "cast";
            case FleeHoldVerdict::NotGuarded: return "not_guarded";
            case FleeHoldVerdict::Role:       return "role";
            case FleeHoldVerdict::Busy:       return "busy";
            case FleeHoldVerdict::Throttled:  return "throttled";
            case FleeHoldVerdict::Slowed:     return "slowed";
            case FleeHoldVerdict::NoSpell:    return "no_spell";
            case FleeHoldVerdict::Immune:     return "immune";
            case FleeHoldVerdict::Cooldown:   return "cooldown";
            case FleeHoldVerdict::Mana:       return "mana";
            case FleeHoldVerdict::Reach:      return "reach";
        }
        return "cast";
    }

    struct FleeHoldFacts
    {
        bool guarded = false;       // FleeGuardActive for the unit
        bool tankOrHealer = false;  // the member's role
        bool busy = false;          // casting, or cannot act
        bool throttled = false;     // another cast at the unit within kFleeHoldGapMs
        bool slowed = false;        // a root or snare mechanic is on the unit
        bool spellKnown = false;    // the member knows a spell whose effect is a root or a snare
        bool immune = false;        // the unit is immune to all of them
        bool onCooldown = false;
        bool manaEnough = true;
        bool inReach = false;       // range and line of sight of the spell
    };

    inline FleeHoldVerdict JudgeFleeHold(FleeHoldFacts const& f)
    {
        if (!f.guarded)
            return FleeHoldVerdict::NotGuarded;
        if (f.tankOrHealer)
            return FleeHoldVerdict::Role;
        if (f.slowed)
            return FleeHoldVerdict::Slowed;
        if (f.throttled)
            return FleeHoldVerdict::Throttled;
        if (f.busy)
            return FleeHoldVerdict::Busy;
        if (!f.spellKnown)
            return FleeHoldVerdict::NoSpell;
        if (f.immune)
            return FleeHoldVerdict::Immune;
        if (f.onCooldown)
            return FleeHoldVerdict::Cooldown;
        if (!f.manaEnough)
            return FleeHoldVerdict::Mana;
        if (!f.inReach)
            return FleeHoldVerdict::Reach;
        return FleeHoldVerdict::Cast;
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

    // The leader stands at the spot and the first kill target of the plan is out of its pull range or sight, while
    // another unit of the row is in both: the kill order ranks the units of a pack by what they do, not by how near
    // they stand, and a spot is measured to the unit of the row. After a short while (a patrol may come nearer) the
    // pull is opened on that other unit; the kill order is as ever once the fight has begun.
    constexpr uint32_t kStandOpenOtherMs = 4000;
    inline bool StandOpensOther(bool hasStand, bool atSpot, bool leaderInCombat, bool primaryInReach, bool otherInReach)
    {
        return hasStand && atSpot && !leaderInCombat && !primaryInReach && otherInReach;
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

    // A boss of a scripted pair (ScriptStallCase) that cannot be attacked is feigning death on its own
    // script while its partner fights or waits: the party has nothing to pull and the try is not a
    // failed one - no order is given at it, so none is refused, and the clocks of the establishing
    // wait do not run on it. The hold is bounded by a clock of its own, kept in the lead state: it
    // starts on the first pass the condition is true, is longer than the fake death takes and than the
    // encounter nudge needs (the stuck-fight limits stand behind it), and once it has run out the hold
    // stays off until the condition has been false once, so the pull states it passes through cannot
    // start it again. After it the pull goes the way it went before.
    constexpr uint32_t kScriptHoldMaxMs = 240000;
    struct ScriptHold
    {
        uint32_t since = 0;   // the first pass the condition was true (0: it is not)
        bool spent = false;   // the bound has run out and the condition has not been false since
    };
    // One pass: the condition (a scripted boss, unattackable, on a row without a stand spot) and the
    // clock's state; the state after the pass, and whether the pull is held.
    inline bool ScriptHoldPass(ScriptHold& h, bool condition, uint32_t now)
    {
        if (!condition)
        {
            h = ScriptHold();
            return false;
        }
        if (h.spent)
            return false;
        if (h.since == 0)
        {
            h.since = now ? now : 1;  // 0 means "not running"
            return true;
        }
        if (uint32_t(now - h.since) >= kScriptHoldMaxMs)
        {
            h.spent = true;
            return false;
        }
        return true;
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

    // The longest the pull waits in Marking for the Sap of a rogue that opens the pack.
    constexpr uint32_t kSapOpenerWaitMs = 12000;

    // The id a pull carries through its records (the decision before it, the order, the fight it leads to), so that what
    // the decision counted and what joined pair exactly. One book per leader: an id is given by the decision, or by the
    // order when no decision came before it; the fight takes it (once) when it opens soon enough after the last record
    // of the pull; a fight that no record of a pull precedes has none (0).
    constexpr uint32_t kPullIdOrderMs = 180000;  // the longest between a decision and the order it belongs to
    constexpr uint32_t kPullIdFightMs = 60000;   // the longest between the last record of a pull and its fight
    struct PullIdBook
    {
        uint32_t seq = 0;       // ids given so far (the first is 1)
        uint32_t pending = 0;   // the id of the pull not yet in a fight (0 = none)
        uint32_t touchedMs = 0; // the clock of its last record
        bool ordered = false;   // its order has been given

        // A decision about a pull is recorded: it always opens a pull of its own.
        uint32_t Decide(uint32_t nowMs)
        {
            pending = ++seq;
            touchedMs = nowMs;
            ordered = false;
            return pending;
        }
        // The pull is ordered: the decision just before it, or a pull of its own (a retry has its own decision or none).
        uint32_t Order(uint32_t nowMs)
        {
            if (!pending || ordered || nowMs - touchedMs > kPullIdOrderMs)
                pending = ++seq;
            touchedMs = nowMs;
            ordered = true;
            return pending;
        }
        // A fight opens: the id of the pull it belongs to, 0 when no pull is behind it.
        uint32_t Fight(uint32_t nowMs)
        {
            uint32_t const id = pending && nowMs - touchedMs <= kPullIdFightMs ? pending : 0;
            pending = 0;
            ordered = false;
            return id;
        }
    };

    // How long the pull waited in Marking for an opener (a Sap or a trap): from the first pass that saw the wait to the pass
    // that ended it.
    struct OpenerWait
    {
        bool seen = false;
        uint32_t sinceMs = 0;
        void Note(bool waiting, uint32_t nowMs)
        {
            if (waiting && !seen)
            {
                seen = true;
                sinceMs = nowMs;
            }
        }
        // 0 when no wait was seen
        uint32_t WaitedMs(uint32_t nowMs) const { return seen ? nowMs - sinceMs : 0; }
        void Clear() { seen = false; sinceMs = 0; }
    };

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
        bool memberFights = false;  // a member of the party fights something (set only where the leader is held)
        bool pullBusy = false;      // the leader's own pull (OwnRangedPull) is under way: no order of the controller's
        bool openerWaiting = false; // a rogue's Sap opens the pack and has not landed (AiPlayerbot.DungeonLead.CcSapOpen)
        bool prePullBack = false;   // the decision before the order sent the leader to another spot: the pull waits for it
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
                if ((f.packAlive && f.targetHeld) || f.resting || f.memberFights || f.pullBusy)
                    return PullState::Approaching;
                if (!f.partyReady)
                    return PullState::WaitingParty;
                // the one wait of the pull for the Sap that opens the pack, bounded here: it ends with the Sap, a discovery,
                // any combat (a member that fights holds the pull above), or kSapOpenerWaitMs in this state
                if (f.targetMarked)
                    return f.openerWaiting && f.msInState < kSapOpenerWaitMs ? PullState::Marking : PullState::Initiating;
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
                // (a member fighting something outside the row is such a fight too, where the leader waits)
                if (!f.packAlive || !f.inPullRange || f.leaderInCombat || f.memberFights || f.pullBusy)
                    return PullState::Approaching;
                if (!f.partyReady)
                    return f.current == PullState::WaitingParty && f.msInState >= p.partyWaitMaxMs
                               ? PullState::Failed
                               : PullState::WaitingParty;
                if (f.patrolNear && f.msPatrolHeld < p.patrolHoldMaxMs)
                    return PullState::WaitingPatrol;
                if (f.prePullBack)
                    return PullState::Approaching;
                return PullState::Marking;
        }
    }

    // The reach of a tank's pull with a bow, a gun or a crossbow. mod-playerbots looks the spell's range up by the name
    // "shoot bow" (gun, crossbow), but the spell a character knows is "Shoot": it finds none and falls back to the
    // bot's "shoot" range, `Playerbots.ShootDistance`, 5 yd by default. So a warrior ran up to its target to
    // pull it: the pack noticed the tank on the way, the next pack as well, and no shot was made. The spell's range
    // is given to the bot as its own "shoot" range before the order, unless it has one (the `range` chat
    // command). A thrown weapon is found by its name and needs nothing.
    constexpr float kShotPullYd = 30.0f;
    constexpr uint32_t kWeaponBow = 2;
    constexpr uint32_t kWeaponGun = 3;
    constexpr uint32_t kWeaponCrossbow = 18;

    inline bool ShotRangeDue(bool pullsByShot, uint32_t weaponSubclass, float ownRange)
    {
        return pullsByShot && ownRange < 0.1f && ownRange > -0.1f &&
               (weaponSubclass == kWeaponBow || weaponSubclass == kWeaponGun || weaponSubclass == kWeaponCrossbow);
    }

    // mod-playerbots ends a pull ("pull end") as soon as the pulled unit is casting, which is meant for a caster that answers
    // the shot from where it stands. A unit that casts or channels while it is idle (the Shadowmoon Adepts of the Blood
    // Furnace channel until they are attacked) ends the pull that way before the shot is made: the order is accepted, the
    // tank does nothing, and when the holds run out the party walks into the room. So while the order is young and the
    // unit is not in combat yet, its casting does not end the pull.
    constexpr uint32_t kPullShotMs = 6000;

    inline bool PullEndHeld(bool rangedOrder, uint32_t msSinceOrder, bool targetAlive, bool targetInCombat, bool targetCasting)
    {
        return rangedOrder && msSinceOrder < kPullShotMs && targetAlive && !targetInCombat && targetCasting;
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

    // A bear tank on the walk (AiPlayerbot.DungeonLead.TankFormOnWalk). Outside combat the class AI leaves the bear
    // form for every buff, cure and heal on the party and goes back into it only in combat, and most fights begin
    // without a pull order of the module: the tank then takes the first hits in caster form, with a third of its
    // armor or less. So the leader shifts back when it walks on. The shift is an instant and costs a third of the
    // base mana: one in kWalkFormEveryMs at the most, so that a heal on the walk and the shift after it do not take
    // turns. Not in the water (the class AI swims in its own form) and not on a mount.
    constexpr uint32_t kWalkFormEveryMs = 8000;

    struct WalkFormFacts
    {
        bool bearTank = false;
        bool inBearForm = false;
        bool knowsAForm = false;
        bool inCombat = false;
        bool busy = false;   // casting, eating or drinking
        bool apart = false;  // in the water or mounted
        bool shifted = false;        // a shift of this rule has been made
        uint32_t msSinceShift = 0;   // and how long ago
    };

    inline bool WalkFormDue(WalkFormFacts const& f)
    {
        if (!f.bearTank || f.inBearForm || !f.knowsAForm || f.inCombat || f.busy || f.apart)
            return false;
        return !f.shifted || f.msSinceShift >= kWalkFormEveryMs;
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

    // Whether the leader has engaged a unit of the row. Being the leader's chosen target is not enough: the
    // tank's AI picks the next boss as its victim from afar, while the party still rests or waits, and a hold that
    // ended on that sent the party past the tank to a boss nobody had pulled, through the packs around it.
    inline bool LeaderFightsUnit(bool inCombatWithUnit, bool unitIsVictim, bool unitInCombat)
    {
        return inCombatWithUnit || (unitIsVictim && unitInCombat);
    }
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
        bool arrivalPending = false;   // arrival hold: a unit of the row has the leader as victim and has not settled yet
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
                if (f.arrivalPending && !f.memberIsVictim)
                    return BossOpen::Hold;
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
        if (f.arrivalPending && !f.memberIsVictim)
            return BossOpen::Hold;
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

    // An attack of mod-playerbots' dungeon strategies that takes its target from the "attackers" of the party: the unit
    // with the skull counts as one of them, so the damage dealers open the row as soon as it is marked. The action names
    // no target before it runs, so it is held as long as every unit of the held row is (BossOpenHoldsRow).
    inline bool IsUpstreamSkullOpener(std::string const& name) { return name == "krik'thir priority"; }

    // An action that counts as one before a hit: made at most this long before it (a shot or a spell in flight), or
    // noted within a moment after it (the note is written when the action returns, the hit may come inside it).
    constexpr uint32_t kHitActionBeforeMs = 3000;
    constexpr uint32_t kHitActionAfterMs = 100;
    inline bool IsActionBeforeHit(uint32_t actionMs, uint32_t hitMs)
    {
        // (the server's millisecond clock wraps: the difference is taken as a signed number)
        int32_t const before = int32_t(hitMs - actionMs);
        return before <= int32_t(kHitActionBeforeMs) && before >= -int32_t(kHitActionAfterMs);
    }

    // ---------------------------------------------------------------------------------------
    // The hold lasts until the pack has arrived at the tank
    // ---------------------------------------------------------------------------------------
    // The hold above ended the moment a unit of the pack had the tank as its victim, which is the moment of
    // the pull shot: the damage dealers and the healer then fought at once, while the pack was still
    // 20 to 30 yards from the tank, and the first hits and heals of a member who stands 3 yards from the tank
    // made the pack turn on that member (in recorded heroic pulls a pack row's hold ended with a member
    // beaten in 7 to 34 % of the pulls). With the arrival hold the party keeps waiting while the unit has
    // the tank as its victim, until the unit has been next to the tank (kArrivalReachYd) or has stood still
    // (a caster or archer that does not come) for kArrivalSettleMs, so the tank has the unit's attention
    // and some threat before the first damage dealer hits it. Never a wait on a pull that went wrong: a
    // unit that attacks another member, or a pack that has done so, ends the hold for the whole pack at
    // once, a unit that attacks neither the tank nor a member does not hold, and the wait is bounded by
    // kArrivalMaxMs from the first moment the unit had the tank as its victim. AiPlayerbot.DungeonLead.
    // ArrivalHold: 0 = never, 1 = heroic dungeons, 2 = every dungeon.
    constexpr uint32_t kArrivalHoldOff = 0;
    constexpr uint32_t kArrivalHoldHeroic = 1;
    constexpr uint32_t kArrivalHoldAll = 2;
    constexpr float kArrivalReachYd = 8.0f;
    constexpr uint32_t kArrivalSettleMs = 1500;
    constexpr uint32_t kArrivalMaxMs = 6000;
    // The own pull's hold must outlast the run in and the settling: the longest the entry stays live.
    constexpr uint32_t kOwnPullArrivalHoldMs = 8000;

    inline bool ArrivalHoldCovers(uint32_t mode, bool heroicMap)
    {
        return mode >= kArrivalHoldAll || (mode == kArrivalHoldHeroic && heroicMap);
    }

    // ---------------------------------------------------------------------------------------
    // The tank stays where it pulled from (AiPlayerbot.DungeonLead.PullStand)
    // ---------------------------------------------------------------------------------------
    //
    // A ranged pull brings the enemies to the tank, out of reach of the next group. The stock tank does not wait for
    // them: its target is out of melee, so it runs or charges at it the moment the shot is away, and the fight
    // is held where the enemies stood - next to whoever stands there too. With this the tank makes no such move after
    // a ranged pull until
    //  - its target is close (kPullStandReachYd), or has gone for another member of the party (but not one that stands far
    //    off beside an idle group and casts at the member: StandsAwayOnMember),
    //  - its target stands off (a caster) and no idle group is near it, after kPullStandOffMs,
    //  - kPullStandMaxMs have passed; with an idle group near the target, kPullStandIdleMaxMs (the party's ranged
    //    members kill a caster that stands there).
    constexpr uint32_t kPullStandOff = 0;
    constexpr uint32_t kPullStandHeroic = 1;
    constexpr uint32_t kPullStandAll = 2;
    constexpr float kPullStandReachYd = 4.0f;  // (at 8 yd the tank walked 4 to 5 yd towards every unit that came)
    constexpr uint32_t kPullStandOffMs = 3000;
    constexpr uint32_t kPullStandMaxMs = 8000;
    constexpr uint32_t kPullStandIdleMaxMs = 20000;

    inline bool PullStandCovers(uint32_t mode, bool heroicMap)
    {
        return mode >= kPullStandAll || (mode == kPullStandHeroic && heroicMap);
    }

    // The rules TankStand and MeleeStand: by their setting, or for a row that keeps its fight at the spot (`fight=spot`)
    inline bool StandRuleCovers(uint32_t mode, bool heroicMap, bool rowKeepsSpot)
    {
        return rowKeepsSpot || PullStandCovers(mode, heroicMap);
    }

    struct PullStandFacts
    {
        uint32_t msSinceOrder = 0;
        float targetYd = 0.0f;         // from the tank to the unit it would move to
        bool targetOnMember = false;   // the unit's victim is a member of the party other than the tank
        bool targetFights = false;     // the unit is in combat: the shot has landed
        bool targetMoves = false;      // the unit is on its way
        bool idleNearTarget = false;   // an idle enemy would notice the tank where the unit is
    };

    enum class PullStand : uint8_t
    {
        Stay,
        Close,     // the unit is close
        OnMember,  // the unit beats a member: the tank goes and gets it
        StandsOff, // the unit does not come
        TimeLimit,
    };

    inline char const* ToString(PullStand v)
    {
        switch (v)
        {
            case PullStand::Stay:      return "stay";
            case PullStand::Close:     return "close";
            case PullStand::OnMember:  return "on_member";
            case PullStand::StandsOff: return "stands_off";
            case PullStand::TimeLimit: return "time_limit";
        }
        return "unknown";
    }

    // A caster or an archer that shoots at a member from where it stands, far from the tank and beside an idle group. An
    // enemy that beats a member has run to the party, and the tank fetches it there; to this one the tank would run into
    // the next group, which costs the party far more than the shots. It is taunted from the spot (PeelHealer) and left to
    // the ranged members, for as long as any other caster beside an idle group (kPullStandIdleMaxMs).
    inline bool StandsAwayOnMember(PullStandFacts const& f)
    {
        return f.targetOnMember && f.targetFights && !f.targetMoves && f.idleNearTarget && f.targetYd > kPullStandAwayYd;
    }

    inline PullStand DecidePullStand(PullStandFacts const& f)
    {
        if (f.targetOnMember && !StandsAwayOnMember(f))
            return PullStand::OnMember;
        if (f.targetYd <= kPullStandReachYd)
            return PullStand::Close;
        if (f.msSinceOrder >= (f.idleNearTarget ? kPullStandIdleMaxMs : kPullStandMaxMs))
            return PullStand::TimeLimit;
        if (f.targetFights && !f.targetMoves && !f.idleNearTarget && f.msSinceOrder >= kPullStandOffMs)
            return PullStand::StandsOff;
        return PullStand::Stay;
    }

    // The leader on the stand spot of its row with no pull of its own going on: no run and no charge at a unit away from
    // the spot. Before the fight the controller's ranged pull is the only way to open; a fight that began without it
    // (a charge, a patrol, a member) is held from the spot like a pull (Arm), once: not again for
    // kStandArmAgainMs after such a wait has ended.
    constexpr float kStandMoveSpotYd = 4.0f;
    constexpr uint32_t kStandArmAgainMs = 30000;

    enum class StandMove : uint8_t { Free, Hold, Arm };

    inline StandMove DecideStandMove(bool atSpot, bool inCombat, bool targetOnMember, float targetYd, bool waitEnded,
                                     uint32_t msSinceEnd)
    {
        if (!atSpot || targetOnMember || targetYd <= kPullStandReachYd)
            return StandMove::Free;
        if (!inCombat)
            return StandMove::Hold;
        return waitEnded && msSinceEnd < kStandArmAgainMs ? StandMove::Free : StandMove::Arm;
    }

    // Whether the verdict ends the wait for the whole pull, not for the one unit only.
    inline bool PullStandEnds(PullStand v) { return v == PullStand::StandsOff || v == PullStand::TimeLimit; }

    // ---------------------------------------------------------------------------------------
    // The melee damage dealers stay with the tank (AiPlayerbot.DungeonLead.MeleeStand)
    // ---------------------------------------------------------------------------------------
    //
    // A melee damage dealer runs or charges at the kill target wherever it stands. An enemy that does not come to the
    // tank (a caster, an archer) often stands beside the next group, and the member who goes there has that group on
    // itself, far from the tank. So it makes no such move while its target is away from the tank and an idle enemy
    // would notice a member where the target is. The ranged members go on, the target may come, and the wait is
    // bounded: kMeleeStandMaxMs in a fight, then it goes as before.
    constexpr float kMeleeStandReachYd = 8.0f;   // a target this close to the member is fought
    constexpr float kMeleeStandTankYd = 12.0f;   // as is one this close to the tank
    constexpr uint32_t kMeleeStandMaxMs = 15000;
    constexpr uint32_t kMeleeStandQuietMs = 10000;  // not asked for this long: the next wait is a new one
    constexpr uint32_t kMeleeStandLookMs = 500;     // the idle enemies are looked for this often

    struct MeleeStandFacts
    {
        bool tankUp = false;          // the leading tank is alive, on the map
        float targetYd = 0.0f;        // from the member to its target
        float targetTankYd = 0.0f;    // from the tank to that target
        bool idleNearTarget = false;  // an idle enemy would notice the member where the target is
        uint32_t msHeld = 0;          // since the member was first kept back in this fight
        bool rowKeepsSpot = false;    // the row says `fight=spot`
        bool rangedUp = false;        // a living ranged damage dealer of the party is near enough to hit the target
    };

    // How long the member waits: longer on a row that keeps the spot, but only while somebody can kill the unit from there
    inline uint32_t MeleeStandMaxMs(bool rowKeepsSpot, bool rangedUp)
    {
        return rowKeepsSpot && rangedUp ? kRowSpotMaxMs : kMeleeStandMaxMs;
    }

    enum class MeleeStand : uint8_t
    {
        Stay,
        NoTank,
        Close,     // the target is at the member or at the tank
        Clear,     // nobody idle is near the target
        TimeLimit,
    };

    inline char const* ToString(MeleeStand v)
    {
        switch (v)
        {
            case MeleeStand::Stay:      return "stay";
            case MeleeStand::NoTank:    return "no_tank";
            case MeleeStand::Close:     return "close";
            case MeleeStand::Clear:     return "clear";
            case MeleeStand::TimeLimit: return "time_limit";
        }
        return "unknown";
    }

    inline MeleeStand DecideMeleeStand(MeleeStandFacts const& f)
    {
        if (!f.tankUp)
            return MeleeStand::NoTank;
        if (f.targetYd <= kMeleeStandReachYd || f.targetTankYd <= kMeleeStandTankYd)
            return MeleeStand::Close;
        if (f.msHeld >= MeleeStandMaxMs(f.rowKeepsSpot, f.rangedUp))
            return MeleeStand::TimeLimit;
        return f.idleNearTarget ? MeleeStand::Stay : MeleeStand::Clear;
    }

    // ---------------------------------------------------------------------------------------
    // The damage dealers stay below the tank's threat (AiPlayerbot.DungeonLead.ThreatHold)
    // ---------------------------------------------------------------------------------------
    //
    // An enemy turns to another member when that member's threat is above 110 % of its victim's (a member in melee
    // range) or 130 % (one farther away). The class AI does not look at this, so the enemies left the tank one after
    // another for whoever hit hardest. A damage dealer leaves out an attack on a unit that is on the leading tank when
    // its threat with one more hit would come to that limit. A unit that is nearly dead is finished, a unit that is not
    // on the tank is attacked as before. Bounded: after kThreatHoldMaxMs without a pause the member is free for
    // kThreatHoldLiftMs, so a tank that cannot act does not stop the party's damage. The swings of the weapon and the
    // pets go on all the time.
    constexpr float kThreatMeleeLimit = 1.10f;
    constexpr float kThreatRangedLimit = 1.30f;
    constexpr float kThreatHoldMargin = 0.95f;
    constexpr float kThreatHoldDyingPct = 15.0f;
    constexpr float kThreatHoldAreaYd = 10.0f;       // an area spell is judged by the units this close to its place
    constexpr float kThreatHitDecay = 0.9f;
    constexpr uint32_t kThreatHitGapMs = 3000;       // two looks this far apart say nothing about one hit
    constexpr uint32_t kThreatHoldMaxMs = 6000;
    constexpr uint32_t kThreatHoldLiftMs = 2000;
    constexpr uint32_t kThreatHoldGapMs = 1000;      // nothing left out for this long: the hold is over

    struct ThreatHoldFacts
    {
        bool onTank = false;      // the unit's victim is the leading tank
        float mine = 0.0f;        // the member's threat on it
        float tank = 0.0f;        // the tank's
        float hit = 0.0f;         // what one hit of the member adds
        bool melee = false;       // the member is in melee range of it
        float unitHpPct = 100.0f;
    };

    enum class ThreatHoldVerdict : uint8_t
    {
        Stay,
        NotOnTank,
        Dying,
        Below,
    };

    inline ThreatHoldVerdict DecideThreatHold(ThreatHoldFacts const& f)
    {
        if (!f.onTank)
            return ThreatHoldVerdict::NotOnTank;
        if (f.unitHpPct < kThreatHoldDyingPct)
            return ThreatHoldVerdict::Dying;
        float const limit = f.tank * (f.melee ? kThreatMeleeLimit : kThreatRangedLimit) * kThreatHoldMargin;
        return f.mine + f.hit >= limit ? ThreatHoldVerdict::Stay : ThreatHoldVerdict::Below;
    }

    // The threat of one hit, from the growth seen between two looks: the largest lately, which fades with each smaller one.
    inline float ThreatHitEstimate(float hit, float growth)
    {
        return growth > 0.0f ? std::max(growth, hit * kThreatHitDecay) : hit;
    }

    // ---------------------------------------------------------------------------------------
    // The stop before an enemy on the way (AiPlayerbot.DungeonLead.WayStop)
    // ---------------------------------------------------------------------------------------
    //
    // A walk order is a whole path, and the leader is on it for seconds at a run. An idle enemy whose aggro range
    // the path enters was met in the middle of the walk: no pull was decided, its group was not counted and the
    // party was not held. So the path is looked at before it is walked: it ends where the first such enemy is in
    // pull range and in sight, and the leader opens the fight from there as its own pull. Where there is no such
    // place before the enemy notices the leader (round a corner), the walk goes on as before. Bounded: after
    // kWayStopMaxMs at one enemy the walk passes it.
    constexpr uint32_t kWayStopOff = 0;
    constexpr uint32_t kWayStopHeroic = 1;
    constexpr uint32_t kWayStopAll = 2;
    constexpr float kWayLookYd = 45.0f;       // this much of the path is looked at (a walk order lasts 5 s at the most)
    constexpr float kWayStepYd = 2.0f;        // the spacing of the places looked at
    constexpr float kWaySlackYd = 3.0f;       // added to the enemy's aggro range
    constexpr float kWayReachMarginYd = 2.0f; // the stop is this much inside the pull range
    constexpr uint32_t kWayStopMaxMs = 30000; // below the stuck clock of the walk
    constexpr uint32_t kWayOrderGapMs = 3000; // between two attack orders at one stop
    constexpr uint32_t kWayLookGapMs = 500;   // between two looks while the leader stands at one
    constexpr uint32_t kWaySpentMs = 60000;   // an enemy that was given up is left out for this long

    inline bool WayStopCovers(uint32_t mode, bool heroicMap)
    {
        return mode >= kWayStopAll || (mode == kWayStopHeroic && heroicMap);
    }

    struct WayPlace
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    struct WayUnit
    {
        WayPlace at;
        float aggroYd = 0.0f;
        float zReachYd = 0.0f;  // an enemy further above or below does not notice the leader
    };

    // The places along the path, kWayStepYd apart, the first one where the leader stands.
    inline std::vector<WayPlace> WaySamples(std::vector<WayPlace> const& path, float lookYd = kWayLookYd)
    {
        std::vector<WayPlace> out;
        if (path.empty())
            return out;
        out.push_back(path.front());
        float next = kWayStepYd, done = 0.0f;
        for (size_t i = 1; i < path.size(); ++i)
        {
            WayPlace const &a = path[i - 1], &b = path[i];
            float const len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
            for (; len > 0.0f && next <= done + len && next <= lookYd; next += kWayStepYd)
            {
                float const t = (next - done) / len;
                out.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
            }
            done += len;
        }
        return out;
    }

    // The first place at which the enemy would notice the leader, -1 when there is none.
    inline int WayEnters(std::vector<WayPlace> const& samples, WayUnit const& u)
    {
        for (size_t i = 0; i < samples.size(); ++i)
            if (std::hypot(samples[i].x - u.at.x, samples[i].y - u.at.y) <= u.aggroYd + kWaySlackYd &&
                std::fabs(samples[i].z - u.at.z) <= u.zReachYd)
                return int(i);
        return -1;
    }

    // The first place up to `enters` from which the enemy is in reach and in sight, -1 when there is none.
    template <class Sees>
    inline int WayStopAt(std::vector<WayPlace> const& samples, WayUnit const& u, int enters, float reachYd, Sees const& sees)
    {
        for (int i = 0; i <= enters && i < int(samples.size()); ++i)
        {
            WayPlace const& s = samples[size_t(i)];
            float const yd = std::sqrt((s.x - u.at.x) * (s.x - u.at.x) + (s.y - u.at.y) * (s.y - u.at.y) +
                                       (s.z - u.at.z) * (s.z - u.at.z));
            if (yd <= reachYd && sees(i))
                return i;
        }
        return -1;
    }

    enum class WayStop : uint8_t
    {
        Walk,   // nothing in the way, or nowhere to stop for it
        Cut,    // the walk ends at the stop
        Hold,   // the leader is at the stop: it opens the fight from here
        Spent,  // it has stood there too long: the walk passes the enemy
    };

    inline char const* ToString(WayStop v)
    {
        switch (v)
        {
            case WayStop::Walk:  return "walk";
            case WayStop::Cut:   return "cut";
            case WayStop::Hold:  return "hold";
            case WayStop::Spent: return "spent";
        }
        return "unknown";
    }

    inline WayStop DecideWayStop(int enters, int stop, uint32_t heldMs)
    {
        if (enters < 0 || stop < 0)
            return WayStop::Walk;
        if (heldMs >= kWayStopMaxMs)
            return WayStop::Spent;
        return stop == 0 ? WayStop::Hold : WayStop::Cut;
    }

    // Whether the leader orders its attack now: the party is ready for a pull, no pull is under way and the last
    // order is a while ago.
    inline bool WayStopOrders(bool partyReady, bool pullBusy, bool ordered, uint32_t msSinceOrder)
    {
        return partyReady && !pullBusy && (!ordered || msSinceOrder >= kWayOrderGapMs);
    }

    struct ArrivalFacts
    {
        bool arrival = false;              // the hold asks for the arrival (ArrivalHoldCovers, a pack hold)
        bool held = false;                 // the unit is in the live hold
        bool hasVictim = false;
        bool victimIsLeader = false;
        bool victimIsMember = false;       // the victim is a member of the party other than the leader
        bool packBeatsMember = false;      // any unit of the hold has a member other than the leader as victim
        uint32_t msSinceLeaderVictim = 0;  // the unit has had the leader as victim for this long
        uint32_t msArrived = 0;            // ... and has been next to the leader (or standing still) for this long
    };

    enum class ArrivalVerdict : uint8_t
    {
        Free,         // not held: the class AI decides
        NoVictim,     // held: nothing has a victim yet
        Approaching,  // held: the unit has the leader as victim and is still on its way
        Settling,     // held: the unit has arrived, the settle time is not over
        Settled,      // released: the unit has been at the leader for kArrivalSettleMs
        MemberBeaten, // released: the pull went wrong, the party fights
        TimedOut,     // released: kArrivalMaxMs after the unit had the leader as victim
        Other,        // released: the unit has a victim that is neither the leader nor a member
    };

    inline char const* ToString(ArrivalVerdict v)
    {
        switch (v)
        {
            case ArrivalVerdict::Free:         return "free";
            case ArrivalVerdict::NoVictim:     return "no_victim";
            case ArrivalVerdict::Approaching:  return "approaching";
            case ArrivalVerdict::Settling:     return "settling";
            case ArrivalVerdict::Settled:      return "settled";
            case ArrivalVerdict::MemberBeaten: return "member_beaten";
            case ArrivalVerdict::TimedOut:     return "timeout";
            case ArrivalVerdict::Other:        return "other";
        }
        return "free";
    }

    inline ArrivalVerdict DecideArrival(ArrivalFacts const& f)
    {
        if (!f.held)
            return ArrivalVerdict::Free;
        if (!f.arrival)
            return f.hasVictim ? ArrivalVerdict::Other : ArrivalVerdict::NoVictim;
        if (f.victimIsMember || f.packBeatsMember)
            return ArrivalVerdict::MemberBeaten;
        if (!f.hasVictim)
            return ArrivalVerdict::NoVictim;
        if (!f.victimIsLeader)
            return ArrivalVerdict::Other;
        if (f.msSinceLeaderVictim >= kArrivalMaxMs)
            return ArrivalVerdict::TimedOut;
        if (f.msArrived >= kArrivalSettleMs)
            return ArrivalVerdict::Settled;
        return f.msArrived > 0 ? ArrivalVerdict::Settling : ArrivalVerdict::Approaching;
    }

    inline bool ArrivalBlocksAttack(ArrivalVerdict v)
    {
        return v == ArrivalVerdict::NoVictim || v == ArrivalVerdict::Approaching || v == ArrivalVerdict::Settling;
    }

    // A pack hold of the controller's pass goes on while any unit of the row has not settled
    // (DecideBossOpen's `arrivalPending`): a unit that has the leader as victim and has not settled or timed out.
    inline bool ArrivalPending(ArrivalVerdict v)
    {
        return v == ArrivalVerdict::Approaching || v == ArrivalVerdict::Settling;
    }

    // Whether a unit counts as arrived at the leader: next to it, or not moving (it will not come).
    inline bool ArrivedAtLeader(float distToLeaderYd, bool unitMoving)
    {
        return distToLeaderYd <= kArrivalReachYd || !unitMoving;
    }

    // ---------------------------------------------------------------------------------------
    // Crowd control goes with the pull
    // ---------------------------------------------------------------------------------------
    // The target plan marks a crowd control target (the moon) once a fight is on: the icon
    // comes seconds after the first hit and the mage's Polymorph later still, with the pack already on the
    // party; and mod-playerbots' crowd control looks at units on a threat list only, so a
    // marker on an unaggroed unit is no order for a mage, priest, hunter or paladin (a druid's or warlock's
    // trigger would act on the marker alone, once the bot fights). With AiPlayerbot.DungeonLead.CcOpen the module
    // plans the crowd control of a pack of three or more at the moment the pull order is given (a row's pull and the
    // leader's own ranged pull alike) and gives the members that can do it an order of their own:
    //  - one unit per member, by what the member can cast on the unit's creature type (kCcKinds), never the units
    //    the party kills first, a boss, a unit that is not an elite or one with far less health than the pack's
    //    strongest (a weak unit dies first, it is never held), and at least two units are left to be killed;
    //  - each held unit gets the marker of its kind (AiPlayerbot.DungeonLead.CcMarkers; a second unit of the same
    //    kind the square) and the caster's own "rti cc" is set to it, so that the class AI renews the hold by its
    //    own triggers when it breaks - the marker is taken off, and the "rti cc" put back, when the order is over;
    //  - a second member that can hold the unit is its backup: it casts when the first has failed (no landing in
    //    time, out of range, no line of sight, dead). A real player of a class that has such a kind gets that
    //    kind's marker on a unit, and a bot of the same class is the backup after AiPlayerbot.DungeonLead.
    //    CcPlayerBackupSeconds, when nobody has held the unit by then;
    //  - the caster casts from its own AI tick, as the pull order goes out. An order is bounded: it ends when the
    //    unit is dead, when only held units are left, when nothing landed kCcOrderMaxMs after it was given, after
    //    kCcCastTries casts that did not land, and after kCcReapplyMax renewals of a hold that broke. A priest
    //    that is the only healer does not cast while a member is in need of a heal.
    // Sap and Freezing Trap (kinds that are only an opening of a planned pull) are planned only when the member
    // can cast them on the unit from where it stands.
    constexpr uint32_t kCcOpenOff = 0;
    constexpr uint32_t kCcOpenHeroic = 1;
    constexpr uint32_t kCcOpenAll = 2;
    constexpr uint32_t kCcOpenMinPack = 3;        // units in the pack for a plan at all
    constexpr uint32_t kCcOpenKeepToKill = 2;     // units never held: the party must have something to fight
    constexpr uint32_t kCcWeakHealthPct = 50;     // a unit with less than this % of the pack's strongest health is no hold
    constexpr uint32_t kCcOrderMaxMs = 9000;      // an order that landed nothing this long after it was given ends
    constexpr uint32_t kCcOrderLifeMs = 90000;    // ... and no order lives longer than this
    constexpr uint32_t kCcIdleOrderMs = 15000;    // out of combat an order ends this long after it was given ...
    constexpr uint32_t kTrapStandMaxMs = 30000;   // ... but the trap's and the Sap's, once the opener is ready (the trap lies,
    constexpr uint32_t kSapStandMaxMs = 60000;    // the Sap has landed), run from then, for the trap's own life and the Sap's duration

    // An order out of combat ends when it has waited long enough for the pull: from the order for most, from the moment the
    // opener is ready for a trap or a Sap (`msSinceReady` 0 = not an opener or not ready yet), bounded by `readyBoundMs`.
    inline bool CcIdleOrderEnds(bool fightOn, uint32_t ageMs, uint32_t msSinceReady, uint32_t readyBoundMs)
    {
        if (fightOn)
            return false;
        return msSinceReady ? msSinceReady >= readyBoundMs : ageMs >= kCcIdleOrderMs;
    }
    constexpr uint32_t kCcCastTries = 3;
    constexpr uint32_t kCcReapplyMax = 3;
    constexpr uint32_t kCcCastGapMs = 2500;       // the wait after a cast (a cast of 1.5 s, the aura, the tick)
    constexpr uint32_t kCcOutOfRangeGiveUpMs = 3000;
    // An order for the units that joined a fight (CcExtras) walks its caster into reach: the time the caster is free and still
    // cannot cast (out of range, out of sight, moving) before the order gives up, counted from when it was first blocked.
    constexpr uint32_t kCcExtraGiveUpMs = 9000;
    constexpr uint32_t kCcExtraOrderMaxMs = 15000;  // ... and the order's own time then
    constexpr uint32_t kCcBlockedUnset = 0xFFFFFFFFu;
    constexpr float kCcApproachMarginYd = 5.0f;   // the caster stands this far inside the spell's range
    constexpr float kCcApproachMinYd = 8.0f;      // ... and never closer to the unit than this
    constexpr uint32_t kCcOthersGoneMs = 1500;    // no enemy but the held ones for this long: they are killed now ("attackers" is kept for 1 s)
    constexpr uint32_t kCcArmGraceMs = 2500;      // the grace from the start of a fight, in which enemies that are not seen yet are not "none"
    constexpr float kCcAoeVetoYd = 10.0f;         // an area spell with a held unit this close is not made
    constexpr float kCcRangeMarginYd = 2.0f;
    constexpr uint32_t kCcHealerBusyHealthPct = 50;  // a member below this: a priest that is the only healer heals first
    constexpr uint32_t kCcPlayerBackupMaxSeconds = 30;
    // Crowd control in a fight that no pull plan covers (AiPlayerbot.DungeonLead.CcInFight): looked at for this long from the
    // fight's first sighting (the guard pass is ~2 s wide, so a few tries), and a pull plan made this long before the fight
    // began (or at any time after) is the fight's plan.
    constexpr uint32_t kCcInFightWindowMs = 8000;
    constexpr uint32_t kCcInFightPlanLookbackMs = 30000;

    // What a member can hold a unit with. The first five (and Hex, last: a shaman of level 80, humanoids and beasts) are crowd
    // control that lasts; Sap and the trap are the opening of a planned pull (a unit that is not fighting yet).
    enum class CcKind : uint8_t { Polymorph, Shackle, Hibernate, Banish, Repentance, Sap, Trap, Hex, Roots, Count };
    constexpr uint32_t kCcKinds = uint32_t(CcKind::Count);

    inline char const* CcKindSpell(uint32_t k)
    {
        static char const* const names[kCcKinds] = {"polymorph", "shackle undead", "hibernate", "banish",
                                                    "repentance", "sap", "freezing trap", "hex", "entangling roots"};
        return k < kCcKinds ? names[k] : "";
    }

    // Every hold but a banish breaks by damage (a banished unit takes none: it is immune to all damage), so a renewal
    // waits for a damage over time to run out for those only.
    inline bool CcHoldBreaksOnDamage(uint32_t kind) { return kind != uint32_t(CcKind::Banish); }

    // Whether an aura of the caster on the unit is the hold of an order of this kind: any hold aura (sleep, polymorph, banish,
    // shackle, ...) for every kind, and for a root order also a root - Entangling Roots is no hold in the sense of
    // CcHold::IsHoldAura (its mechanic is a root and it has no damage interrupt), so only the order that cast it looks for it.
    inline bool CcOrderAuraCounts(uint32_t kind, bool holdAura, bool rootAura)
    {
        return holdAura || (kind == uint32_t(CcKind::Roots) && rootAura);
    }

    inline char const* CcKindKey(uint32_t k)
    {
        static char const* const keys[kCcKinds] = {"polymorph", "shackle", "hibernate", "banish", "repentance", "sap", "trap", "hex", "roots"};
        return k < kCcKinds ? keys[k] : "";
    }

    // Sap is cast before the pull, from where the rogue stands unseen next to the unit.
    inline bool CcKindIsOpening(uint32_t k) { return k == uint32_t(CcKind::Sap); }

    // The trap is laid before the pull and the unit is brought to it by Distracting Shot after it: a kind the member plays
    // by itself, so a real player's class marker is not given for it.
    inline bool CcKindIsTrap(uint32_t k) { return k == uint32_t(CcKind::Trap); }

    // The spell a kind's order casts at the unit when the hold goes out (the trap's is the shot that brings the unit to it).
    inline char const* CcKindCastSpell(uint32_t k) { return CcKindIsTrap(k) ? "distracting shot" : CcKindSpell(k); }

    inline bool CcOpenCovers(uint32_t mode, bool heroicMap)
    {
        return mode >= kCcOpenAll || (mode == kCcOpenHeroic && heroicMap);
    }

    // The raid markers by index (star 0 ... skull 7, as mod-playerbots counts them) and the marker of each kind.
    // Skull and cross are the party's kill order and are never a crowd control marker; the square is the free one:
    // the second unit of a kind, and the third kill target.
    constexpr int kIconStar = 0, kIconCircle = 1, kIconDiamond = 2, kIconTriangle = 3, kIconMoon = 4, kIconSquare = 5,
                  kIconCross = 6, kIconSkull = 7;

    inline char const* IconName(int i)
    {
        static char const* const names[8] = {"star", "circle", "diamond", "triangle", "moon", "square", "cross", "skull"};
        return i >= 0 && i < 8 ? names[i] : "";
    }

    inline int IconByName(std::string_view n)
    {
        for (int i = 0; i < 8; ++i)
            if (n == IconName(i))
                return i;
        return -1;
    }

    // Hex has the star, not the moon: every bot's own "rti cc" is the moon by default (mod-playerbots' RtiCcValue), so a Hex on the
    // moon would be taken up by the class AI of a mage or a priest; the star is acted on only by a bot whose "rti cc" is set to it
    // (Sap's rogue is never set); a unit that Sap or Hex already marks makes the second kind take the square.
    struct CcMarkerTable
    {
        int icon[kCcKinds] = {kIconMoon, kIconMoon, kIconCircle, kIconDiamond, kIconDiamond, kIconStar, kIconTriangle, kIconStar, kIconCircle};
    };

    // "polymorph=moon,shackle=moon,hibernate=circle": what the string names replaces the default of that kind; an
    // unknown kind or marker, skull and cross are left out. Returns how many entries were taken.
    inline uint32_t ParseCcMarkers(std::string const& text, CcMarkerTable& table)
    {
        uint32_t taken = 0;
        size_t pos = 0;
        while (pos <= text.size())
        {
            size_t end = text.find(',', pos);
            if (end == std::string::npos)
                end = text.size();
            std::string item = text.substr(pos, end - pos);
            pos = end + 1;
            size_t const eq = item.find('=');
            if (eq == std::string::npos)
                continue;
            auto const trim = [](std::string s)
            {
                while (!s.empty() && s.front() == ' ')
                    s.erase(s.begin());
                while (!s.empty() && s.back() == ' ')
                    s.pop_back();
                return s;
            };
            std::string const key = trim(item.substr(0, eq));
            int const icon = IconByName(trim(item.substr(eq + 1)));
            if (icon < 0 || icon == kIconSkull || icon == kIconCross)
                continue;
            for (uint32_t k = 0; k < kCcKinds; ++k)
                if (key == CcKindKey(k))
                {
                    table.icon[k] = icon;
                    ++taken;
                }
        }
        return taken;
    }

    // The marker of the n-th unit of a kind: its own, then the square; -1 when none is free (no more orders).
    inline int CcIconFor(CcMarkerTable const& table, uint32_t kind, std::vector<int> const& used)
    {
        int const own = table.icon[kind];
        if (std::find(used.begin(), used.end(), own) == used.end())
            return own;
        if (std::find(used.begin(), used.end(), kIconSquare) == used.end())
            return kIconSquare;
        return -1;
    }

    inline bool CcOpenKindForClass(uint8_t classId, uint32_t& kind)
    {
        // class ids of the core: warrior 1, paladin 2, hunter 3, rogue 4, priest 5, death knight 6, shaman 7, mage 8,
        // warlock 9, druid 11
        switch (classId)
        {
            case 2:  kind = uint32_t(CcKind::Repentance); return true;
            case 3:  kind = uint32_t(CcKind::Trap); return true;
            case 4:  kind = uint32_t(CcKind::Sap); return true;
            case 5:  kind = uint32_t(CcKind::Shackle); return true;
            case 7:  kind = uint32_t(CcKind::Hex); return true;
            case 8:  kind = uint32_t(CcKind::Polymorph); return true;
            case 9:  kind = uint32_t(CcKind::Banish); return true;
            case 11: kind = uint32_t(CcKind::Hibernate); return true;
            default: return false;
        }
    }

    // Whether a kind of hold works on a creature type (the core's creature type ids: beast 1, dragonkin 2, demon 3,
    // elemental 4, giant 5, undead 6, humanoid 7, critter 8, mechanical 9). Used for a real player's class, whose
    // spells the module cannot ask the class AI about.
    inline bool CcKindHitsType(uint32_t kind, uint32_t creatureType)
    {
        switch (CcKind(kind))
        {
            case CcKind::Polymorph:   return creatureType == 7 || creatureType == 1 || creatureType == 8;
            case CcKind::Shackle:     return creatureType == 6;
            case CcKind::Hibernate:   return creatureType == 1 || creatureType == 2;
            case CcKind::Banish:      return creatureType == 3 || creatureType == 4;
            case CcKind::Repentance:  return creatureType == 7 || creatureType == 3 || creatureType == 2 || creatureType == 5 ||
                                             creatureType == 6;
            case CcKind::Sap:         return creatureType == 7 || creatureType == 1 || creatureType == 3 || creatureType == 2;
            case CcKind::Trap:        return true;
            case CcKind::Hex:         return creatureType == 7 || creatureType == 1;
            case CcKind::Roots:       return true;  // a root holds any creature type that is not immune to it
            case CcKind::Count:       break;
        }
        return false;
    }

    // What the Sap of a rogue can do to a unit (AiPlayerbot.DungeonLead.CcSap): ranks 1 to 3 work on humanoids only;
    // a beast, a demon or a dragonkin needs rank 4, which is the rogue's from level 71. The core's own data on the
    // spell (the creature types it names and its highest target level) must agree, and a unit more than
    // kSapLevelSlack levels above the rogue is not tried. Judged from the rogue's real rank and the unit as it is now
    // (live entry and type: a faction swap changes both).
    constexpr uint32_t kSapRank4MinLevel = 71;
    constexpr uint32_t kSapLevelSlack = 3;

    enum class SapVerdict : uint8_t { Possible, NoRank, TypeNotHit, RankTooLowForType, LevelTooHigh };

    struct SapFacts
    {
        uint32_t rank = 0;           // the highest rank of Sap the rogue knows, 0 = none
        uint32_t rogueLevel = 0;
        uint32_t unitType = 0;       // the core's creature type id of the unit now
        uint32_t unitLevel = 0;
        uint32_t spellTypeMask = 0;  // SpellInfo::TargetCreatureType of that rank, 0 = any
        uint32_t spellMaxLevel = 0;  // SpellInfo::MaxLevel of that rank, 0 = none
    };

    inline SapVerdict JudgeSap(SapFacts const& f)
    {
        if (!f.rank)
            return SapVerdict::NoRank;
        bool const humanoid = f.unitType == 7;
        bool const rank4Type = f.unitType == 1 || f.unitType == 2 || f.unitType == 3;
        if (!humanoid && !rank4Type)
            return SapVerdict::TypeNotHit;
        if (rank4Type && (f.rank < 4 || f.rogueLevel < kSapRank4MinLevel))
            return SapVerdict::RankTooLowForType;
        if (f.spellTypeMask && f.unitType >= 1 && f.unitType <= 31 && !(f.spellTypeMask & (1u << (f.unitType - 1))))
            return SapVerdict::TypeNotHit;
        if ((f.spellMaxLevel && f.unitLevel > f.spellMaxLevel) || f.unitLevel > f.rogueLevel + kSapLevelSlack)
            return SapVerdict::LevelTooHigh;
        return SapVerdict::Possible;
    }

    inline char const* ToString(SapVerdict v)
    {
        switch (v)
        {
            case SapVerdict::Possible:          return "possible";
            case SapVerdict::NoRank:            return "no_sap";
            case SapVerdict::TypeNotHit:        return "type";
            case SapVerdict::RankTooLowForType: return "rank_for_type";
            case SapVerdict::LevelTooHigh:      return "level";
        }
        return "possible";
    }

    // The two settings that cover a dungeon alike (0 = off, 1 = heroic dungeons, 2 = every dungeon).
    inline bool CcHoldCovers(uint32_t mode, bool heroicMap) { return CcOpenCovers(mode, heroicMap); }

    // The creature priority and crowd control eligibility. Without a row of the threat table (ThreatTable off, no table,
    // or a unit the table does not know) the rule below decides: a caster (mana) first, then the strongest; a unit with
    // far less health than the pack's strongest is never held. With a row, the table's verdict replaces it (ThreatInfo).
    struct CcCreatureFacts
    {
        bool elite = false;
        bool boss = false;
        bool caster = false;   // the power type is mana: true for every creature the core makes (it never sets another), so it rules nothing out
        uint32_t maxHealth = 0;
        uint32_t packMaxHealth = 0;
        bool hasMana = false;  // the creature has a mana pool (its class has one: mage, paladin); a warrior's or a rogue's has none
    };

    inline bool CcWorthHolding(CcCreatureFacts const& f)
    {
        return f.elite && !f.boss && f.packMaxHealth && uint64_t(f.maxHealth) * 100 >= uint64_t(f.packMaxHealth) * kCcWeakHealthPct;
    }

    inline uint32_t CcPriority(CcCreatureFacts const& f) { return (f.caster ? 1000000000u : 0u) + f.maxHealth / 4; }

    // ---------------------------------------------------------------------------------------
    // The threat table in the crowd control choice, the kill order and the interrupt judgement
    // (AiPlayerbot.DungeonLead.ThreatTable; DungeonThreat.h has the rows). A unit without a row is judged by the rules
    // of the module alone, and so is every unit when the setting is off: `known` is false then.
    // ---------------------------------------------------------------------------------------
    inline bool ThreatTableCovers(uint32_t mode, bool heroicMap) { return CcOpenCovers(mode, heroicMap); }

    // The table's crowd control kinds of a module kind: Sap is two bits (the top rank works on more types).
    inline uint32_t ThreatKindBits(uint32_t kind)
    {
        auto const bit = [](DungeonThreat::Cc c) { return 1u << static_cast<unsigned>(c); };
        switch (CcKind(kind))
        {
            case CcKind::Polymorph:  return bit(DungeonThreat::Cc::Polymorph);
            case CcKind::Shackle:    return bit(DungeonThreat::Cc::Shackle);
            case CcKind::Hibernate:  return bit(DungeonThreat::Cc::Hibernate);
            case CcKind::Banish:     return bit(DungeonThreat::Cc::Banish);
            case CcKind::Repentance: return bit(DungeonThreat::Cc::Repentance);
            case CcKind::Sap:        return bit(DungeonThreat::Cc::Sap) | bit(DungeonThreat::Cc::SapLow);
            case CcKind::Trap:       return bit(DungeonThreat::Cc::Trap);
            case CcKind::Hex:        return bit(DungeonThreat::Cc::Hex);
            default:                 return 0;
        }
    }

    // The module kind of a table kind; kCcKinds when the module has no such hold.
    inline uint32_t CcKindOfThreat(DungeonThreat::Cc c)
    {
        switch (c)
        {
            case DungeonThreat::Cc::Polymorph:  return uint32_t(CcKind::Polymorph);
            case DungeonThreat::Cc::Shackle:    return uint32_t(CcKind::Shackle);
            case DungeonThreat::Cc::Hibernate:  return uint32_t(CcKind::Hibernate);
            case DungeonThreat::Cc::Banish:     return uint32_t(CcKind::Banish);
            case DungeonThreat::Cc::Repentance: return uint32_t(CcKind::Repentance);
            case DungeonThreat::Cc::Sap:
            case DungeonThreat::Cc::SapLow:     return uint32_t(CcKind::Sap);
            case DungeonThreat::Cc::Trap:       return uint32_t(CcKind::Trap);
            case DungeonThreat::Cc::Hex:        return uint32_t(CcKind::Hex);
            default:                            return kCcKinds;
        }
    }

    // What the table says about one unit, as the kernels need it.
    struct ThreatInfo
    {
        bool known = false;     // the unit has a row (and the setting is on)
        uint8_t prio = 0;       // DungeonThreat::Prio, 1 = healer ... 5 = strong melee, 0 = none
        bool weak = false;      // never held, killed first
        bool worth = false;     // a hold is worth spending (first grade)
        bool worthLow = false;  // second grade: held only when nothing better is left
        bool never = false;     // never held (boss, weak, non combatant, normal creature, totem)
        bool ranged = false;    // the table's ranged flag: a real caster, not a melee unit with one rare spell
        uint32_t ccMask = 0;    // the table's kinds that may be used
        int planRank = -1;      // place in the pack plan's hold list, -1 when the plan names no hold for the unit
        uint32_t planKind = kCcKinds;  // the module kind the pack plan names for the unit
        int killKey = -1;       // place in the table's kill order of the group, -1 when unknown
    };

    // The facts of a row; `pack` is the pack plan that fits the group (or null), `entry` the unit's normal entry.
    inline ThreatInfo ThreatInfoOf(DungeonThreat::Row const& row, DungeonThreat::Plan const* pack, uint32_t entry)
    {
        ThreatInfo t;
        t.known = true;
        t.prio = uint8_t(row.prio);
        t.weak = row.weak || DungeonThreat::HasFlag(row, DungeonThreat::Weak);
        t.worth = DungeonThreat::HasFlag(row, DungeonThreat::CcWorth);
        t.worthLow = DungeonThreat::HasFlag(row, DungeonThreat::CcWorthLow);
        t.never = DungeonThreat::HasFlag(row, DungeonThreat::CcNever) || DungeonThreat::HasFlag(row, DungeonThreat::Boss) ||
                  DungeonThreat::HasFlag(row, DungeonThreat::NonCombat);
        t.ranged = DungeonThreat::HasFlag(row, DungeonThreat::Ranged);
        t.ccMask = row.ccMask;
        if (pack)
            for (size_t i = 0; i < pack->cc.size(); ++i)
                if (pack->cc[i].first == entry)
                {
                    t.planRank = int(i);
                    t.planKind = CcKindOfThreat(pack->cc[i].second);
                    break;
                }
        return t;
    }

    // The table lets a kind be used on the unit (always when the unit has no row).
    // A root is no kind of the table (it holds a unit a moment): the table lets it be used where it lets any hold be used.
    inline bool ThreatKindAllowed(ThreatInfo const& t, uint32_t kind)
    {
        if (kind == uint32_t(CcKind::Roots))
            return !t.known || t.ccMask != 0;
        return !t.known || (t.ccMask & ThreatKindBits(kind)) != 0;
    }

    // The table calls the unit worth a hold: a weak unit, a boss or a unit that is never held is not, and a unit needs
    // a kind that works; the pack plan's own choice counts as worth.
    inline bool ThreatWorthHolding(ThreatInfo const& t)
    {
        return !t.weak && !t.never && t.ccMask != 0 && (t.worth || t.worthLow || t.planRank >= 0);
    }

    struct CcCandidate
    {
        uint32_t id = 0;
        bool pullTarget = false;   // the units the party kills first (the one the tank pulls, the cross)
        bool controlled = false;   // held by something already
        bool evading = false;
        bool fighting = false;     // already in a fight (an order is for a pack that has not been pulled); for a plan made in a
                                   // fight (CcInFight): already hit by the party (CcUnitHit), the fight's own units are fighting
        bool excluded = false;     // never held: a unit of the fight that a plan for the units that joined it leaves alone (CcExtraEligible)
        bool summoner = false;     // the threat table says it summons: held first among the units that joined (CcExtraEligible)
        CcCreatureFacts facts;
        ThreatInfo threat;
    };

    struct CcOffer
    {
        uint32_t caster = 0;       // index of the member
        uint32_t unit = 0;         // CcCandidate::id
        uint32_t kind = 0;         // CcKind
        bool inRange = true;       // the member is within the spell's range of the unit now, with a clear line of sight: the
                                   // member that can cast at once is the primary, the one that must walk is its backup
    };

    struct CcAssignment
    {
        uint32_t caster = 0;
        uint32_t unit = 0;
        uint32_t kind = 0;
        bool backup = false;
        int icon = -1;
        bool table = false;        // the unit was chosen by the threat table's verdict (src=table), else by the rules
        uint8_t prio = 0;          // the table's priority class of the unit (DungeonThreat::Prio)
    };

    enum class CcPlanWhy : uint8_t
    {
        Planned,
        SmallPack,   // fewer than kCcOpenMinPack units
        NoTarget,    // no unit that may be held
        NoCaster,    // no member can hold any of the units
        NoNeed,      // the group does not need a hold (CcNeed)
    };

    inline char const* ToString(CcPlanWhy w)
    {
        switch (w)
        {
            case CcPlanWhy::Planned:   return "planned";
            case CcPlanWhy::SmallPack: return "small_pack";
            case CcPlanWhy::NoTarget:  return "no_target";
            case CcPlanWhy::NoCaster:  return "no_caster";
            case CcPlanWhy::NoNeed:    return "no_need";
        }
        return "planned";
    }

    struct CcPlan
    {
        CcPlanWhy why = CcPlanWhy::SmallPack;
        std::vector<CcAssignment> orders;  // primaries and backups
    };

    // ---------------------------------------------------------------------------------------
    // The need for crowd control (AiPlayerbot.DungeonLead.CcNeed)
    // ---------------------------------------------------------------------------------------
    // Without the key a pull plan holds as many units as it can (all but kCcOpenKeepToKill of the pack). With it the plan holds
    // what the group needs, and nothing when it needs nothing: a hold costs orders and mana and moves a caster, and only the
    // groups that hurt without one are worth it. The data comes first: the pack plan that fits the group (the table's `holds`,
    // or the length of the plan's hold list, at most kCcNeedMaxHolds; `holds` 0 is a group that never hurts). Without a plan
    // that speaks for the group the size decides: five or more strong units (elite, not weak, not a boss) get kCcNeedMaxHolds
    // holds, three or four units none (a hold there needs a named pack: only some of them hurt), and one or two never. A
    // group with a boss keeps the boss plan and is not touched here.
    constexpr uint32_t kCcNeedMaxHolds = 2;
    constexpr uint32_t kCcNeedBigPack = 5;
    constexpr uint32_t kCcNoCap = std::numeric_limits<uint32_t>::max();

    inline bool CcNeedCovers(uint32_t mode, bool heroicMap) { return CcOpenCovers(mode, heroicMap); }

    struct CcNeedFacts
    {
        bool covered = false;      // the setting covers the dungeon
        bool boss = false;         // a boss is among the units
        uint32_t units = 0;        // living units of the group
        uint32_t strong = 0;       // elite, not weak, not a boss
        bool plan = false;         // a pack plan fits the group
        int planHolds = -1;        // its `holds`
        uint32_t planCc = 0;       // the length of its hold list
    };

    // The most holds the plan may make; kCcNoCap when the key does not apply to the group.
    inline uint32_t CcNeedHolds(CcNeedFacts const& f)
    {
        if (!f.covered || f.boss)
            return kCcNoCap;
        if (f.plan)
        {
            if (f.planHolds >= 0)
                return std::min<uint32_t>(uint32_t(f.planHolds), kCcNeedMaxHolds);
            if (f.planCc > 0)
                return std::min<uint32_t>(f.planCc, kCcNeedMaxHolds);
        }
        return f.strong >= kCcNeedBigPack ? kCcNeedMaxHolds : 0;
    }

    // A unit that counts as strong for the size rule: an elite that is not a boss and not weak (by its row; a unit without
    // one by its health against the pack's strongest, as the module's own rule has it).
    inline bool CcStrongUnit(CcCandidate const& c)
    {
        if (!c.facts.elite || c.facts.boss)
            return false;
        if (c.threat.known)
            return !c.threat.weak;
        return c.facts.packMaxHealth && uint64_t(c.facts.maxHealth) * 100 >= uint64_t(c.facts.packMaxHealth) * kCcWeakHealthPct;
    }

    // The facts of a group for CcNeedHolds; `plan` is the table's plan that fits the group (a boss plan counts as a boss).
    // The pack plan's part of the need: a plan of a pack names its holds, a boss plan counts as a boss. Shared by the plan of
    // the opening (CcNeedOf) and the older single moon (the target manager), so the two answer alike.
    inline void CcNeedUsePlan(CcNeedFacts& f, DungeonThreat::Plan const* plan)
    {
        if (plan && !plan->boss)
        {
            f.plan = true;
            f.planHolds = plan->holds;
            f.planCc = uint32_t(plan->cc.size());
        }
        else if (plan)
            f.boss = true;
    }

    inline CcNeedFacts CcNeedOf(std::vector<CcCandidate> const& units, DungeonThreat::Plan const* plan, bool covered)
    {
        CcNeedFacts f;
        f.covered = covered;
        f.units = uint32_t(units.size());
        for (CcCandidate const& c : units)
        {
            f.boss = f.boss || c.facts.boss;
            f.strong += CcStrongUnit(c) ? 1u : 0u;
        }
        CcNeedUsePlan(f, plan);
        return f;
    }

    // `tableFallback`: no unit of the pack has a row that calls it worth a hold (CcTableFallback), so the module's rule
    // decides for the units with a row too, as it would without a table - but never for a weak unit, a unit that is
    // never held, or a unit no kind works on.
    inline bool CcMayHold(CcCandidate const& c, bool tableFallback = false)
    {
        bool worth = false;
        if (!c.threat.known)
            worth = CcWorthHolding(c.facts);
        else if (tableFallback)
            worth = !c.threat.weak && !c.threat.never && c.threat.ccMask != 0 && CcWorthHolding(c.facts);
        else
            worth = ThreatWorthHolding(c.threat) && !c.facts.boss;
        return worth && !c.pullTarget && !c.controlled && !c.evading && !c.fighting && !c.excluded;
    }

    // True when the pack has units with a row and none of them is worth a hold by the table.
    inline bool CcTableFallback(std::vector<CcCandidate> const& units)
    {
        bool anyKnown = false;
        for (CcCandidate const& c : units)
        {
            anyKnown = anyKnown || c.threat.known;
            if (c.threat.known && CcMayHold(c, false))
                return false;
        }
        return anyKnown;
    }

    // The order the units are held in, the unit that matters most first. With the table: the pack plan's own list, then
    // the priority class (healer, controller or hard hitting caster, unit that goes for the healer, ranged caster, strong
    // melee), the second grade last of all; the unit with the table's ranged flag, then the stronger caster, first within a class. A unit without a row is placed by
    // the rule (a caster, then the strongest) between the two grades. Without any row this is the rule alone.
    inline bool CcBefore(CcCandidate const* a, CcCandidate const* b)
    {
        // a unit that summons goes first (only set for the units that joined a fight, CcExtraEligible)
        if (a->summoner != b->summoner)
            return a->summoner;
        auto const group = [](CcCandidate const* c) { return c->threat.known ? (c->threat.worthLow && !c->threat.worth ? 2 : 0) : 1; };
        bool const planA = a->threat.known && a->threat.planRank >= 0, planB = b->threat.known && b->threat.planRank >= 0;
        if (planA != planB)
            return planA;
        if (planA && a->threat.planRank != b->threat.planRank)
            return a->threat.planRank < b->threat.planRank;
        int const ga = group(a), gb = group(b);
        if (ga != gb)
            return ga < gb;
        if (a->threat.known && b->threat.known && a->threat.prio != b->threat.prio)
        {
            int const pa = a->threat.prio ? a->threat.prio : 9, pb = b->threat.prio ? b->threat.prio : 9;
            return pa < pb;
        }
        // the same class: the unit with the table's ranged flag first (a melee unit with one rare curse does not take the
        // hold from a real caster)
        if (a->threat.known && b->threat.known && a->threat.ranged != b->threat.ranged)
            return a->threat.ranged;
        return CcPriority(a->facts) > CcPriority(b->facts);
    }

    // The units that may be held, in the order they are held in.
    inline std::vector<CcCandidate const*> CcOrdered(std::vector<CcCandidate> const& units)
    {
        std::vector<CcCandidate const*> out;
        bool const fallback = CcTableFallback(units);
        for (CcCandidate const& c : units)
            if (CcMayHold(c, fallback))
                out.push_back(&c);
        std::stable_sort(out.begin(), out.end(), CcBefore);
        return out;
    }

    // The trap holds a unit that runs to the hunter: a unit that fights from range (a mana user) does not run, it casts at
    // the hunter from where it stands.
    inline bool CcTrapMayHold(CcCandidate const& c, bool tableFallback = false)
    {
        return CcMayHold(c, tableFallback) && !c.facts.caster && !c.threat.ranged;
    }

    // One unit per member, one member per unit, and a second member (the backup) for a unit when there is one:
    // the unit that matters most first, the member that can hold the fewest units first (a priest that can only
    // shackle an undead unit is asked before a mage that could hold anything). At most packSize -
    // kCcOpenKeepToKill units are held; `reserved` units are held already (a player's marker).
    // `holdCap`: the most units held (CcNeedHolds; the units held already by `reserved` count toward it); none held when it
    // leaves nothing.
    inline CcPlan PlanCcOrders(std::vector<CcCandidate> const& units, std::vector<CcOffer> const& offers, uint32_t packSize,
                               CcMarkerTable const& table, uint32_t reserved = 0, std::vector<int> usedIcons = {},
                               uint32_t holdCap = kCcNoCap)
    {
        CcPlan plan;
        if (packSize < kCcOpenMinPack)
            return plan;
        uint32_t const capLeft = holdCap == kCcNoCap ? kCcNoCap : (holdCap > reserved ? holdCap - reserved : 0);
        if (capLeft == 0)
        {
            plan.why = CcPlanWhy::NoNeed;
            return plan;
        }
        std::vector<CcCandidate const*> const eligible = CcOrdered(units);
        plan.why = CcPlanWhy::NoTarget;
        if (eligible.empty())
            return plan;
        plan.why = CcPlanWhy::NoCaster;
        uint32_t const keep = kCcOpenKeepToKill + reserved;
        uint32_t const maxHeld = std::min(packSize > keep ? packSize - keep : 0, capLeft);
        auto const offersOf = [&offers](uint32_t caster)
        {
            uint32_t n = 0;
            for (CcOffer const& o : offers)
                n += o.caster == caster;
            return n;
        };
        std::vector<uint32_t> usedCasters;
        std::vector<uint32_t> heldUnits;
        auto const threatOf = [&units](uint32_t unit) -> ThreatInfo
        {
            for (CcCandidate const& c : units)
                if (c.id == unit)
                    return c.threat;
            return ThreatInfo();
        };
        // a kind the table does not allow on the unit is no offer; the kind the pack plan names comes first, then the
        // member that can hold the fewest units (so that the units the others can hold too are not taken from them); a primary
        // that is out of reach is swapped with its backup that is in reach afterwards
        auto const pick = [&](uint32_t unit) -> CcOffer const*
        {
            ThreatInfo const t = threatOf(unit);
            CcOffer const* best = nullptr;
            uint32_t bestCount = 0;
            bool bestPlanned = false;
            // the trap is a unit's hold only when no other kind is offered for it by a member that is free: it holds a
            // second unit, or is the backup
            bool otherKind = false;
            for (CcOffer const& o : offers)
                if (o.unit == unit && !CcKindIsTrap(o.kind) && ThreatKindAllowed(t, o.kind) &&
                    std::find(usedCasters.begin(), usedCasters.end(), o.caster) == usedCasters.end())
                    otherKind = true;
            for (CcOffer const& o : offers)
            {
                if (o.unit != unit || std::find(usedCasters.begin(), usedCasters.end(), o.caster) != usedCasters.end() ||
                    !ThreatKindAllowed(t, o.kind) || (otherKind && CcKindIsTrap(o.kind)))
                    continue;
                uint32_t const n = offersOf(o.caster);
                bool const planned = t.known && o.kind == t.planKind;
                if (!best || (planned && !bestPlanned) || (planned == bestPlanned && n < bestCount))
                {
                    best = &o;
                    bestCount = n;
                    bestPlanned = planned;
                }
            }
            return best;
        };
        for (CcCandidate const* c : eligible)
        {
            if (heldUnits.size() >= maxHeld)
                break;
            CcOffer const* o = pick(c->id);
            if (!o)
                continue;
            int const icon = CcIconFor(table, o->kind, usedIcons);
            if (icon < 0)
                continue;
            usedIcons.push_back(icon);
            usedCasters.push_back(o->caster);
            heldUnits.push_back(c->id);
            plan.orders.push_back({o->caster, o->unit, o->kind, false, icon, c->threat.known, c->threat.prio});
        }
        // the backups: a member that was not asked for anything else
        size_t const primaries = plan.orders.size();
        for (size_t i = 0; i < primaries; ++i)
        {
            CcAssignment const first = plan.orders[i];
            CcOffer const* o = pick(first.unit);
            if (!o)
                continue;
            usedCasters.push_back(o->caster);
            plan.orders.push_back({o->caster, o->unit, o->kind, true, first.icon, first.table, first.prio});
        }
        // a unit's primary that is out of reach (range, sight) hands the hold to its backup when that one is in reach: the member
        // that can cast at once casts, the other stands by. Done after the units were shared out, so that it never takes a
        // member from a unit that nobody else can hold.
        auto const reachOf = [&offers](CcAssignment const& a)
        {
            for (CcOffer const& o : offers)
                if (o.caster == a.caster && o.unit == a.unit && o.kind == a.kind)
                    return o.inRange;
            return true;
        };
        for (size_t i = 0; i < primaries; ++i)
            for (size_t j = primaries; j < plan.orders.size(); ++j)
                if (plan.orders[j].unit == plan.orders[i].unit && !reachOf(plan.orders[i]) && reachOf(plan.orders[j]))
                {
                    std::swap(plan.orders[i].caster, plan.orders[j].caster);
                    std::swap(plan.orders[i].kind, plan.orders[j].kind);
                    break;
                }
        if (primaries)
            plan.why = CcPlanWhy::Planned;
        return plan;
    }

    // ---------------------------------------------------------------------------------------
    // What a member can hold, decided from what it has and not from where it stands
    // ---------------------------------------------------------------------------------------
    // An offer is the member's ability to hold a unit with a kind: the spell is known, it is off cooldown, the mana is there,
    // the unit is of a creature type the kind hits and is not immune to it. Where the member stands when the plan is made
    // does not count: a trailing caster is in range by the time the pull has taken effect, and when it is not, the hold step
    // gives the order up after kCcOutOfRangeGiveUpMs and the backup is called.
    // The reasons are in the order of how near the member came to an offer (a later one is nearer), so that a member that
    // made no offer is told by the reason of its nearest try (the refused list of cc_open_plan).
    enum class CcRefusal : uint8_t
    {
        None,
        Tank,        // a tank is not asked
        Busy,        // the member holds a unit already (an order of a plan that lives): one order per member
        LowMana,     // below the mana the plan asks of a member
        NoUnit,      // no unit of the pack may be held
        NoSpell,     // none of the kinds' spells is known
        Table,       // the threat table lets no kind of the member's work on any unit
        Type,        // the unit is of a creature type the spell does not hit
        Immune,      // the unit is immune to the spell
        Trap,        // the trap is off, or the unit is one the trap does not hold (a caster)
        Cooldown,
        Mana,        // not enough mana for the spell
    };

    inline char const* ToString(CcRefusal r)
    {
        switch (r)
        {
            case CcRefusal::None:    return "none";
            case CcRefusal::Tank:    return "tank";
            case CcRefusal::Busy:    return "busy";
            case CcRefusal::LowMana: return "low_mana";
            case CcRefusal::NoUnit:  return "no_unit";
            case CcRefusal::NoSpell: return "no_spell";
            case CcRefusal::Table:   return "table";
            case CcRefusal::Type:    return "type";
            case CcRefusal::Immune:  return "immune";
            case CcRefusal::Trap:    return "trap";
            case CcRefusal::Cooldown: return "cooldown";
            case CcRefusal::Mana:    return "mana";
        }
        return "none";
    }

    // The nearer of two refusals (None is the farthest).
    inline CcRefusal CcNearerRefusal(CcRefusal a, CcRefusal b) { return uint8_t(a) >= uint8_t(b) ? a : b; }

    struct CcOfferFacts
    {
        bool spellKnown = true;     // the member knows the spell of the kind (an active rank)
        bool tableAllows = true;    // the threat table lets the kind be used on the unit (ThreatKindAllowed)
        bool typeHit = true;        // the unit's creature type is one the kind hits (CcKindHitsType)
        bool immune = false;        // the unit is immune to the spell
        bool kindFits = true;       // the trap's own rules: it is on and the unit is not a caster (always true for another kind)
        bool onCooldown = false;
        bool manaEnough = true;
    };

    // None when the member can hold the unit with the kind, else the first thing that is against it.
    inline CcRefusal JudgeCcOffer(CcOfferFacts const& f)
    {
        if (!f.spellKnown)
            return CcRefusal::NoSpell;
        if (!f.tableAllows)
            return CcRefusal::Table;
        if (!f.typeHit)
            return CcRefusal::Type;
        if (f.immune)
            return CcRefusal::Immune;
        if (!f.kindFits)
            return CcRefusal::Trap;
        if (f.onCooldown)
            return CcRefusal::Cooldown;
        if (!f.manaEnough)
            return CcRefusal::Mana;
        return CcRefusal::None;
    }

    // ---------------------------------------------------------------------------------------
    // Crowd control in a fight (AiPlayerbot.DungeonLead.CcInFight)
    // ---------------------------------------------------------------------------------------
    // A fight that began with no pull plan (the tank's own attack, a walk up to a stand spot, a patrol) gets its crowd
    // control planned once the guard pass sees it: for the units that are not the party's kill targets and have not been hit.
    // The kinds, the holds and the markers are the pull plan's (PlanCcOrders); Sap and the trap are openings of a pull and
    // are not offered. A hold that the class AI placed is not touched (a unit that is held already is not a candidate).

    // A unit the party has hit: it has lost health. Such a unit is not held in a fight (its kill is under way).
    inline bool CcUnitHit(uint32_t health, uint32_t maxHealth) { return maxHealth && health < maxHealth; }

    struct CcInFightFacts
    {
        bool covered = false;      // CcInFight and CcOpen both cover the dungeon
        bool bossAmong = false;    // a unit of the fight is a boss of the dungeon
        bool tried = false;        // this fight was planned for already
        bool planExists = false;   // an order or a marker of the group lives, or a plan was made for this pull
        uint32_t units = 0;        // hostile units of the fight (the ones attacking the party, and those fighting around them)
        uint32_t fightAgeMs = 0;   // since the fight was first seen
    };

    enum class CcInFightVerdict : uint8_t
    {
        Plan,
        NotCovered,   // the setting is off for this dungeon
        Tried,        // the fight was planned for already
        TooLate,      // the window is over
        Boss,         // a boss fight is not planned here
        PlanExists,   // a pull plan (or live orders) covers the fight
        SmallPack,    // fewer than kCcOpenMinPack units: looked at again at the next pass while the window lasts
    };

    inline char const* ToString(CcInFightVerdict v)
    {
        switch (v)
        {
            case CcInFightVerdict::Plan:       return "plan";
            case CcInFightVerdict::NotCovered: return "not_covered";
            case CcInFightVerdict::Tried:      return "tried";
            case CcInFightVerdict::TooLate:    return "too_late";
            case CcInFightVerdict::Boss:       return "boss";
            case CcInFightVerdict::PlanExists: return "plan_exists";
            case CcInFightVerdict::SmallPack:  return "small_pack";
        }
        return "plan";
    }

    inline CcInFightVerdict DecideCcInFight(CcInFightFacts const& f)
    {
        if (!f.covered)
            return CcInFightVerdict::NotCovered;
        if (f.tried)
            return CcInFightVerdict::Tried;
        if (f.fightAgeMs > kCcInFightWindowMs)
            return CcInFightVerdict::TooLate;
        if (f.bossAmong)
            return CcInFightVerdict::Boss;
        if (f.planExists)
            return CcInFightVerdict::PlanExists;
        if (f.units < kCcOpenMinPack)
            return CcInFightVerdict::SmallPack;
        return CcInFightVerdict::Plan;
    }

    // The fight is still waiting for its crowd control plan: the plan will be made (or the fight is too small yet) and nothing else
    // may mark a crowd control unit meanwhile. The target plan's single moon (a unit it picks before the in-fight plan exists)
    // would count as a used marker and as a held unit in that plan, and the class AI would act on it besides. Over when the
    // plan was made, the window has run out, a boss is among the units, or a pull plan covers the fight: the moon may follow.
    inline bool CcInFightPending(CcInFightFacts const& f)
    {
        CcInFightVerdict const v = DecideCcInFight(f);
        return v == CcInFightVerdict::Plan || v == CcInFightVerdict::SmallPack;
    }

    // A pull plan made at `planMs` is the plan of the fight that began at `fightStartMs` when it was made no earlier than
    // kCcInFightPlanLookbackMs before it (or after it began). `planMs` 0 = no plan was made. Times are the server's ms clock.
    inline bool CcPlanCoversFight(uint32_t planMs, uint32_t fightStartMs)
    {
        return planMs && int32_t(fightStartMs - planMs) <= int32_t(kCcInFightPlanLookbackMs);
    }

    // ---------------------------------------------------------------------------------------
    // Crowd control for the units that join a fight (AiPlayerbot.DungeonLead.CcExtras)
    // ---------------------------------------------------------------------------------------
    // The units of a pack that is pulled are held by the pull's plan, where one is made. A unit that runs into a fight that is on
    // (a pack next to it that aggroes, a patrol, a unit that is called) has no hold, and with a few of them the party is soon
    // beaten. The extra pack tracker (DungeonExtraPack) tells the units of the pulled pack, however staggered they begin to
    // attack, from the units that joined it. The guard pass looks at the units that attack the party, were judged to be joiners
    // and have not been looked at before: one that the party has not hit, that is no boss and no summoned unit, may be held, and
    // one plan is made for them with the kinds, holds, markers and backups of a pull's - for the members that hold nothing
    // yet. It is made in any dungeon, whatever CcOpen and CcHold cover. A summoned unit
    // (a creature of the fight's own making) is gone before a hold can matter, and what the member's spell cannot touch is
    // never offered: a unit's creature type and its immunities come from the core's creature data (the spell checks of a
    // plan), not from a list of names.
    struct CcExtraFacts
    {
        bool alive = true;
        bool inCombat = true;
        bool summoned = false;     // a summon of another creature (a temporary summon of a spell or a script)
        bool boss = false;
        bool hit = false;          // the party has hit it (CcUnitHit)
        bool seenBefore = false;   // it was looked at at an earlier pass
        bool ownPack = false;      // it belongs to the pulled pack (the tracker's verdict), or the tracker has no verdict on it
        bool pet = false;          // a pet, totem or trigger
    };

    inline bool CcExtraEligible(CcExtraFacts const& f)
    {
        return f.alive && f.inCombat && !f.summoned && !f.boss && !f.hit && !f.seenBefore && !f.pet && !f.ownPack;
    }

    struct CcExtrasFacts
    {
        bool covered = false;     // CcExtras is on (it needs neither CcOpen nor CcHold to cover the dungeon)
        bool bossAmong = false;   // a unit of the fight is a boss of the dungeon
        uint32_t units = 0;       // hostile units of the fight
        uint32_t extras = 0;      // eligible units that joined since the last pass
    };

    enum class CcExtrasVerdict : uint8_t
    {
        Plan,
        NotCovered,
        NoExtras,    // nothing eligible joined
        Boss,        // a boss fight is not planned here
        SmallFight,  // fewer than kCcOpenMinPack units: two are left to be killed
    };

    inline char const* ToString(CcExtrasVerdict v)
    {
        switch (v)
        {
            case CcExtrasVerdict::Plan:       return "plan";
            case CcExtrasVerdict::NotCovered: return "not_covered";
            case CcExtrasVerdict::NoExtras:   return "no_extras";
            case CcExtrasVerdict::Boss:       return "boss";
            case CcExtrasVerdict::SmallFight: return "small_fight";
        }
        return "plan";
    }

    inline CcExtrasVerdict DecideCcExtras(CcExtrasFacts const& f)
    {
        if (!f.covered)
            return CcExtrasVerdict::NotCovered;
        if (f.extras == 0)
            return CcExtrasVerdict::NoExtras;
        if (f.bossAmong)
            return CcExtrasVerdict::Boss;
        if (f.units < kCcOpenMinPack)
            return CcExtrasVerdict::SmallFight;
        return CcExtrasVerdict::Plan;
    }

    // The kind of the module that a crowd control spell the class AI casts on a "cc" target (the moon's spells) stands for, by the
    // spell's name; kCcKinds for a spell that works on every creature type. Used to keep a spell off a unit whose type its kind
    // does not hit.
    inline uint32_t CcKindOfSpellName(std::string_view name)
    {
        if (name == "polymorph")
            return uint32_t(CcKind::Polymorph);
        if (name == "banish")
            return uint32_t(CcKind::Banish);
        if (name == "hibernate")
            return uint32_t(CcKind::Hibernate);
        return kCcKinds;
    }

    // The pack of a pull: the units its row names and the ones around the target (the target's chain, as the leader's own
    // pull takes them), each once, the row's first. Pull plans count this pack, not the row's sighting alone.
    inline std::vector<uint64_t> CcMergePack(std::vector<uint64_t> const& row, std::vector<uint64_t> const& chain)
    {
        std::vector<uint64_t> out;
        for (std::vector<uint64_t> const* part : {&row, &chain})
            for (uint64_t g : *part)
                if (std::find(out.begin(), out.end(), g) == out.end())
                    out.push_back(g);
        return out;
    }

    // The units a pack row's holds cover (the leader's wait for the pull and the party's for the tank): the whole pack, not
    // the units the row names alone - an attack on a neighbour in the pack is the pull as well. Looked up while the pull is
    // prepared; after the order the pack is in combat and the look would miss it, so the last one counts until the fight.
    inline bool HoldPackLooksUp(PullState s)
    {
        return s == PullState::Approaching || s == PullState::WaitingParty || s == PullState::WaitingPatrol || s == PullState::Marking;
    }
    inline bool HoldPackKept(PullState s) { return s == PullState::Initiating || s == PullState::Establishing; }

    // The tank's pull has taken effect when a living unit of the order's pack is in combat with the leader (the core's
    // combat references: the unit was pulled by, or fights, the leader - wherever it goes after that, to the healer too).
    // The leader being in combat is not enough: a patrol that came upon the tank is a fight of its own, and the pack that
    // nobody has pulled must not get its hold. Once the pull has been seen it stays taken while the order's unit fights:
    // the pack that died around a held unit, and a patrol on the tank, leave nothing to wait for. A unit that went home
    // (evade, reset) does not fight, and its hold waits for the next pull.
    struct CcPackUnitFacts
    {
        bool alive = false;
        bool inCombatWithLeader = false;
    };

    inline bool CcPullTaken(std::vector<CcPackUnitFacts> const& pack, bool pullSeen = false, bool targetInCombat = false)
    {
        if (pullSeen && targetInCombat)
            return true;
        for (CcPackUnitFacts const& u : pack)
            if (u.alive && u.inCombatWithLeader)
                return true;
        return false;
    }

    // What a caster's tick does with its order.
    struct CcStepFacts
    {
        bool targetAlive = false;
        bool othersGone = false;      // no enemy but held ones has been left for kCcOthersGoneMs
        bool targetOnly = false;      // the order's unit is the last enemy of a fight that is on (nothing else is left, held or not)
        bool auraOn = false;          // a hold of the caster's is on the unit
        bool wasLanded = false;
        bool casting = false;         // the caster is casting something now
        bool inRange = true;
        bool canCast = true;          // CanCastSpell for the order's spell and unit
        bool partyFighting = false;   // the leader is in combat
        bool pullTaken = false;       // the tank's pull has taken effect: a unit of the order's pack is in combat with the leader, or it was and the unit still fights (CcPullTaken)
        bool opening = false;         // Sap or the trap: the planned opening of a pull, cast before it
        bool everCast = false;
        bool healFirst = false;       // the caster is the only healer and a member needs a heal
        bool standby = false;         // a backup that has not been called
        bool called = false;          // ... and is called now
        bool heldByOther = false;     // someone else's hold is on the unit already
        bool dotsTicking = false;     // a damage over time of the party's is on the unit (a hold would break at its next tick)
        uint32_t msSinceIssue = 0;    // since the order was given, called, or since the hold last broke
        uint32_t msSinceCast = 0;
        uint32_t tries = 0;           // casts since then
        uint32_t reapplies = 0;       // renewals of a hold that broke
        uint32_t msBlocked = kCcBlockedUnset;           // how long the free caster has been out of reach or unable to cast (kCcBlockedUnset: msSinceIssue counts)
        uint32_t giveUpMs = kCcOutOfRangeGiveUpMs;      // ... and how long that may last
        uint32_t orderMaxMs = kCcOrderMaxMs;            // an order that landed nothing this long after it was given ends
        uint32_t holdWaitMs = 0;      // the hold comes from elsewhere (a trap's freeze) once the cast is out: no second cast, wait this long for it (0 = a cast order)
    };

    enum class CcStep : uint8_t
    {
        Wait,
        Cast,
        Landed,        // the hold is on, for the first time since the order or the last loss
        Held,          // still on
        Lost,          // it was on and is gone: renew it
        Call,          // a backup is called
        EndTargetDead,
        EndKilledLast, // only held units are left: the party kills them now
        EndTimeout,    // nothing landed in kCcOrderMaxMs
        EndNoLanding,  // kCcCastTries casts and no hold
        EndOutOfRange,
        EndCannotCast,
        EndLostFinal,  // broke kCcReapplyMax + 1 times
        EndFightOver,  // it broke and the party is not fighting
        EndHeldByOther,// somebody else holds the unit (a backup is not needed)
    };

    inline char const* ToString(CcStep s)
    {
        switch (s)
        {
            case CcStep::Wait:           return "wait";
            case CcStep::Cast:           return "cast";
            case CcStep::Landed:         return "landed";
            case CcStep::Held:           return "held";
            case CcStep::Lost:           return "lost";
            case CcStep::Call:           return "call";
            case CcStep::EndTargetDead:  return "target_dead";
            case CcStep::EndKilledLast:  return "killed_last";
            case CcStep::EndTimeout:     return "timeout";
            case CcStep::EndNoLanding:   return "no_landing";
            case CcStep::EndOutOfRange:  return "out_of_range";
            case CcStep::EndCannotCast:  return "cannot_cast";
            case CcStep::EndLostFinal:   return "lost_final";
            case CcStep::EndFightOver:   return "fight_over";
            case CcStep::EndHeldByOther: return "held_by_other";
        }
        return "wait";
    }

    inline bool CcStepEnds(CcStep s) { return s >= CcStep::EndTargetDead; }

    // How far from the unit a caster that has to come into reach stands: inside the spell's range by a margin, and no farther
    // than it stands now; without sight closer still (round the corner), never nearer than kCcApproachMinYd.
    inline float CcApproachStandOffYd(float distYd, float rangeYd, bool inSight)
    {
        float off = std::min(distYd, rangeYd - kCcApproachMarginYd);
        if (!inSight)
            off -= 6.0f;
        return std::max(off, kCcApproachMinYd);
    }

    // A caster walks into reach when it is free (not casting, not healing first) and the unit is out of range or out of sight.
    inline bool CcApproachWanted(bool free, bool inRange, bool inSight)
    {
        return free && (!inRange || !inSight);
    }

    inline CcStep DecideCcStep(CcStepFacts const& f)
    {
        if (!f.targetAlive)
            return CcStep::EndTargetDead;
        if (f.othersGone || f.targetOnly)
            return CcStep::EndKilledLast;
        if (f.standby)
        {
            if (!f.called)
                return CcStep::Wait;
            if (f.heldByOther)
                return CcStep::EndHeldByOther;
            return CcStep::Call;
        }
        if (f.auraOn)
            return f.wasLanded ? CcStep::Held : CcStep::Landed;
        if (f.wasLanded)
        {
            if (!f.partyFighting)
                return CcStep::EndFightOver;
            return f.reapplies >= kCcReapplyMax ? CcStep::EndLostFinal : CcStep::Lost;
        }
        // A hold goes out after the tank's pull has taken effect (a pack that is fighting already cannot be pulled, a
        // linked pack that is hit by a hold runs to the caster, and a pull that never comes must not leave the caster
        // pulling alone): the wait is not counted in the order's time. Only the opening of a pull is cast before it.
        if (!f.pullTaken && !f.opening)
            return CcStep::Wait;
        // the shot of a trap order is out: the unit runs to the trap, and the shot is on its cooldown - no second cast, only the
        // wait for the freeze, bounded
        if (f.holdWaitMs && f.everCast)
            return f.msSinceCast >= f.holdWaitMs ? CcStep::EndNoLanding : CcStep::Wait;
        if (f.msSinceIssue >= f.orderMaxMs)
            return CcStep::EndTimeout;
        if (f.casting || f.healFirst)
            return CcStep::Wait;
        if (f.everCast && f.msSinceCast < kCcCastGapMs)
            return CcStep::Wait;
        if (f.tries >= kCcCastTries)
            return CcStep::EndNoLanding;
        uint32_t const blocked = f.msBlocked == kCcBlockedUnset ? f.msSinceIssue : f.msBlocked;
        if (!f.inRange)
            return blocked >= f.giveUpMs ? CcStep::EndOutOfRange : CcStep::Wait;
        if (!f.canCast)
            return blocked >= f.giveUpMs ? CcStep::EndCannotCast : CcStep::Wait;
        // a renewal waits for the damage over time that broke the hold to run out: the order's time bounds the wait
        if (f.dotsTicking && f.reapplies > 0)
            return CcStep::Wait;
        return CcStep::Cast;
    }

    // A backup is called when the first order has ended without ever landing, its caster is gone, or (a real
    // player's marker) the delay is over and nobody holds the unit.
    inline bool CcBackupCalled(bool primaryEnded, bool primaryEverLanded, bool primaryCasterGone, bool playerSlot,
                               uint32_t msSincePull, uint32_t playerDelayMs, bool unitHeldByAnyone)
    {
        if (playerSlot)
            return msSincePull >= playerDelayMs && !unitHeldByAnyone;
        return primaryCasterGone || (primaryEnded && !primaryEverLanded);
    }

    // Why a hold broke, from what the telemetry can see: the unit lost health while it was held (damage), it
    // ran out (the hold's own duration), or neither (a resist, a dispel, a stun that replaced it).
    inline char const* ClassifyCcLoss(uint32_t msHeld, uint32_t nominalMs, bool healthDropped)
    {
        if (healthDropped)
            return "damage";
        if (nominalMs && msHeld + 1500 >= nominalMs)
            return "expired";
        return "unknown";
    }

    // Who broke a hold, from what the core shows (DungeonHoldBreak). A hold that breaks by damage is removed inside the
    // damage's own call, in the same thread, right after the hook that names its attacker: the damage of the same victim
    // a moment before is the break when the aura is removed by the core's default removal, is one that damage breaks,
    // and no other hit of the victim came in between. Anything else (an expiry, a dispel, a hold replaced) has no
    // attacker to name.
    constexpr uint32_t kHoldBreakDamageMs = 2;   // the longest between the damage's hook and the aura's removal
    constexpr uint32_t kHoldBreakSpellMs = 5;    // the longest between a spell's damage calculation and the damage
    inline bool HoldBrokenByDamage(bool removedByDefault, bool breaksOnDamage, bool hitIsOfVictim, uint32_t hitAgeMs)
    {
        return removedByDefault && breaksOnDamage && hitIsOfVictim && hitAgeMs <= kHoldBreakDamageMs;
    }
    // The spell of a damage is the one whose damage was calculated for the same attacker and victim a moment before.
    inline bool HitSpellKnown(bool sameVictim, bool sameAttacker, uint32_t ageMs)
    {
        return sameVictim && sameAttacker && ageMs <= kHoldBreakSpellMs;
    }

    // Whether a marker takes its icon now: the icon is free, its holder is dead, the unit holds it already, or the holder
    // is one of our own kill marks (a hold outranks the third kill target). Another party's mark is never taken.
    inline bool CcMarkerMayTake(bool holderAlive, bool holderIsTarget, bool holderIsOurKillMark)
    {
        return !holderAlive || holderIsTarget || holderIsOurKillMark;
    }

    // The marker of a held unit is only there while an order for it lives: no marker waits for a hold that
    // never comes (a party without that class has no order, so no marker).
    inline bool CcMarkerStays(uint32_t liveOrdersForUnit, bool unitAlive) { return liveOrdersForUnit > 0 && unitAlive; }

    // The raid icons: a unit has one icon only, so an icon put on a unit takes its other one away (the core clears
    // them). The skull of the plan goes to the plan's primary whatever icon the unit carries - a player's star on the
    // pull target or a boss, the moon of a hold on the last enemy left; the cross never goes to a unit that a crowd
    // control order or marker is for (the marker would be taken away). `ordered` is empty while the crowd control
    // plan is off. Neither does the cross or the square go to a unit that carries an icon of somebody else's (a
    // player's own marker on it, `wantHasOtherIcon`: not one of ours, which the move simply takes along); the skull is
    // never refused.
    inline bool MarkRefused(bool primaryIcon, bool wantOrdered, bool wantHasOtherIcon = false)
    {
        return !primaryIcon && (wantOrdered || wantHasOtherIcon);
    }

    // A real player's marker (the player is asked to hold the unit) stays while the unit lives, the fight is on or the
    // plan is young, and somebody holds the unit, a backup's order for it lives, or it is young - and not when only
    // held units are left (the unit is killed now).
    inline bool CcPlayerMarkerStays(bool unitAlive, uint32_t ageMs, bool fightOn, bool backupOrderLive, bool held, bool onlyHeldLeft)
    {
        return unitAlive && !onlyHeldLeft && ageMs < kCcOrderLifeMs && (fightOn || ageMs < 15000) &&
               (backupOrderLive || ageMs < kCcOrderMaxMs || held);
    }

    // Whether an area spell or ability is made: not with a held unit inside its area. `nearestHeldToCaster` is the
    // nearest held unit's distance to the caster (for an ability around the caster), `nearestHeldToTarget` its
    // distance to the spell's target (an area around the target); either closer than kCcAoeVetoYd vetoes.
    inline bool CcAoeVetoed(float nearestHeldToCaster, float nearestHeldToTarget)
    {
        return nearestHeldToCaster <= kCcAoeVetoYd || nearestHeldToTarget <= kCcAoeVetoYd;
    }

    // The party keeps away from a held unit while other enemies are left.
    inline bool CcExcludesHeld(uint32_t msSinceOthersSeen) { return msSinceOthersSeen < kCcOthersGoneMs; }

    // Which units are kept away from: one that really has a hold of the party's on it, or one a hold is being cast at
    // (kCcCastWindowMs from the cast) - never a free unit that is only ordered to be held, and never a unit that is
    // attacking a member that is no tank (the tank must be able to take it; CcVictimFreesUnit).
    constexpr uint32_t kCcCastWindowMs = 2000;

    inline bool CcCastUnderway(bool everCast, bool landed, uint32_t msSinceCast)
    {
        return everCast && !landed && msSinceCast < kCcCastWindowMs;
    }

    // A unit that beats a member other than a tank is loose: the tank must be able to take it. One that beats the tank is
    // where the pull put it - every unit of a pulled pack does, and the window would never apply.
    inline bool CcVictimFreesUnit(bool victimIsMember, bool victimIsTank) { return victimIsMember && !victimIsTank; }

    inline bool CcUnitKeptAwayFrom(bool holdAura, bool castUnderway, bool attacksMember)
    {
        return holdAura || (castUnderway && !attacksMember);
    }

    // The tank's area abilities are its hold on a loose pack. A veto of them is bounded: when an enemy that is not held
    // is beating another member and the tank has been vetoed for kCcTankVetoMaxMs without a break, the veto is lifted for
    // kCcTankVetoLiftMs (the held unit may break; the pack is the tank's to hold first).
    constexpr uint32_t kCcTankVetoMaxMs = 4000;
    constexpr uint32_t kCcTankVetoLiftMs = 3000;
    constexpr uint32_t kCcVetoStreakGapMs = 1500;

    inline bool CcVetoLifted(bool tank, bool freeEnemyOnMember, uint32_t msVetoStreak)
    {
        return tank && freeEnemyOnMember && msVetoStreak >= kCcTankVetoMaxMs;
    }

    // ---------------------------------------------------------------------------------------
    // Interrupts
    // ---------------------------------------------------------------------------------------
    // With AiPlayerbot.DungeonLead.Interrupts the module assigns the interrupts of the party: mod-playerbots' own
    // interrupt triggers act for a bot whose current target is the casting unit, whenever it casts, so a caster away
    // from the tank's target is interrupted by nobody and a trivial cast uses the cooldown a dangerous one needs. The
    // module judges every cast of an enemy that fights the party (never one that is not fighting, never one of a unit
    // that is held), names one member that interrupts it and a second as backup, and keeps the class AI's own
    // interrupt actions from acting while the module's members can.
    //  - how dangerous a cast is: a heal of the enemy, a hold of a party member, a big hit or an effect nothing is
    //    known about (the one small function InterruptDanger, fed effect by effect by AddIntEffect; to be replaced
    //    by the generated threat table); a minor cast is interrupted only when a second member is ready as well, so
    //    that one interrupt stays for a dangerous cast;
    //  - who: a member that has an interrupt ready (the spell is known, off cooldown, paid for, in range by the
    //    core's own check, the member is not busy, not controlled and not the only healer with a member to heal) and
    //    can stop this very cast: an interrupt effect only stops a cast that may be interrupted, a silence stops any
    //    cast a silence stops, a stun stops every cast; a melee member never leaves the tank's target for a kick; a
    //    caster away from the tank's target is given to a ranged member first; the member that has not used its
    //    interrupt for the longest goes first (a rotation that keeps the cooldowns apart, and a long cooldown is kept
    //    for a dangerous cast); the leading tank last (its kick costs a global cooldown and rage, and it holds the
    //    threat): it is named only when no other member can act; a stun only for a dangerous cast and when no
    //    interrupt is ready;
    //  - the assignment is made again with every look until somebody has cast (a member that was busy or on cooldown
    //    at first sight is a candidate as soon as it is ready; a name that cannot act is replaced at once);
    //  - the backup casts when the first has cast and the unit is still casting, or when the first cannot cast;
    //  - the class AI's own interrupt actions are kept off only while the module has an order out for the cast (a
    //    named member can act); a cast the module leaves alone (a minor one with no second interrupt ready, one nobody
    //    can stop) is the class AI's to answer;
    //  - one cast is one record: a cast is the same cast when its spell and the time it is due to end (the look's time
    //    plus the time left) are the same, however long it was not looked at.
    constexpr uint32_t kIntMinRemainingMs = 350;     // a cast with less left is left alone
    constexpr uint32_t kIntInstantMinRemainingMs = 120;  // ... but a cast that must be stopped, by a member that needs no move or turn and has an instant spell
    constexpr uint32_t kIntBackupAfterMs = 500;      // the backup tries this long after the first (or the assignment)
    constexpr uint32_t kIntLateMs = 500;             // a named member that has not cast this long after it could is passed over
    constexpr uint32_t kIntLateMustStopMs = 250;     // ... for a cast that must be stopped (IntMustStop): a 0.5 s cast is over by kIntLateMs
    constexpr uint32_t kIntLateMustStopTickMs = 1000; // ... with no tick seen since it was named
    constexpr uint32_t kIntNamedGraceMs = 150;       // the backup casts when the first member, named for a cast that must be stopped, has not cast this long
    constexpr uint32_t kIntRecordGapMs = 700;        // a record whose unit has not been seen casting this long after its cast was due to end is over
    constexpr uint32_t kIntSpareReady = 2;           // interrupts ready for a minor cast to be interrupted
    constexpr uint32_t kIntBigDamagePct = 30;        // a hit of this % of a member's health is a big hit
    constexpr uint32_t kIntRejudgeMs = 100;          // a cast nobody has answered is judged again this often
    constexpr uint32_t kIntCastJitterMs = 300;       // a later look at the same cast may show this much more time left
    constexpr uint32_t kIntEndedEarlyMs = 250;       // a cast that ended with more than this left was stopped
    constexpr uint32_t kIntLongCooldownMs = 30000;   // an interrupt with a longer cooldown is kept for a dangerous cast
    constexpr uint32_t kIntPctUnknown = 0xFFFFFFFFu; // the size of a hit nothing is known about
    constexpr uint32_t kIntSafeHealPct = 70;         // a heal on a member below this % of health is never cancelled for an interrupt
    constexpr uint32_t kIntSlowStepSlackMs = 250;    // what a member that needs two ticks (cancel or stance change, then the interrupt) needs beyond them
    constexpr uint32_t kIntChargeFlightMs = 1000;    // a charge's flight: the backup waits this much longer after the first member's charge
    constexpr uint32_t kIntOwnCastGcdMs = 1500;      // the global cooldown a cast started this recently still holds (cancelling it gives it back)

    enum class IntKind : uint8_t { Interrupt, Stun };
    enum class IntDanger : uint8_t { Minor = 1, Damage = 2, Dangerous = 3 };

    // How a spell stops a cast: an interrupt effect (kick, pummel, counterspell, wind shear, mind freeze, spell lock),
    // a silence aura (silence, strangulate, silencing shot) or a stun (hammer of justice, kidney shot, bash,
    // concussion blow).
    enum class IntMethod : uint8_t { None, Effect, Silence, Stun };

    inline IntKind IntKindOf(IntMethod m) { return m == IntMethod::Stun ? IntKind::Stun : IntKind::Interrupt; }

    // What stops the cast a unit makes (core: Spell::EffectInterruptCast and AuraEffect::HandleAuraModSilence stop only
    // a cast whose prevention type is silence, an interrupt effect only one that has the interrupt flag as well; a
    // stun stops every cast).
    struct IntCastFacts
    {
        bool silenceType = false;      // the cast's prevention type is silence
        bool interruptFlag = false;    // the cast has the interrupt flag (the cast's, or the channel's)
    };

    inline bool CastStoppable(IntMethod m, IntCastFacts const& c)
    {
        switch (m)
        {
            case IntMethod::Effect:  return c.silenceType && c.interruptFlag;
            case IntMethod::Silence: return c.silenceType;
            case IntMethod::Stun:    return true;
            default:                 return false;
        }
    }

    // Whether a member's interrupt or silence could stop this cast at all; false when only a stun can (the cast has no
    // interrupt flag, or is not of the silence prevention type).
    inline bool CastKickable(IntCastFacts const& c)
    {
        return CastStoppable(IntMethod::Effect, c) || CastStoppable(IntMethod::Silence, c);
    }

    // Why a member that is in the party and on the unit's map cannot answer a cast now (the first check that fails, in
    // this order; the telemetry's short reason). A member with several spells is given the reason of the spell that got
    // the farthest (IntRefusalCloser).
    enum class IntRefusal : uint8_t
    {
        None,          // it can act
        NoSpell,       // no spell of its that stops this cast (the class has none, it is not known, the cast is not one it stops)
        Dead,          // the member or its pet is dead
        Cc,            // the member (or its pet) is held, stunned, silenced, feared: it cannot act
        HealerBusy,    // the only healer while a member needs a heal
        Casting,       // busy with a cast of its own (an Auto Shot or a wand does not count)
        Immune,        // the unit is immune to the spell or to its stopping effect
        NoPower,       // the spell is not paid for (mana, rage, energy, runic power)
        Cooldown,      // the spell is on its cooldown
        Gcd,           // the global cooldown runs
        OutOfRange,    // out of the spell's range
        NoLos,         // no line of sight
        Other,         // the core's check fails for another reason
    };

    inline char const* ToString(IntRefusal r)
    {
        switch (r)
        {
            case IntRefusal::None:       return "none";
            case IntRefusal::NoSpell:    return "no_spell";
            case IntRefusal::Dead:       return "dead";
            case IntRefusal::Cc:         return "cc";
            case IntRefusal::HealerBusy: return "healer_busy";
            case IntRefusal::Casting:    return "casting";
            case IntRefusal::Immune:     return "immune";
            case IntRefusal::NoPower:    return "no_power";
            case IntRefusal::Cooldown:   return "cooldown";
            case IntRefusal::Gcd:        return "gcd";
            case IntRefusal::OutOfRange: return "out_of_range";
            case IntRefusal::NoLos:      return "no_los";
            case IntRefusal::Other:      return "other";
        }
        return "other";
    }

    // Of two refusals the one that is nearer to acting (the order of the checks: the later one failed, so more passed).
    inline IntRefusal IntRefusalCloser(IntRefusal a, IntRefusal b)
    {
        return uint8_t(a) >= uint8_t(b) ? a : b;
    }

    struct IntSpellFacts
    {
        bool heal = false;          // the unit heals itself or another enemy (also a drain that heals)
        bool holdsParty = false;    // a stun, fear, sleep, polymorph, charm, root or silence on a member
        bool damage = false;
        uint32_t damagePctOfHealth = 0;  // the hit as % of the party's median member health
        bool area = false;
        bool unknown = false;       // an effect nothing is known about: counts as damage
    };

    // The numbers of the core's SPELL_EFFECT_* and SPELL_AURA_* that matter here.
    constexpr uint32_t kFxSchoolDamage = 2, kFxApplyAura = 6, kFxHealthLeech = 9, kFxHeal = 10, kFxPersistentAreaAura = 27,
                       kFxApplyAreaAuraParty = 35, kFxApplyAreaAuraRaid = 65, kFxHealMaxHealth = 67, kFxHealMechanical = 75,
                       kFxApplyAreaAuraPet = 119, kFxApplyAreaAuraFriend = 128, kFxApplyAreaAuraEnemy = 129,
                       kFxHealPct = 136, kFxApplyAreaAuraOwner = 143;
    constexpr uint32_t kAuraModPossess = 2, kAuraPeriodicDamage = 3, kAuraModConfuse = 5, kAuraModCharm = 6, kAuraModFear = 7,
                       kAuraPeriodicHeal = 8, kAuraModStun = 12, kAuraModPacify = 25, kAuraModRoot = 26, kAuraModSilence = 27,
                       kAuraModDecreaseSpeed = 33, kAuraPeriodicLeech = 53, kAuraModPacifySilence = 60, kAuraSchoolAbsorb = 69,
                       kAuraPeriodicDamagePercent = 89;

    // One effect of the cast: `damagePct` is the hit (or all ticks of the periodic damage) as % of the median member's
    // health, kIntPctUnknown when it cannot be told. Only what is known to be harmless is left out: trigger spells,
    // missiles, dummies, script effects, ground areas, summons, enrages and every other effect are unknown, and
    // unknown counts as damage.
    inline void AddIntEffect(IntSpellFacts& f, uint32_t effect, uint32_t aura, bool positive, uint32_t damagePct)
    {
        auto const damage = [&](uint32_t pct)
        {
            if (pct == kIntPctUnknown)
                f.unknown = true;
            else
            {
                f.damage = true;
                f.damagePctOfHealth = std::max(f.damagePctOfHealth, pct);
            }
        };
        switch (effect)
        {
            case 0:
                return;
            case kFxSchoolDamage:
                damage(damagePct);
                return;
            case kFxHealthLeech:
                f.heal = true;
                damage(damagePct);
                return;
            case kFxHeal:
            case kFxHealMaxHealth:
            case kFxHealMechanical:
            case kFxHealPct:
                f.heal = true;
                return;
            case kFxApplyAura:
            case kFxApplyAreaAuraParty:
            case kFxApplyAreaAuraRaid:
            case kFxApplyAreaAuraPet:
            case kFxApplyAreaAuraFriend:
            case kFxApplyAreaAuraEnemy:
            case kFxApplyAreaAuraOwner:
                switch (aura)
                {
                    case kAuraPeriodicDamage:
                    case kAuraPeriodicDamagePercent:
                        damage(damagePct);
                        return;
                    case kAuraPeriodicLeech:
                        f.heal = true;
                        damage(damagePct);
                        return;
                    case kAuraPeriodicHeal:
                    case kAuraSchoolAbsorb:
                        if (positive)
                            f.heal = true;
                        else
                            f.unknown = true;
                        return;
                    case kAuraModStun:
                    case kAuraModFear:
                    case kAuraModConfuse:
                    case kAuraModCharm:
                    case kAuraModPossess:
                    case kAuraModSilence:
                    case kAuraModPacifySilence:
                    case kAuraModPacify:
                    case kAuraModRoot:
                        if (positive)
                            f.unknown = true;
                        else
                            f.holdsParty = true;
                        return;
                    case kAuraModDecreaseSpeed:
                        if (positive)
                            f.unknown = true;
                        return;  // a slow is the one harmless debuff
                    default:
                        f.unknown = true;
                        return;
                }
            case kFxPersistentAreaAura:
                f.area = true;
                f.unknown = true;
                return;
            default:
                f.unknown = true;
                return;
        }
    }

    // The one judgement of how dangerous a cast is.
    inline IntDanger InterruptDanger(IntSpellFacts const& f)
    {
        if (f.heal || f.holdsParty)
            return IntDanger::Dangerous;
        if (f.unknown || (f.damage && (f.damagePctOfHealth >= kIntBigDamagePct || f.area)))
            return IntDanger::Damage;
        return IntDanger::Minor;
    }

    // The table's judgement of a cast: the unit's row lists the spell with letters (H heals others, C crowd control
    // on the party, S silence and M mana burn are dangerous; D a big hit, A an area, K a knockback and N a summon are
    // damage), or the spell is one the override facts of the unit or of its boss plan name for an interrupt
    // (dangerous). False when the table says nothing about the spell, also when its letters hold none of these (a
    // spell listed as interruptible or as a self heal only): the runtime judgement (InterruptDanger) decides then.
    inline bool ThreatLettersDanger(std::string const& letters, IntDanger& out)
    {
        auto const has = [&](char c) { return letters.find(c) != std::string::npos; };
        if (has('H') || has('C') || has('S') || has('M'))
            out = IntDanger::Dangerous;
        else if (has('D') || has('A') || has('K') || has('N'))
            out = IntDanger::Damage;
        else
            return false;
        return true;
    }

    // The danger of a cast when the table has a verdict on it: never lower than the runtime judgement of the spell's
    // effects. `fromTable` tells whether the table's verdict is the one that decided (it is at least as high).
    inline IntDanger CombineDanger(bool tableKnown, IntDanger table, IntDanger runtime, bool& fromTable)
    {
        fromTable = tableKnown && uint8_t(table) >= uint8_t(runtime);
        return tableKnown && uint8_t(table) > uint8_t(runtime) ? table : runtime;
    }

    inline bool ThreatSpellDanger(DungeonThreat::Row const* row, DungeonThreat::Plan const* bossPlan, uint32_t spellId,
                                  IntDanger& out)
    {
        if (bossPlan && std::find(bossPlan->interrupt.begin(), bossPlan->interrupt.end(), spellId) != bossPlan->interrupt.end())
        {
            out = IntDanger::Dangerous;
            return true;
        }
        if (!row)
            return false;
        if (std::find(row->interrupt.begin(), row->interrupt.end(), spellId) != row->interrupt.end())
        {
            out = IntDanger::Dangerous;
            return true;
        }
        std::string letters;
        return DungeonThreat::SpellLetters(*row, spellId, letters) && ThreatLettersDanger(letters, out);
    }

    // An enemy that heals other enemies, by its row: while one fights the party, a minor cast does not use a second
    // interrupt (it stays for the healer's heal).
    inline bool ThreatIsHealer(DungeonThreat::Row const& row)
    {
        return row.prio == DungeonThreat::Prio::Healer || DungeonThreat::HasFlag(row, DungeonThreat::HealsOthers);
    }

    // A cast is kept as a record when an interrupt or a silence stops it, or a stun may be used for it.
    inline bool CastWorthJudging(IntCastFacts const& c, IntDanger danger)
    {
        return CastKickable(c) || danger == IntDanger::Dangerous;
    }

    // ---------------------------------------------------------------------------------------
    // The must-kick list (AiPlayerbot.DungeonLead.KickList)
    // ---------------------------------------------------------------------------------------
    // With the list on, the interrupts are spent on the casts that matter and on no others: one spell per unit as a rule (a
    // heal of others, a hold of the party or a mana burn, a big area or single hit, a summon). A unit's list is its row's
    // `kick` (the table column; `none` = nothing of the unit is ordered) and, for a boss, the interrupt list of its plan.
    // A cast on the list is a must-stop: it is answered like a dangerous cast whatever the runtime judgement says (the
    // shorter minimum time, the cast a member cancels for it, the stun as the fallback). A unit that has a list gets no
    // order for any other cast, and the class AI's own interrupts are left free for it.
    // A unit with no list (no row, or a row with no `kick` fact) is judged by the rule it had before, kept to the casts
    // that cannot do harm by being stopped: a dangerous cast (a heal, control of the party, silence, mana burn) that an
    // interrupt or a silence can stop (a stun-only cast is no order), with a cast time of at least kKickFallbackMinCastMs
    // (a half second cast is over before an answer lands), by a unit that is not weak.
    constexpr uint32_t kKickFallbackMinCastMs = 1000;

    inline bool KickListCovers(uint32_t mode, bool heroicMap) { return CcOpenCovers(mode, heroicMap); }

    enum class KickVerdict : uint8_t
    {
        Off,        // the list is off here: every cast is judged as before
        Listed,     // the spell is on the unit's list: ordered, a must-stop
        NotListed,  // the unit has a list and the spell is not on it: no order
        None,       // the unit is kick=none: no order
        Fallback,   // the unit has no list and the cast is a dangerous one a kick can answer: ordered
        Skipped,    // the unit has no list and the cast is none of those: no order
    };

    inline char const* ToString(KickVerdict v)
    {
        switch (v)
        {
            case KickVerdict::Off:       return "off";
            case KickVerdict::Listed:    return "listed";
            case KickVerdict::NotListed: return "not_listed";
            case KickVerdict::None:      return "none";
            case KickVerdict::Fallback:  return "fallback";
            case KickVerdict::Skipped:   return "skipped";
        }
        return "off";
    }

    struct KickFacts
    {
        bool covered = false;   // the setting covers the dungeon
        bool listed = false;    // the spell is on the unit's list (its row's kick, or its boss plan's interrupt list)
        bool kickNone = false;  // the unit's row says kick=none
        bool hasList = false;   // the unit has a list of its own: ids, none, or a boss plan list
        IntDanger danger = IntDanger::Minor;  // the judgement of the cast (the table's letters, the effects)
        bool kickable = false;  // an interrupt or a silence can stop the cast (CastKickable)
        uint32_t castMs = 0;    // the cast time (a channel: its duration)
        bool weak = false;      // the unit is weak (its row says so; never a boss)
    };

    // The list facts of a cast of a unit: its row (null: no row) and its boss plan (null: none).
    inline KickFacts KickFactsOf(DungeonThreat::Row const* row, DungeonThreat::Plan const* bossPlan, uint32_t spellId)
    {
        KickFacts f;
        bool const planListed = bossPlan && std::find(bossPlan->interrupt.begin(), bossPlan->interrupt.end(), spellId) != bossPlan->interrupt.end();
        f.hasList = bossPlan && !bossPlan->interrupt.empty();
        f.listed = planListed;
        if (row)
        {
            f.listed = f.listed || DungeonThreat::KickListed(*row, spellId);
            f.kickNone = row->kickNone;
            f.hasList = f.hasList || DungeonThreat::HasKickList(*row);
            f.weak = (row->weak || DungeonThreat::HasFlag(*row, DungeonThreat::Weak)) && !DungeonThreat::HasFlag(*row, DungeonThreat::Boss);
        }
        return f;
    }

    inline KickVerdict JudgeKick(KickFacts const& f)
    {
        if (!f.covered)
            return KickVerdict::Off;
        if (f.listed)
            return KickVerdict::Listed;
        if (f.kickNone)
            return KickVerdict::None;
        if (f.hasList)
            return KickVerdict::NotListed;
        return f.danger == IntDanger::Dangerous && f.kickable && f.castMs >= kKickFallbackMinCastMs && !f.weak ? KickVerdict::Fallback
                                                                                                             : KickVerdict::Skipped;
    }

    // Whether an order is made for the cast, and the danger it is made with (a listed cast is a must-stop).
    inline bool KickOrders(KickVerdict v) { return v == KickVerdict::Off || v == KickVerdict::Listed || v == KickVerdict::Fallback; }
    inline IntDanger KickDanger(KickVerdict v, IntDanger judged) { return v == KickVerdict::Listed ? IntDanger::Dangerous : judged; }

    // When a cast is due to end, as far as a look can tell: the look's time plus the time left. It is the same value at
    // every look of the same cast (the time left goes down by the time that passes), so it names the cast whatever the
    // gaps between the looks, and it needs no total time (a channel's is scaled by haste). Times are the server's
    // millisecond clock and may wrap.
    inline uint32_t CastEndMs(uint32_t nowMs, uint32_t remainingMs) { return nowMs + remainingMs; }

    inline uint32_t ClockDiffMs(uint32_t a, uint32_t b)
    {
        uint32_t const d = a - b;
        return d <= 0x7FFFFFFFu ? d : 0u - d;
    }

    // The unit's cast is the one recorded when it is the same spell due to end at the same time (a little jitter
    // allowed: the looks come from different threads); a recast of the same spell ends later by at least the cast's own
    // time. A cast that was not looked at for a while is still the same cast.
    inline bool IsSameCast(uint32_t recordedSpell, uint32_t spell, uint32_t recordedEndMs, uint32_t endMs)
    {
        return recordedSpell == spell && ClockDiffMs(recordedEndMs, endMs) <= kIntCastJitterMs;
    }

    // A record is over when the unit was looked at again and no longer cast that spell (`endSeen`) for
    // kIntRecordGapMs (the gap guards against a look that fails for a moment), or when its cast was due to end by the
    // last look kIntRecordGapMs ago and nothing has been seen of it since (the wait is bounded by kIntRecordMaxWaitMs).
    // Until then a look that finds the same cast goes on with the same record, so one cast is one record.
    constexpr uint32_t kIntRecordMaxWaitMs = 30000;
    inline bool IntRecordOver(bool endSeen, uint32_t msSinceEndSeen, uint32_t msSinceSeen, uint32_t lastRemainingMs)
    {
        if (endSeen)
            return msSinceEndSeen >= kIntRecordGapMs;
        return msSinceSeen >= std::min(lastRemainingMs, kIntRecordMaxWaitMs) + kIntRecordGapMs;
    }

    // A cast is judged again until somebody has cast (the second look at the backup goes on after the first member
    // has cast).
    inline bool IntRejudge(bool backupCast, uint32_t msSinceJudged) { return !backupCast && msSinceJudged >= kIntRejudgeMs; }

    // A member that is named, can act and still does not (it walks out of an area, its AI waits, the unit is not among
    // its attackers) is passed over for the rest of this cast: the next one is named, or the class AI is free again. The
    // backup's time runs from the moment it may cast, kIntBackupAfterMs after the first member's cast.
    // For a cast that must be stopped the first member is passed over sooner (kIntLateMustStopMs).
    // A member acts at its own tick, a few hundred milliseconds apart: for a cast that must be stopped a member is passed
    // over by the short bound only after it has had a tick since it was named (`ticked`), or when it has not ticked at
    // all for kIntLateMustStopTickMs (a member that is held up or does not tick is not waited for for ever).
    inline bool IntMemberLate(bool primary, uint32_t msSinceNamed, bool primaryCast, uint32_t msSincePrimaryCast,
                              bool mustStop = false, bool ticked = true)
    {
        if (primary)
            return !primaryCast && (mustStop ? (ticked || msSinceNamed >= kIntLateMustStopTickMs) && msSinceNamed >= kIntLateMustStopMs
                                             : msSinceNamed >= kIntLateMs);
        return primaryCast && msSincePrimaryCast >= kIntBackupAfterMs + kIntLateMs && msSinceNamed >= kIntLateMs;
    }

    // Whether a member has had a tick since it was named: the last tick at or after the naming (the millisecond clock may
    // wrap); no tick seen at all (0) is none.
    inline bool IntTickedSince(uint32_t namedMs, uint32_t lastTickMs)
    {
        return lastTickMs != 0 && int32_t(lastTickMs - namedMs) >= 0;
    }

    // A member that has to cancel its own cast or change its stance first acts at its second tick from now (the first
    // takes the order, the one after it casts): the cast must last for them.
    inline bool IntSlowStepFits(uint32_t remainingMs, uint32_t reactDelayMs)
    {
        return remainingMs >= 2 * reactDelayMs + kIntSlowStepSlackMs;
    }

    struct IntCandidate
    {
        uint32_t id = 0;
        IntKind kind = IntKind::Interrupt;
        bool ranged = false;
        uint32_t idleMs = 0;      // since the member last used an interrupt (rotation)
        uint32_t cooldownMs = 0;  // of its spell
        bool late = false;        // named for this cast before and passed over (IntMemberLate): the last resort
        bool cast = false;        // has cast for this cast already (its next spell is no fresh candidate)
        bool tank = false;        // a tank: its kick costs a global cooldown and rage, and it holds the threat (chosen last)
        bool busy = false;        // casts a spell of its own that has to be cancelled first (IntMayCancelOwnCast): only ever the first member, after every other
        bool swap = false;        // has to change stance first (IntMaySwapStance): the same
    };

    struct IntPick
    {
        int primary = -1;      // index in the candidates
        int backup = -1;
    };

    // Only candidates that can act now and stop this cast are given. A tank is ranked after every other candidate of its
    // kind (an interrupt or a stun), so it is the primary only when no other member can act, and the backup only when
    // no other is left. `awayFromTank`: the casting unit is neither the tank's target nor attacking the tank.
    // `keepSpare`: an enemy healer fights the party and the cast is minor - the member that would be the backup stays
    // ready for the healer.
    inline IntPick PickInterrupters(std::vector<IntCandidate> const& cands, IntDanger danger, bool awayFromTank,
                                    bool keepSpare = false)
    {
        IntPick pick;
        // a member that was passed over is named again only when no other candidate is left
        // (one that has cast already, or whose only tool is a stun for a cast that is not dangerous, is no other candidate)
        bool const freshLeft = std::any_of(cands.begin(), cands.end(), [&](IntCandidate const& c)
                                           { return !c.late && !c.cast && (c.kind == IntKind::Interrupt || danger == IntDanger::Dangerous); });
        auto const usable = [&](size_t i) { return !cands[i].late || !freshLeft; };
        std::vector<int> order;
        for (size_t i = 0; i < cands.size(); ++i)
            if (cands[i].kind == IntKind::Interrupt && usable(i))
                order.push_back(int(i));
        size_t const interrupts = order.size();
        if (danger == IntDanger::Minor && interrupts < kIntSpareReady)
            return pick;
        auto const ranked = [&](int a, int b)
        {
            IntCandidate const& x = cands[a];
            IntCandidate const& y = cands[b];
            // a tank is the last of its kind: named only when no other member can act (before everything else)
            if (x.tank != y.tank)
                return y.tank;
            if (awayFromTank && x.ranged != y.ranged)
                return x.ranged;
            if (danger != IntDanger::Dangerous)
            {
                bool const longX = x.cooldownMs > kIntLongCooldownMs;
                bool const longY = y.cooldownMs > kIntLongCooldownMs;
                if (longX != longY)
                    return !longX;
            }
            if (x.idleMs != y.idleMs)
                return x.idleMs > y.idleMs;
            return x.id < y.id;
        };
        std::stable_sort(order.begin(), order.end(), ranked);
        std::vector<int> stuns;
        if (danger == IntDanger::Dangerous)
            for (size_t i = 0; i < cands.size(); ++i)
                if (cands[i].kind == IntKind::Stun && usable(i))
                    stuns.push_back(int(i));
        std::stable_sort(stuns.begin(), stuns.end(), ranked);
        // a stun is the fallback: the first when no interrupt is ready, the backup when one is
        for (int i : stuns)
            order.push_back(i);
        // a tank after every other member that can act, a stun of another member before the tank's own interrupt
        std::stable_partition(order.begin(), order.end(), [&](int i) { return !cands[i].tank; });
        // a member that has to cancel its own cast or change its stance first comes after every member that is ready as it is
        // (a stun or a tank too): named only when nobody else can act
        std::stable_partition(order.begin(), order.end(), [&](int i) { return !cands[i].busy && !cands[i].swap; });
        if (!order.empty())
            pick.primary = order[0];
        for (size_t i = 1; i < order.size() && !(keepSpare && danger == IntDanger::Minor); ++i)
            if (cands[order[i]].id != cands[order[0]].id && !cands[order[i]].busy && !cands[order[i]].swap)
            {
                pick.backup = order[i];
                break;
            }
        return pick;
    }

    // A named member that can act holds the class AI's own interrupts off - not one that was passed over: it did not act
    // when it could, the class AI of the party stays free (it may be the one that acts).
    inline bool IntNamedBlocksStock(bool canAct, bool late) { return canAct && !late; }

    // The backup once the first member has cast: the best of the candidates that is not that member.
    inline int PickBackupAfter(std::vector<IntCandidate> const& cands, IntPick const& pick, uint32_t castId)
    {
        for (int i : {pick.primary, pick.backup})
            if (i >= 0 && cands[i].id != castId)
                return i;
        return -1;
    }

    // THE decision of which casts the module spends its interrupts on beyond the ordinary rules (the shorter minimum
    // time left, a caster's own cast cancelled, the backup that acts early): the casts that must be stopped. Today
    // that is every dangerous cast; a list of the casts that matter replaces this one function.
    inline bool IntMustStop(IntDanger danger) { return danger == IntDanger::Dangerous; }

    // What a member that casts a spell of its own is doing, for whether the cast may be cancelled for an interrupt: the
    // bot's own engine does not run while it casts, so the module asks for the cancel and the member kicks on a later
    // tick. Only a cast that must be stopped (IntMustStop) is worth a cancelled cast; a heal of the member's is never
    // cancelled while the one it heals is below kIntSafeHealPct; once per cast of the enemy (`used`: a member was
    // asked to cancel for it already).
    struct IntCancelFacts
    {
        IntDanger danger = IntDanger::Minor;   // of the enemy's cast
        bool used = false;
        bool ownUncancellable = false;         // the member's own cast is a crowd control on an enemy, a resurrection or a summon
        bool ownHeal = false;                  // the member's own cast heals
        uint32_t healTargetPct = 100;          // health % of who it heals (the lowest member when it heals no one in particular)
    };

    inline bool IntMayCancelOwnCast(IntCancelFacts const& f)
    {
        if (f.used || f.ownUncancellable || !IntMustStop(f.danger))
            return false;
        return !(f.ownHeal && f.healTargetPct < kIntSafeHealPct);
    }

    // A warrior that is not a tank and stands in the wrong stance for its interrupt (Pummel needs the Berserker stance; an
    // arms or fury warrior stands in the Battle stance and never used it) may change the stance for a cast that must be
    // stopped (IntMustStop) when the rage it keeps through the change pays for the interrupt: the change leaves it only
    // what its stance talents let it keep (the core: AuraEffect::HandleAuraModShapeshift). Once per cast of the enemy
    // (`swapped`), never a tank (it keeps the stance that holds the threat).
    struct IntStanceFacts
    {
        IntDanger danger = IntDanger::Minor;
        bool tank = false;
        bool fromDefensive = false;  // it stands in the Defensive stance (a tank's, kept)
        bool refusedForStance = true;  // the spell is refused for the stance, not for something else (the stance it stands in is not one the spell allows)
        bool swapped = false;        // a stance change was made for this cast already
        uint32_t rage = 0;           // now (the core's units: ten per point)
        uint32_t rageKept = 0;       // what a stance change leaves
        uint32_t cost = 0;           // of the interrupt
    };

    inline bool IntMaySwapStance(IntStanceFacts const& f)
    {
        return IntMustStop(f.danger) && !f.tank && !f.fromDefensive && f.refusedForStance && !f.swapped &&
               std::min(f.rage, f.rageKept) >= f.cost;
    }

    // The global cooldown of the member's own cast is given back by the cancel: a spell refused for the global cooldown
    // is ready after it only when the cast began less than a global cooldown ago.
    inline bool IntOwnCastHoldsGcd(uint32_t castElapsedMs) { return castElapsedMs < kIntOwnCastGcdMs; }

    // An option whose spell takes the member to the unit (the bear's Feral Charge, 8 to 25 yards) is used only for a cast
    // that must be stopped: it moves a member, a tank at that, off its place.
    inline bool IntOptionAllowed(bool movesMember, IntDanger danger) { return !movesMember || IntMustStop(danger); }

    struct IntStepFacts
    {
        IntDanger danger = IntDanger::Minor;  // of the cast
        bool instant = false;           // the member's spell has no cast time and needs no walk, turn or stand-up first
        bool primary = false;           // this member is the assigned one (else the backup)
        uint32_t remainingMs = 0;       // of the unit's cast
        bool canCast = false;           // the member can act now: spell ready, paid for, in range, not busy, not held,
                                        // and not the only healer with a member to heal
        bool healFirst = false;         // the only healer and a member needs a heal
        bool primaryCast = false;       // the assigned member has cast already
        uint32_t msSincePrimaryCast = 0;
        uint32_t msSinceAssigned = 0;
        bool primaryCannot = false;     // the assigned member cannot act (the same check as canCast)
        bool alreadyCast = false;       // this member has cast for this cast
        uint32_t msSincePrimaryNamed = 0;  // how long the first member has been named (the backup's wait for it)
        bool backupCast = false;        // the backup has cast already (the first member's step)
        uint32_t msSinceBackupCast = 0;
    };

    enum class IntStep : uint8_t { Skip, Wait, Cast };

    inline IntStep DecideIntStep(IntStepFacts const& f)
    {
        // a cast that must be stopped is answered down to the time the order takes (the cast comes in the same pass as
        // the look), by a member that has to do nothing first: a 0.5 s cast is over before the usual guard is passed
        uint32_t const minLeft = f.instant && IntMustStop(f.danger) ? kIntInstantMinRemainingMs : kIntMinRemainingMs;
        if (f.alreadyCast || f.remainingMs < minLeft || f.healFirst)
            return IntStep::Skip;
        if (f.primary)
        {
            // the backup has cast for it: the first member gives it the time to take, as the backup does the first
            if (f.backupCast && f.msSinceBackupCast < kIntBackupAfterMs)
                return IntStep::Skip;
            return f.canCast ? IntStep::Cast : IntStep::Skip;
        }
        // the backup
        if (!f.canCast)
            return IntStep::Skip;
        if (f.primaryCast)
            return f.msSincePrimaryCast >= kIntBackupAfterMs ? IntStep::Cast : IntStep::Wait;
        // a cast that must be stopped does not wait for a first member that has not acted: the first member is named
        // when it can act, so one that has not cast within kIntNamedGraceMs is held up (its tick, a turn) - the backup
        // casts at once, and the first member then leaves the cast alone
        if (IntMustStop(f.danger) && f.msSincePrimaryNamed >= kIntNamedGraceMs)
            return IntStep::Cast;
        return f.primaryCannot && f.msSinceAssigned >= kIntBackupAfterMs ? IntStep::Cast : IntStep::Wait;
    }

    // What became of a judged cast, from what could be seen. `lastRemainingMs` is the time that was left at the last look,
    // less the time since the look when the end was seen (`endSeen`: the unit was looked at again and no longer cast
    // that spell, so the cast ended at the latest then). After an interrupt of ours: the unit stopped casting with time
    // left (stopped), or it finished although we cast (landed late or resisted). Without a cast of ours: nobody could
    // (none) or nobody did (not_cast) and the cast ran out; the unit was gone or dead (unit_gone), held (held), stopped
    // casting with time left (stopped_other: a real player's kick, the class AI's, a stun), or was not seen again with
    // time left (ended_unseen: it may have stopped or run out between two looks, nothing tells which).
    inline char const* InterruptResult(bool cast, uint32_t lastRemainingMs, bool assigned, bool unitGone = false, bool held = false,
                                       bool endSeen = true)
    {
        if (cast)
            return lastRemainingMs > kIntEndedEarlyMs ? "stopped" : "completed";
        if (unitGone)
            return "unit_gone";
        if (lastRemainingMs > kIntEndedEarlyMs)
            return held ? "held" : (endSeen ? "stopped_other" : "ended_unseen");
        return assigned ? "not_cast" : "none";
    }

    // The time left of a cast when its end was seen: the last look's time left less the time since that look.
    inline uint32_t IntRemainingAtEnd(uint32_t lastRemainingMs, uint32_t msSinceLastLook)
    {
        return lastRemainingMs > msSinceLastLook ? lastRemainingMs - msSinceLastLook : 0;
    }

    // The interrupt and stun actions of mod-playerbots' class strategies (also "<spell> on enemy healer" and the
    // warlock's "spell lock"): how the spell stops a cast, none for an action that is no such spell.
    inline IntMethod StockInterruptMethod(std::string_view name)
    {
        static constexpr std::string_view healer = " on enemy healer";
        if (name.size() > healer.size() && name.substr(name.size() - healer.size()) == healer)
            name.remove_suffix(healer.size());
        if (name == "kick" || name == "pummel" || name == "shield bash" || name == "counterspell" || name == "wind shear" ||
            name == "mind freeze" || name == "spell lock")
            return IntMethod::Effect;
        if (name == "silence" || name == "strangulate" || name == "silencing shot")
            return IntMethod::Silence;
        if (name == "hammer of justice" || name == "kidney shot" || name == "concussion blow" || name == "bash" ||
            name == "repentance")
            return IntMethod::Stun;
        return IntMethod::None;
    }

    inline bool IsStockInterruptAction(std::string_view name) { return StockInterruptMethod(name) != IntMethod::None; }

    struct IntVetoFacts
    {
        IntMethod method = IntMethod::None;   // of the class AI's action
        IntCastFacts cast;
        IntDanger danger = IntDanger::Minor;  // of the cast
        bool namedCanAct = false;             // the module's primary or backup can act on the cast now: an order is out
    };

    // Whether the class AI's own interrupt action is kept from acting: it would be wasted (the cast cannot be stopped
    // that way), the module has an order out for this cast (a named member can act: no double kick), or it is a stun for a
    // cast that is not dangerous (the stun is kept for what follows). A cast the module leaves alone - a minor one with
    // no second interrupt ready, one nobody is named for - is the class AI's to answer with its interrupt spell: the
    // module either acts or lets it act.
    inline bool StockInterruptVetoed(IntVetoFacts const& v)
    {
        if (v.method == IntMethod::None)
            return false;
        if (!CastStoppable(v.method, v.cast))
            return true;
        if (v.namedCanAct)
            return true;
        return v.method == IntMethod::Stun && v.danger != IntDanger::Dangerous;
    }

    // ---------------------------------------------------------------------------------------
    // The leading tank waits for the controller's pull
    // ---------------------------------------------------------------------------------------
    // The controller marks a row's unit with the skull and starts the pull itself ("pull rti target",
    // a ranged pull the tank makes from where it stands, and the pack comes to it). mod-playerbots'
    // `tank assist` of the leader is triggered the moment the skull is on a unit (the skull counts
    // as an attacker), so the leader attacked the marked unit at once, in melee, before the party was
    // ready and before the controller's order: the pull the controller makes was not made. While the
    // controller works a row, the leader's own opening actions (kLeaderOpeningActions) are
    // therefore set aside for that row's units until the controller has ordered the pull or a fight
    // has begun. A creature that already attacks the party is always engaged, and nothing changes in
    // a running fight.
    //
    // The hold has a bound: a row with no stand spot is released after kLeaderHoldMaxMs with the
    // party ready and the target in range and no order (and stays released for that pull), and when the
    // order is refused (the melee order follows at once, as it always did). A row with a stand spot has
    // no melee fallback and keeps its own bound (the walk's, 4 minutes), so it is held for as long as the
    // controller works it. A boss row with no stand spot is pulled by an attack order, not a ranged
    // pull: it is not held. AiPlayerbot.DungeonLead.TankWaitsForPull: 0 = never, 1 = heroic dungeons
    // (and any row with a stand spot), 2 = every dungeon.
    constexpr uint32_t kTankWaitsOff = 0;
    constexpr uint32_t kTankWaitsHeroic = 1;
    constexpr uint32_t kTankWaitsAll = 2;
    constexpr uint32_t kLeaderHoldMaxMs = 8000;
    // A row with no stand spot is also released when the party has not been ready for this long (a wait
    // at the pack; a healer out of reach was the usual reason): the tank pulls as it always did.
    constexpr uint32_t kLeaderHoldPartyWaitMs = 30000;
    // A hold published for another thread (the leader's, the members') is none when it was not refreshed
    // for this long: a session that stops, or a controller that stops passing, releases by itself.
    constexpr uint32_t kHoldStaleMs = 5000;
    inline bool HoldIsLive(uint32_t msSincePublished) { return msSincePublished <= kHoldStaleMs; }
    // The leader counts as having left the pull position beyond this distance from it.
    constexpr float kPullStayYd = 4.0f;
    // The look at the position after the pull order.
    constexpr uint32_t kPullStayLookMs = 3000;

    inline bool LeaderHoldCovers(uint32_t mode, bool standRow, bool bossRow, bool rangedPull, bool heroicMap)
    {
        if (mode == kTankWaitsOff)
            return false;
        if (standRow)
            return true;
        if (bossRow || !rangedPull)
            return false;
        return mode >= kTankWaitsAll || heroicMap;
    }

    struct LeaderHoldFacts
    {
        bool enabled = false;       // LeaderHoldCovers
        bool row = false;           // the current pull has units of its own
        bool leaderAlive = false;
        PullState pull = PullState::None;
        bool standRow = false;
        bool released = false;      // released once for this pull (a row with no stand spot)
        bool orderRefused = false;  // the pull order of this try was not accepted
        bool leaderInCombat = false;
        bool packEngaged = false;
        bool memberFights = false;    // a living member of the party is in combat with something (stale flags do not count)
        uint32_t msWaitingParty = 0;  // how long the pull has waited for the party in range (WaitingParty)
        uint32_t msReadyInRange = 0;  // the party ready, the target in range, nothing held it, and still no order
    };

    enum class LeaderHold : uint8_t
    {
        Off,       // not applicable: switched off, no such row, the leader dead, released, no pull under way
        Hold,      // the leader's own opening actions on the row's units are set aside
        Ordered,   // released: the controller has ordered the pull
        Refused,   // released: the order was refused
        Fight,     // released: a fight has begun
        TimedOut,  // released: kLeaderHoldMaxMs with the party ready and the target in range
        MemberFight,  // released: a member fights something - the tank may need to engage it (the hold is back after)
        PartyWait,    // released: kLeaderHoldPartyWaitMs waiting for the party
        PullFailed,   // released: the try failed (the order made no fight, or the pull timed out)
    };

    inline char const* ToString(LeaderHold v)
    {
        switch (v)
        {
            case LeaderHold::Off:      return "off";
            case LeaderHold::Hold:     return "hold";
            case LeaderHold::Ordered:  return "ordered";
            case LeaderHold::Refused:  return "refused";
            case LeaderHold::Fight:    return "fight";
            case LeaderHold::TimedOut: return "time_limit";
            case LeaderHold::MemberFight: return "member_fight";
            case LeaderHold::PartyWait:   return "party_wait";
            case LeaderHold::PullFailed:  return "pull_failed";
        }
        return "off";
    }

    inline LeaderHold DecideLeaderHold(LeaderHoldFacts const& f)
    {
        // (a stand row has no melee fallback: a release is never final there)
        if (!f.enabled || !f.row || !f.leaderAlive || (f.released && !f.standRow))
            return LeaderHold::Off;
        switch (f.pull)
        {
            case PullState::Approaching:
            case PullState::WaitingParty:
            case PullState::WaitingPatrol:
            case PullState::Marking:
                break;
            case PullState::Initiating:
                return f.orderRefused ? LeaderHold::Refused : LeaderHold::Ordered;
            case PullState::Establishing:
                return LeaderHold::Ordered;
            case PullState::Established:
                return LeaderHold::Fight;
            case PullState::Failed:
                // an accepted order that started no fight (no ammo, a spell that cannot be cast, sight lost)
                // ends here too: a row with no stand spot is not held again for the retry
                return LeaderHold::PullFailed;
            default:  // no pull
                return LeaderHold::Off;
        }
        if (f.leaderInCombat || f.packEngaged)
            return LeaderHold::Fight;
        // (a stand row keeps its units held: the tank must not charge the den for a fight elsewhere)
        if (f.memberFights && !f.standRow)
            return LeaderHold::MemberFight;
        if (!f.standRow && f.pull == PullState::WaitingParty && f.msWaitingParty >= kLeaderHoldPartyWaitMs)
            return LeaderHold::PartyWait;
        if (!f.standRow && f.msReadyInRange >= kLeaderHoldMaxMs)
            return LeaderHold::TimedOut;
        return LeaderHold::Hold;
    }

    // Whether a release is final for the pull: a row with no stand spot that timed out, waited for the
    // party too long, had its order refused or failed goes back to the old behaviour. A stand row never does.
    inline bool LeaderHoldFinal(LeaderHold v, bool standRow)
    {
        return !standRow && (v == LeaderHold::TimedOut || v == LeaderHold::Refused || v == LeaderHold::PartyWait ||
                             v == LeaderHold::PullFailed);
    }

    // Whether the party and target are ready to be pulled, for the bound: ready, in range, not held
    // by a patrol, a rest or an unattackable unit, and the leader not fighting.
    inline bool LeaderHoldReadyInRange(bool partyReady, bool inPullRange, bool packAlive, bool resting, bool targetHeld,
                                       bool patrolHeld, bool leaderInCombat)
    {
        return partyReady && inPullRange && packAlive && !resting && !targetHeld && !patrolHeld && !leaderInCombat;
    }

    // The leader's own actions that start an attack from its non-combat engine: the tank assist the skull
    // triggers, the damage dealer's assist of a leader that is not a tank, the grind strategy's attack, and
    // the other attack-a-target actions. The controller's own orders do not go through the engine.
    inline bool IsLeaderOpeningAction(std::string const& name)
    {
        return name == "tank assist" || name == "dps assist" || name == "dps aoe" || name == "attack anything" ||
               name == "attack rti target" || name == "attack least hp target" || name == "aggressive target";
    }

    // What the leader's own AI asks at the moment it would attack: the controller's verdict is up to ~2 s
    // old, so a unit that beats a member of the party by now is engaged, and so is any fight that has begun.
    // A member that fights something (an add that beats the healer) is a fight that has begun as well: the
    // skull always counts as an attacker, so the unit the tank assist chooses can be the held one while a
    // member needs the tank elsewhere.
    inline bool LeaderHoldBlocksAttack(bool unitHeld, bool leaderInCombat, bool unitAttacksParty, bool memberFights,
                                       bool standRow)
    {
        return unitHeld && !leaderInCombat && !unitAttacksParty && (!memberFights || standRow);
    }

    // The rest of the party is no time to open a fight, whatever the target: the skull the target plan has put
    // on the next boss triggers the tank assist while the party still drinks, and a boss row is under no hold of
    // LeaderHoldCovers (it is pulled by an attack order, which is given only with the party ready). The states are the
    // brain's waits; each has its own bound, so the tank is never held for good.
    inline bool StateRestsParty(LeadState s)
    {
        return s == LeadState::WaitingReady || s == LeadState::PostCombat || s == LeadState::Recovery;
    }

    // In every dungeon, unlike the wait for the pull: nobody drinks less in a normal one. Off with TankWaitsForPull 0.
    inline bool RestHoldCovers(uint32_t mode) { return mode != kTankWaitsOff; }

    // The marks of the target plan outside a fight (AiPlayerbot.DungeonLead.MarksWithPull). After a fight the
    // plan names the next row's unit at once, and the damage dealers attack whatever carries the skull, in sight and
    // from where they stand: they opened the next fight while the party rested or a dead member was brought back.
    // The holds of a pull (BossOpen) do not cover that time, since no pull is under way. With 1 the marks wait while
    // the party rests and while there is no pull; with 2 until the pull puts them up. From Marking on they are never
    // held: the pull controller has found the party ready, and the order follows the skull.
    constexpr uint32_t kMarksAlways = 0;
    constexpr uint32_t kMarksNotInRest = 1;
    constexpr uint32_t kMarksWithPull = 2;

    inline bool MarksWait(uint32_t mode, bool leaderInCombat, LeadState s, PullState pull)
    {
        if (mode == kMarksAlways || leaderInCombat)
            return false;
        switch (pull)
        {
            case PullState::Marking:
            case PullState::Initiating:
            case PullState::Establishing:
            case PullState::Established:
                return false;
            case PullState::None:
                return true;
            default:  // Approaching, WaitingParty, WaitingPatrol, Failed
                return mode >= kMarksWithPull || StateRestsParty(s);
        }
    }

    // Whether the leader's own opening action is set aside for the party's rest: a fight that runs, a creature
    // that is after the party and a member that fights something are never waited out.
    inline bool RestHoldBlocksAttack(bool covers, LeadState s, bool leaderInCombat, bool unitAttacksParty, bool memberFights)
    {
        return covers && StateRestsParty(s) && LeaderHoldBlocksAttack(true, leaderInCombat, unitAttacksParty, memberFights, false);
    }

    // A member counts as fighting something when it is in combat and has a victim or an attacker: a combat
    // flag that nothing keeps up is stale and holds nobody.
    inline bool MemberFightsLive(bool inCombat, bool hasVictimOrAttacker)
    {
        return inCombat && hasVictimOrAttacker;
    }

    // The hold of the followers (damage dealers and healer) covers every row where the leader is held, and
    // the rows TankOpensBoss / TankOpensPack name.
    inline bool FollowerHoldCovers(bool bossRow, bool tankOpensBoss, uint32_t tankOpensPack, uint32_t tankWaits,
                                   bool standRow, bool rangedPull, bool heroicMap)
    {
        return OpenHoldCovers(bossRow, tankOpensBoss, tankOpensPack, heroicMap) ||
               LeaderHoldCovers(tankWaits, standRow, bossRow, rangedPull, heroicMap);
    }

    // Whether the leader stood at the pull position when the look is taken (kPullStayLookMs after the order).
    inline bool LeaderLeftPullSpot(float distFromSpotYd)
    {
        return distFromSpotYd > kPullStayYd;
    }

    // ---------------------------------------------------------------------------------------
    // The leader's own pull of trash without a route row is a ranged pull as well
    // ---------------------------------------------------------------------------------------
    // The pull controller pulls the rows of the route from where the tank stands. Trash that no row
    // names - a pack the walk comes upon between two rows - is opened by the grind strategy's "attack
    // anything" of the leader: a melee charge into the pack, away from the party and from the group's
    // healer. In a heroic dungeon the tank pulls it the way the controller pulls a row, with the ranged
    // pull of mod-playerbots ("pull my target" for the unit "attack anything" chose), and the damage
    // dealers and the healer stay back for a few seconds, until the pack has the tank as its victim (the
    // hold of a boss row: DungeonPullController::BossOpenHolds). When the ranged pull
    // cannot be made, or the leader's last one led to no fight less than a minute ago (for any unit),
    // the tank attacks as it always did, at once - no wait, no retry loop.
    constexpr uint32_t kOwnRangedPullOff = 0;
    constexpr uint32_t kOwnRangedPullHeroic = 1;
    constexpr uint32_t kOwnRangedPullAll = 2;
    constexpr uint32_t kOwnPullFailedMs = 60000;     // after a ranged pull that led to no fight, no unit is pulled at range
    constexpr uint32_t kOwnPullHoldMs = 5000;        // the party's hold of the pulled pack ends at the latest then
    constexpr uint32_t kOwnPullRecordGapMs = 10000;  // an own pull of the same unit is recorded once in this time

    inline bool OwnRangedPullCovers(uint32_t mode, bool heroicMap)
    {
        return mode >= kOwnRangedPullAll || (mode == kOwnRangedPullHeroic && heroicMap);
    }

    enum class OwnPullHow : uint8_t
    {
        Ranged,      // the ranged pull is made
        Off,         // not covered by the setting: the stock attack, unrecorded
        RowUnit,     // the unit belongs to a row of the route (the controller's): the stock attack, unrecorded
        Engaged,     // the unit beats the party already, or a fight is on: the stock attack, unrecorded
        Busy,        // a pull is under way (it holds the other actions anyway): the stock attack, unrecorded
        NotTank,     // the leader is not a tank: it has no pull
        AfterFailure,  // the leader's last ranged pull led to no fight a short while ago: any unit is attacked
        NoRanged,    // no ranged weapon or pull spell
        NoSight,     // the unit is not in line of sight
    };

    inline char const* ToString(OwnPullHow v)
    {
        switch (v)
        {
            case OwnPullHow::Ranged:   return "ranged";
            case OwnPullHow::Off:      return "off";
            case OwnPullHow::RowUnit:  return "row_unit";
            case OwnPullHow::Engaged:  return "engaged";
            case OwnPullHow::Busy:     return "busy";
            case OwnPullHow::NotTank:  return "not_tank";
            case OwnPullHow::AfterFailure: return "after_failure";
            case OwnPullHow::NoRanged: return "no_ranged";
            case OwnPullHow::NoSight:  return "no_sight";
        }
        return "off";
    }

    struct OwnPullHowFacts
    {
        uint32_t mode = kOwnRangedPullOff;
        bool heroicMap = false;
        bool rowUnit = false;        // the unit is one of a row of the route (entry and place)
        bool engaged = false;        // the unit's victim is of the party, or the leader is in combat
        bool busy = false;           // a pull of the pull strategy is pending or under way
        bool isTank = false;
        bool canPull = false;        // the pull strategy exists and can pull this unit (a ranged weapon or spell)
        bool inSight = false;        // the unit is in the leader's line of sight
        uint32_t msSinceFailed = UINT32_MAX;  // since the leader's last ranged pull that led to no fight, UINT32_MAX = none
    };

    inline OwnPullHow DecideOwnPullHow(OwnPullHowFacts const& f)
    {
        if (!OwnRangedPullCovers(f.mode, f.heroicMap))
            return OwnPullHow::Off;
        if (f.rowUnit)
            return OwnPullHow::RowUnit;
        if (f.engaged)
            return OwnPullHow::Engaged;
        if (f.busy)
            return OwnPullHow::Busy;
        if (!f.isTank)
            return OwnPullHow::NotTank;
        if (f.msSinceFailed < kOwnPullFailedMs)
            return OwnPullHow::AfterFailure;
        if (!f.canPull)
            return OwnPullHow::NoRanged;
        if (!f.inSight)
            return OwnPullHow::NoSight;
        return OwnPullHow::Ranged;
    }

    // Whether a verdict is an own pull of the leader's that is recorded (own_pull): the others are the
    // stock behaviour in a case the setting does not concern.
    inline bool OwnPullRecorded(OwnPullHow v)
    {
        return v == OwnPullHow::Ranged || v == OwnPullHow::NotTank || v == OwnPullHow::AfterFailure ||
               v == OwnPullHow::NoRanged || v == OwnPullHow::NoSight;
    }

    // The action runs every tick while the leader's attack is refused: one record per unit and gap.
    inline bool OwnPullIsNewRecord(bool sameUnit, uint32_t msSinceRecord)
    {
        return !sameUnit || msSinceRecord >= kOwnPullRecordGapMs;
    }

    // Whether an accepted ranged pull led to a fight: it did once the leader is in combat; it did not once
    // the pull of mod-playerbots is over (or kOwnPullJudgeMaxMs have passed) and the leader is not.
    constexpr uint32_t kOwnPullJudgeMaxMs = 20000;
    enum class OwnPullOutcome : uint8_t { Waiting, Fight, NoFight };

    inline OwnPullOutcome JudgeOwnPull(bool leaderInCombat, bool pullIdle, uint32_t msSinceOrder)
    {
        if (leaderInCombat)
            return OwnPullOutcome::Fight;
        if (pullIdle || msSinceOrder >= kOwnPullJudgeMaxMs)
            return OwnPullOutcome::NoFight;
        return OwnPullOutcome::Waiting;
    }

    // A ranged order that no pass has judged yet is over when the leader asks for its next attack: the pull
    // of mod-playerbots is over (none pending or under way), no fight is on, and the pulled creature is
    // alive and not in combat - the pull led to nothing. The leader's AI drops its target after the pull's
    // 15 s and attacks again within a few ticks, usually before the 2 s pass has judged the order; a pull
    // that is running, a fight that has begun, and a creature that is dead or in combat (it fought) are
    // none of this.
    inline bool OwnPullLapsed(bool pullBusy, bool fightOn, bool targetAliveAndIdle)
    {
        return !pullBusy && !fightOn && targetAliveAndIdle;
    }

    // ---------------------------------------------------------------------------------------
    // The tank does not stand idle at a ranged pull
    // ---------------------------------------------------------------------------------------
    // mod-playerbots' pull keeps every other action off the tank until the pull target is in melee reach,
    // casts, or 15 s have passed ("pull end"). Against archers, which stay where they are, the tank stood
    // idle for the 15 s while the pack's other members hit the party. After a ranged order of ours, where the
    // leader is held (TankWaitsForPull) or pulls on its own (OwnRangedPull), the pull is ended by the
    // module - "pull end" lifts the lock - when a creature in the fight attacks another member (the tank
    // has its taunt), or when the leader has been in combat kPullEndNoMeleeMs and the pull target is still
    // not in melee reach. Never at a stand spot: the tank's own attack would walk it into the den the spot
    // keeps the party out of; the pull keeps its 15 s there.
    constexpr uint32_t kPullEndNoMeleeMs = 4000;
    constexpr uint32_t kPullEndWatchMaxMs = 20000;  // an order is watched for this long at most

    enum class PullEnd : uint8_t { None, MemberAttacked, NoMelee };

    inline char const* ToString(PullEnd v)
    {
        switch (v)
        {
            case PullEnd::None:           return "none";
            case PullEnd::MemberAttacked: return "member_attacked";
            case PullEnd::NoMelee:        return "no_melee";
        }
        return "none";
    }

    struct PullEndFacts
    {
        bool armed = false;          // a ranged order of ours is under way
        bool standRow = false;
        bool memberAttacked = false;  // a creature attacks a member of the party other than the leader
        uint32_t msLeaderCombat = 0;  // how long the leader has been in combat since the order (0 = not in combat)
        bool targetInMelee = false;
    };

    inline PullEnd DecidePullEnd(PullEndFacts const& f)
    {
        if (!f.armed || f.standRow)
            return PullEnd::None;
        if (f.memberAttacked)
            return PullEnd::MemberAttacked;
        if (f.msLeaderCombat >= kPullEndNoMeleeMs && !f.targetInMelee)
            return PullEnd::NoMelee;
        return PullEnd::None;
    }

    // The pull is to be ended where the hold covers the row (or for the leader's own ranged pull).
    // Marks of ours come off, and the pull gives no order, while a member fights something and the leader
    // does not: the skull counts as an attacker, so the tank's assist would charge the row.
    inline bool MemberFightHoldsMarks(bool holdCovers, bool memberFights, bool leaderInCombat)
    {
        return holdCovers && memberFights && !leaderInCombat;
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

    // ---- an event step that someone else started -------------------------------------------------
    //
    // The hold is for a friendly NPC of a run with a real player: not for a hostile unit (a boss is fought, a hostile row that
    // wanders is a skip), not for a row with a stand spot (the fight is held at the spot), not in a run of bots alone
    // (a test run, a validation campaign, an unattended canary: nobody started anything).
    inline bool EventHoldEligible(bool sessionRequestedByPlayer, bool testMode, bool campaign, bool hasStand, bool hostile,
                                  bool validAttackTarget)
    {
        return sessionRequestedByPlayer && !testMode && !campaign && !hasStand && !hostile && !validAttackTarget;
    }

    // An event row's NPC is one the module cannot start: the player picks the gossip option, and the NPC walks its escort
    // or runs its script, with the waves of the event coming at it. While the NPC is in its event the leader holds near it
    // and the party defends it; the step goes on when the event is over: the event's boss is dead, or the NPC is dead or
    // gone. An NPC that nobody started stands idle, and the step ends as it did (an optional row is skipped).
    constexpr uint32_t kEventHoldMaxMs = 15u * 60u * 1000u;  // from the first sign of the event, to the end of it
    constexpr uint32_t kEventQuietMs = 90u * 1000u;          // no sign of the event for this long: it is over, or stalled
    constexpr uint32_t kEventPassGapMs = 10u * 1000u;        // passes of the walk further apart than this: it was fighting or recovering
    constexpr float kEventFollowYd = 12.0f;                  // the leader stays within this of the NPC
    constexpr float kEventNearYd = 60.0f;                    // a member's fight this near the NPC is the event's

    struct EventHoldFacts
    {
        bool npcAlive = false;         // the step's NPC is in the world and alive
        bool eligible = false;         // EventHoldEligible: without it there is no event to hold for
        bool moving = false;           // it walks: a record only, a plain walk is no sign (a patrol, a wanderer)
        bool scripted = false;         // its script runs: a waypoint or escort movement (at rest between two legs too)
        bool npcInCombat = false;      // a record only
        bool addsNear = false;         // hostile units fight it, or a friendly creature around it
        bool partyFightsNear = false;  // a member of the party is in combat within kEventNearYd of it
        bool bossKnown = false;        // the route names the event's boss (the script-spawned row that follows)
        bool bossAlive = false;        // ... and a unit of its entry is alive
    };

    struct EventHoldClock
    {
        bool stepSet = false;
        uint32_t step = 0;
        bool started = false;    // a sign of the event was seen on this step
        uint32_t startTs = 0;    // the first sign
        uint32_t lastSignTs = 0; // the last sign
        uint32_t lastPassTs = 0; // the last pass of the walk
        bool bossSeen = false;   // the event's boss was seen alive
    };

    enum class EventHold : uint8_t
    {
        Idle,      // nobody started it: the step's own bounds apply
        Hold,      // the event runs: hold near the NPC, defend it
        Done,      // the event is over (its boss is dead, or the NPC is dead or gone)
        Quiet,     // it ran and stopped without an end the module can tell: the step's own bounds apply
        TimedOut,  // it has gone on for kEventHoldMaxMs: the step's own bounds apply
    };

    inline char const* ToString(EventHold h)
    {
        switch (h)
        {
            case EventHold::Idle:     return "idle";
            case EventHold::Hold:     return "hold";
            case EventHold::Done:     return "done";
            case EventHold::Quiet:    return "quiet";
            case EventHold::TimedOut: return "timed_out";
        }
        return "unknown";
    }

    // One pass of the walk on an event step (`now` is never 0). The event begins with a sign on the NPC itself (its escort or
    // waypoint movement runs, or units fight it or a friendly creature near it); once begun, a member's fight near it keeps
    // it going.
    inline EventHold StepEventHold(EventHoldClock& c, uint32_t step, EventHoldFacts const& f, uint32_t now)
    {
        if (!c.stepSet || c.step != step)
        {
            c = EventHoldClock();
            c.stepSet = true;
            c.step = step;
        }
        bool const npcSign = f.npcAlive && f.eligible && (f.scripted || f.addsNear);
        if (!f.eligible)
            return EventHold::Idle;
        if (!c.started)
        {
            if (!npcSign)
                return EventHold::Idle;
            c.started = true;
            c.startTs = c.lastSignTs = c.lastPassTs = now;
        }
        // The walk does not run during a fight or a recovery, and the event goes on meanwhile: the time between two passes
        // far apart is not quiet.
        if (c.lastPassTs && now - c.lastPassTs >= kEventPassGapMs)
            c.lastSignTs = now;
        c.lastPassTs = now;
        if (f.bossKnown && f.bossAlive)
            c.bossSeen = true;
        if (c.bossSeen && f.bossKnown && !f.bossAlive)
            return EventHold::Done;
        if (!f.npcAlive)
            return EventHold::Done;
        if (npcSign || f.partyFightsNear)
            c.lastSignTs = now;
        if (now - c.startTs >= kEventHoldMaxMs)
            return EventHold::TimedOut;
        if (now - c.lastSignTs >= kEventQuietMs)
            return EventHold::Quiet;
        return EventHold::Hold;
    }

    // A spot is measured to the unit of its row. When that unit has died in the fight of the row before, the row stands for
    // another one of the same creature, which may be round the corner or out of range, and one that stands still never
    // comes: the long bound is for a patrol that comes back and for an encounter with phases. So on an optional row the
    // hold is short when its unit can be attacked, stands still and is out of range or sight of the spot.
    constexpr uint32_t kStandIdleStillMs = 20000;

    // A unit that strolls a few yards around its spawn comes no nearer than one that stands.
    constexpr float kStandStrollYd = 5.0f;

    inline bool StandUnitStays(bool idleType, bool randomType, float wanderYd, bool moving)
    {
        return idleType ? !moving : randomType && wanderYd <= kStandStrollYd;
    }

    inline uint32_t StandIdleLimit(bool optionalRow, bool attackable, bool standsStill, bool inReach)
    {
        return optionalRow && attackable && standsStill && !inReach ? kStandIdleStillMs : kStandIdleMaxMs;
    }

    inline bool StandIdleExpired(uint32_t idleMs, uint32_t limitMs = kStandIdleMaxMs)
    {
        return idleMs >= limitMs;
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

    // The first key of the rows' order classes in a unit's place in the table's kill order (see ThreatKillKey).
    constexpr int kThreatKeyOrder = 1000;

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
        // The threat table's verdict (ThreatTable on and the unit has a row): `threatKey` is the unit's place in the
        // table's kill order (ThreatKillKey, -1: no row; a weak unit and a unit the plan names rank before the rest).
        // `otherGroup`: before a pull, a unit that is not of the row's own pack: it comes after the row's units.
        int threatKey = -1;
        bool otherGroup = false;
        // In a fight, with AiPlayerbot.DungeonLead.MeleeStand: it stands off from the leading tank, beside an idle group
        // (UnitStandsApart). Whoever is sent to it brings that group, so what is at the tank is killed first.
        bool apart = false;
    };

    inline bool UnitStandsApart(bool covered, bool boss, bool moving, float tankYd, bool idleNear)
    {
        return covered && !boss && !moving && tankYd > kMeleeStandTankYd && idleNear;
    }

    // Whether a target candidate counts as a strong unit of its group for the need of crowd control: an elite that is no boss, no
    // unit of another group, and not the table's weak unit (threatKey 0). A unit without a row (-1) has no weak verdict and
    // counts when it is elite.
    inline bool CcStrongTarget(TargetCandidate const& c)
    {
        return c.elite && !c.boss && !c.otherGroup && c.threatKey != 0;
    }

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
        uint64_t third = 0;      // square - the third kill target (PickKillOrder only)

        bool operator==(TargetPlan const& o) const
        {
            return primary == o.primary && secondary == o.secondary && cc == o.cc && third == o.third;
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
        if (c.apart)
            return 5;  // beside an idle group, away from the tank: after everything that has come
        if (c.threatKey >= 0 && c.threatKey < kThreatKeyOrder && !c.boss)
            return 0;  // the table's weak unit and the units its plan names (a boss's adds) go first; a boss shares the rank, the key tells them apart
        if (c.boss)
            return 0;
        if (c.threatKey >= 0)
            return 1;  // the table's own order decides among them (TargetBefore)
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
        if (a.otherGroup != b.otherGroup)
            return b.otherGroup;
        int const ra = TargetRank(a), rb = TargetRank(b);
        if (ra != rb)
            return ra < rb;
        int const ka = a.threatKey >= 0 ? a.threatKey : INT32_MAX, kb = b.threatKey >= 0 ? b.threatKey : INT32_MAX;
        if (ka != kb)
            return ka < kb;
        if (a.distToAnchor != b.distToAnchor)
            return a.distToAnchor < b.distToAnchor;
        return a.id < b.id;
    }

    // The place of a unit in the table's kill order. Two units of one class have the same key, so the distance decides
    // between them (a list index would let the order of the grid pick one): 0 a weak unit, 1 to 999 the place in the plan's
    // kill list (a pack plan's list, or the adds of a boss plan), kThreatKeyOrder plus the row's order key for the rest;
    // -1 when the table has no row for the entry.
    inline int ThreatKillKey(DungeonThreat::Table const& table, DungeonThreat::Plan const* plan, uint32_t entry, bool heroic)
    {
        DungeonThreat::Row const* row = table.FindMode(entry, heroic);
        if (!row)
            return -1;
        if ((row->weak || DungeonThreat::HasFlag(*row, DungeonThreat::Weak)) && !DungeonThreat::HasFlag(*row, DungeonThreat::Boss))
            return 0;
        if (plan)
        {
            auto const it = std::find(plan->kill.begin(), plan->kill.end(), entry);
            if (it != plan->kill.end())
                return 1 + std::min<int>(int(it - plan->kill.begin()), kThreatKeyOrder - 2);
        }
        return kThreatKeyOrder + int(row->orderKey);
    }

    // The plan of the table that fits a group of units (their normal entries): a pack plan whose entries are all present
    // and whose minimum of living units (`units`, when the caller knows it) is met, else the boss plan of a boss that is present (its adds' order and holds); null when there is none.
    inline DungeonThreat::Plan const* ThreatPlanFor(DungeonThreat::PlanTable const& plans, uint32_t mapId, std::vector<uint32_t> const& present,
                                                    uint32_t units = std::numeric_limits<uint32_t>::max())
    {
        if (DungeonThreat::Plan const* pack = plans.FindPack(mapId, present, units))
            return pack;
        for (uint32_t e : present)
            if (DungeonThreat::Plan const* boss = plans.FindBoss(e))
                return boss;
        return nullptr;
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
        // A totem, or a unit of the totem creature type that an enemy summoned (a ward): it fights nobody, so it is in no
        // combat of its own and has no victim. It is part of the fight while its summoner is, or while it stands within the
        // fight's radius of the anchor.
        bool totem = false;
        bool ownerFights = false;     // its summoner (owner) is itself a fight candidate
        float distToAnchor = 0.0f;
        float victimDistFromTank = kUnknownDist;  // the party member it is beating, from the tank
    };

    inline bool IsFightCandidate(FightCandidateFacts const& c, float radius, float leashRadius, float pickupRadius)
    {
        if (c.totem)
            return c.ownerFights || c.distToAnchor <= radius;
        if (!c.inCombat)
            return false;
        if (c.fleeing || c.distToAnchor <= radius)
            return true;
        return c.attackingParty && (c.distToAnchor <= PickupBound(leashRadius, pickupRadius) ||
                                    VictimNearTank(true, c.victimDistFromTank, c.distToAnchor, leashRadius, pickupRadius));
    }

    // `newCc`: a moon may be put on a unit that has none (false: the group needs no hold, AiPlayerbot.DungeonLead.CcNeed; a
    // moon that is on a unit stays until its own lifecycle ends it).
    inline TargetPlan PickTargetPlan(std::vector<TargetCandidate> const& candidates, TargetPlan const& previous,
                                     bool wantCc, bool newCc = true)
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
        // a unit that is neither held nor apart, other than `not_`: a kept unit that stands apart gives way to it
        auto const comeUp = [&](uint64_t not_)
        {
            return std::any_of(candidates.begin(), candidates.end(), [&](TargetCandidate const& c)
                               { return !c.controlled && !c.apart && c.id != plan.cc && c.id != not_; });
        };
        plan.primary = keptPrimary && previous.primary != plan.cc && !keptPrimary->controlled &&
                               (keptPrimary->fleeing || !fleeingUp) && (keptPrimary->totem || keptPrimary->fleeing || !totemUp) &&
                               (keptPrimary->killFirst || keptPrimary->totem || keptPrimary->fleeing || !killFirstUp) &&
                               !(TargetRank(*keptPrimary) == 5 && comeUp(0))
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
                                 (keptSecondary->killFirst || keptSecondary->totem || keptSecondary->fleeing || !otherKillFirstUp) &&
                                 !(TargetRank(*keptSecondary) == 5 && comeUp(plan.primary))
                             ? previous.secondary
                             : best([&](TargetCandidate const& c) { return c.id != plan.primary && c.id != plan.cc; });
        if (wantCc && newCc && !plan.cc)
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

    // ---- the peel: an enemy on the party's healer -------------------------------------------------------------------------------
    //
    // Nothing in the class AI of a tank reacts to an enemy that stands on the healer. While a fight is on, the leading tank takes
    // such a unit as its own target (the kill marks stay as they are), taunts it when its class can, and walks up and hits it when
    // it cannot. An enemy on the healer comes first; one on another member that is no tank comes next, and only while the unit
    // the tank fights is on the tank itself (it does not leave a unit that is hurting a member for one that is not). The leash is
    // kept (`chaseOk`), and the tank is not turned from one unit to another more often than kPeelMinGapMs.
    constexpr uint32_t kPeelMinGapMs = 2000;

    struct PeelCandidate
    {
        uint64_t id = 0;
        bool onHealer = false;   // its victim is a healer of the party (a real player's or a bot's)
        bool onTank = false;     // its victim is the tank: nothing to peel
        bool chaseOk = true;     // the leash lets the tank go for it (ChaseAllowed)
        float distToTank = 0.0f;
    };

    struct PeelFacts
    {
        bool tankTargetOnTank = true;  // the unit the tank fights has the tank as its victim (or the tank has no target)
        uint64_t lastId = 0;           // the unit the tank was last turned to
        uint32_t msSinceLast = UINT32_MAX;
    };

    struct PeelPick
    {
        uint64_t id = 0;
        bool healer = false;      // the pick is on the healer (else on another member)
        bool throttled = false;   // a pick was due, but the tank was turned less than kPeelMinGapMs ago
    };

    inline PeelPick PickPeel(std::vector<PeelCandidate> const& candidates, PeelFacts const& facts)
    {
        PeelCandidate const* best = nullptr;
        bool healer = false;
        auto const closer = [](PeelCandidate const& a, PeelCandidate const* b)
        { return !b || a.distToTank < b->distToTank || (a.distToTank == b->distToTank && a.id < b->id); };
        for (PeelCandidate const& c : candidates)
            if (c.chaseOk && !c.onTank && c.onHealer && closer(c, best))
                best = &c;
        if (best)
            healer = true;
        else if (facts.tankTargetOnTank)
            for (PeelCandidate const& c : candidates)
                if (c.chaseOk && !c.onTank && !c.onHealer && closer(c, best))
                    best = &c;
        PeelPick pick;
        if (!best)
            return pick;
        if (best->id != facts.lastId && facts.msSinceLast < kPeelMinGapMs)
        {
            pick.throttled = true;
            return pick;
        }
        pick.id = best->id;
        pick.healer = healer;
        return pick;
    }

    // ---- a fight out of the party's sight ----------------------------------------------------------------------------------------
    //
    // An attack order is refused for a unit the attacker does not see, and in a fight nobody follows anybody. So when the last
    // enemies of a fight beat a member around a corner, the rest of the party stands where its own last enemy fell, in combat and
    // with nothing to do, until that member is dead. A bot that has had no enemy of the fight in its sight for kFarFightMs walks
    // to the one that beats the member; in sight of it the ordinary attack takes over.
    constexpr uint32_t kFarFightMs = 6000;        // nothing in sight for this long (a pull around a corner takes a few seconds)
    constexpr uint32_t kFarFightEveryMs = 3000;   // the walk is ordered again at most this often
    constexpr uint32_t kFarFightGapMs = 5000;     // passes further apart than this start the wait anew
    constexpr float kFarFightNearYd = 30.0f;      // an enemy this near and in sight is the bot's own fight
    constexpr float kFarFightPathYd = 100.0f;     // the longest walk
    constexpr float kFarFightRangedYd = 24.0f;    // a bot that fights from range ends its walk this near to the unit, in sight of it
    constexpr float kFarFightHealNearYd = 38.0f;  // a healer has its work where it sees the beaten member within this distance
    constexpr float kFarFightHealStopYd = 30.0f;  // and ends its walk this near to the member, in sight of them

    struct FarFightUnit
    {
        uint64_t id = 0;
        bool onBot = false;       // its victim is this bot: it comes by itself, or cannot and is the stuck enemy rule's
        bool onHealer = false;    // its victim is a healer of the party
        bool inSight = false;     // for a healer: the victim is
        float distYd = 0.0f;      // for a healer: to the victim
    };

    // The unit to walk to: one on the healer first, then the nearest. 0 = none: the bot has an enemy of its own (one on it, or
    // one near and in sight), or there is no enemy at all.
    inline uint64_t PickFarFight(std::vector<FarFightUnit> const& units, float nearYd = kFarFightNearYd)
    {
        FarFightUnit const* best = nullptr;
        for (FarFightUnit const& u : units)
        {
            if (u.onBot || (u.inSight && u.distYd <= nearYd))
                return 0;
            if (!best || (u.onHealer && !best->onHealer) ||
                (u.onHealer == best->onHealer && (u.distYd < best->distYd || (u.distYd == best->distYd && u.id < best->id))))
                best = &u;
        }
        return best ? best->id : 0;
    }

    struct FarFightPoint
    {
        bool seesGoal = false;
        float distYd = 0.0f;    // to the goal
    };

    // Where on the path (its points in order, the first is the bot's own place) the walk ends: the first point in sight of the
    // goal and within `reachYd` of it, or the path's end. A bot that fights or heals from range has no business beside the enemy.
    inline size_t FarFightStop(std::vector<FarFightPoint> const& path, float reachYd)
    {
        for (size_t i = 1; i < path.size(); ++i)
            if (path[i].seesGoal && path[i].distYd <= reachYd)
                return i;
        return path.empty() ? 0 : path.size() - 1;
    }

    struct FarFightClock
    {
        uint32_t sinceTs = 0;    // since when the bot has had nothing in sight (0 = it has)
        uint32_t seenTs = 0;
        uint32_t orderTs = 0;    // the last walk ordered in this wait
        uint64_t noWayId = 0;    // the unit the last due walk found no whole path to (0 = it found one)
        uint32_t noWayTs = 0;
    };

    // How long an answer "no way there" stands: the walk is asked for every kFarFightEveryMs.
    constexpr uint32_t kFarFightNoWayMs = 10000;

    // The outcome of a due walk. True when it is worth a record: every walk, but only the first "no way" to the same unit.
    inline bool NoteFarFightWay(FarFightClock& c, uint32_t now, uint64_t unit, bool whole)
    {
        bool const told = !whole && c.noWayId == unit;
        c.noWayId = whole ? 0 : unit;
        c.noWayTs = whole ? 0 : now;
        return !told;
    }

    inline bool FarFightNoWay(FarFightClock const& c, uint32_t now, uint64_t unit)
    {
        return unit && c.noWayId == unit && now - c.noWayTs <= kFarFightNoWayMs;
    }

    // One pass of a bot's clock: true when the walk is due. `far` = PickFarFight named a unit, `free` = the bot may be sent (it
    // is not casting, held, in the air, in the water, avoiding an area or at a stand spot it keeps).
    inline bool AdvanceFarFight(FarFightClock& c, uint32_t now, bool far, bool free, bool moving)
    {
        if (!far)
        {
            c = FarFightClock{};
            return false;
        }
        if (!c.sinceTs || now - c.seenTs > kFarFightGapMs)
        {
            c = FarFightClock{};
            c.sinceTs = now ? now : 1;
        }
        c.seenTs = now;
        if (!free || moving || now - c.sinceTs < kFarFightMs || (c.orderTs && now - c.orderTs < kFarFightEveryMs))
            return false;
        c.orderTs = now ? now : 1;
        return true;
    }

    // A fight in which every living enemy is under breakable crowd control (a sheep from a class AI's own spell, a sap, a hibernate,
    // a trap, ...) has nobody to hit: the bots' own target filters skip a unit that is held, so the party would stand until the
    // hold ends. The plan's primary is then the one to open on (PickTargetPlan makes a held unit the skull only when nothing else
    // is up); the others stay held until their turn, one at a time. A hold is never broken while any enemy that is not held still
    // fights (`otherEnemyFights`: one that attacks a member and is not in the candidates, or one that is not under a hold).
    // Returns the candidate id to open on, 0 for none.
    inline uint64_t ControlledOpening(std::vector<TargetCandidate> const& candidates, TargetPlan const& plan, bool otherEnemyFights)
    {
        if (otherEnemyFights || !plan.primary || candidates.empty())
            return 0;
        bool primaryHeld = false;
        for (TargetCandidate const& c : candidates)
        {
            if (!c.controlled)
                return 0;
            primaryHeld = primaryHeld || c.id == plan.primary;
        }
        return primaryHeld ? plan.primary : 0;
    }

    // The same unit is opened on again only after this long (the order or the break did not take, or the hold was put on it
    // again); another unit at once.
    constexpr uint32_t kControlledOpenGapMs = 15000;

    inline bool ControlledOpenDue(bool sameUnit, uint32_t sinceLastMs)
    {
        return !sameUnit || sinceLastMs >= kControlledOpenGapMs;
    }

    // The kill order skull, cross, square, unmarked (AiPlayerbot.DungeonLead.KillOrder): what is marked is killed
    // in that order, so when the skull's unit is gone the cross becomes the skull and the square the cross, and a
    // new square is picked among the unmarked. The square is the third kill target only while no crowd control
    // order wants it (the second unit of a kind is marked with it) and only while a fight is on: before a pull it
    // stays free for the crowd control plan that is made with the pull order.
    inline TargetPlan PickKillOrder(std::vector<TargetCandidate> const& candidates, TargetPlan previous, bool wantCc,
                                    bool squareFree, bool newCc = true)
    {
        auto present = [&](uint64_t id)
        {
            return id && std::any_of(candidates.begin(), candidates.end(), [&](TargetCandidate const& c) { return c.id == id; });
        };
        // the marked units still in the plan move up, in their order
        uint64_t order[3] = {previous.primary, previous.secondary, previous.third};
        uint32_t n = 0;
        for (uint64_t id : order)
            if (present(id))
                order[n++] = id;
        for (uint32_t i = n; i < 3; ++i)
            order[i] = 0;
        previous.primary = order[0];
        previous.secondary = order[1];
        previous.third = order[2];

        TargetPlan plan = PickTargetPlan(candidates, previous, wantCc, newCc);
        if (!squareFree)
            return plan;
        auto accept = [&](TargetCandidate const& c)
        { return c.id != plan.primary && c.id != plan.secondary && c.id != plan.cc && !c.controlled; };
        TargetCandidate const* kept = nullptr;
        for (TargetCandidate const& c : candidates)
            if (previous.third && c.id == previous.third && accept(c))
                kept = &c;
        // a totem, a runner or a unit the row names first outrank the kept square, as they do the cross
        bool const outranked = std::any_of(candidates.begin(), candidates.end(), [&](TargetCandidate const& c)
                                           { return accept(c) && (c.totem || c.fleeing || c.killFirst) && !(kept && c.id == kept->id); });
        if (kept && !outranked)
        {
            plan.third = kept->id;
            return plan;
        }
        TargetCandidate const* pick = nullptr;
        for (TargetCandidate const& c : candidates)
            if (accept(c) && (!pick || TargetBefore(c, *pick)))
                pick = &c;
        plan.third = pick ? pick->id : 0;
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

    // A resource wait (drinking, low health, a healer's mana) that is a real player's own - a human who sits with a
    // drink, is hurt, or is a healer below the mana the party waits for - is a wait for the player: bounded as one
    // (DecidePlayerWait), not by the recovery windows, which end a run for a bot that does not recover. Only
    // for a session a player started.
    inline bool PlayerResourceWait(RecoveryReason observed, bool byPlayer, bool sessionRequestedByPlayer)
    {
        return observed == RecoveryReason::PersistentWait && byPlayer && sessionRequestedByPlayer;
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

    // A cut path (INCOMPLETE) to an earlier stop ends short of it. Walked once it can open the way on; walked
    // again for the same step it is a loop: from its end the step's own cut path leads to another dead end,
    // and from there the search picks the same cut end again (back and forth until the step's time runs out).
    // A cut end within this distance of the one walked last for the step is passed over, and the search goes
    // on to the stops before it.
    constexpr float kPartialWaypointSameYd = 10.0f;

    inline bool PartialWaypointRepeats(bool incomplete, bool walkedOneForStep, float endToWalkedYd)
    {
        return incomplete && walkedOneForStep && endToWalkedYd < kPartialWaypointSameYd;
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

    // A closed pocket of the mesh: a fight on a staircase can put the leader (and its enemies) under the
    // steps, on a floor no way leads out of. From there every path to the objective is a partial one whose
    // last piece goes straight up through the rock, and walking it only leads deeper into the dead end. The
    // last spot with a whole path to an objective is remembered; when that spot cannot be reached either,
    // the leader is put back on it. A leader that can walk back is not in a pocket: its walk stays as it is.
    constexpr float kRockStepYd = 5.0f;         // the last piece of the path climbs at least this ...
    constexpr float kRockStepSlope = 1.5f;      // ... and this many times the way it makes sideways
    constexpr float kPocketRefMinYd = 3.0f;
    constexpr float kPocketRefMaxYd = 60.0f;    // a spot farther off does not describe where it fell from
    constexpr uint8_t kPocketMaxRescues = 2;    // in one run

    inline bool PathEndsThroughRock(bool incomplete, size_t pointCount, float lastSideways, float lastClimb)
    {
        return incomplete && pointCount >= 2 && lastClimb >= kRockStepYd && lastClimb > kRockStepSlope * lastSideways;
    }
    struct PocketFacts
    {
        bool endsThroughRock = false;   // PathEndsThroughRock of the path to the objective
        bool jumpRoute = false;         // the route has an authored jump: what lies behind it is left for good
        bool refValid = false;
        float refDist = 0.0f;
        bool wayBack = true;            // a whole path leads from here to the remembered spot
        uint8_t rescues = 0;
    };
    inline bool PocketRescueDue(PocketFacts const& f)
    {
        return f.endsThroughRock && !f.jumpRoute && f.refValid && f.refDist >= kPocketRefMinYd &&
               f.refDist <= kPocketRefMaxYd && !f.wayBack && f.rescues < kPocketMaxRescues;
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

    constexpr float kFollowHoldSayYd = 5.0f;  // a master this near would not have moved the leader: nothing to say

    // The leader has taken its place for a pull: it marks the pack or has the pull ordered.
    inline bool StatePreparesPull(LeadState s)
    {
        return s == LeadState::PrePull || s == LeadState::Pulling || s == LeadState::BossPrep;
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
            case ReadyStatus::LowHealerMana:
            case ReadyStatus::LowDpsMana:        return RecoveryReason::PersistentWait;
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
    // ... or this far above or below it: a hall on another floor right over the entrance is near in a
    // straight line only, and the partial path to it ends in a climb through the rock.
    constexpr float kWalkBackFloorsYd = 50.0f;

    // Whether the walk restarts from the first path anchor after a wipe (a resume step far from the
    // entrance may have no direct path). Only on a route with anchors, past step 0, with a resume
    // position farther than kWalkBackFromEntranceYd or more than kWalkBackFloorsYd higher or lower.
    inline bool WalkBackFromEntrance(bool routeHasAnchors, uint32_t resumeStep, bool resumeHasPosition, float distYd,
                                     float climbYd)
    {
        return routeHasAnchors && resumeStep > 0 && resumeHasPosition &&
               (distYd > kWalkBackFromEntranceYd || std::fabs(climbYd) > kWalkBackFloorsYd);
    }

    // ... and what that reopens: the path anchors before the resume step, nothing else - a cleared
    // pack or a killed boss stays visited and is not a fresh requirement again.
    inline void ReopenPathAnchors(std::vector<uint8_t>& visited, std::vector<bool> const& isAnchor, uint32_t before)
    {
        for (uint32_t i = 0; i < before && i < visited.size() && i < isAnchor.size(); ++i)
            if (isAnchor[i])
                visited[i] = 0;
    }

    // A chain of path anchors that comes back to a spot it passed before has been into a dead end (the way to a
    // boss and the same way back). Once the party is past it, the walk back from the entrance has nothing to do
    // there: the anchors between the two visits of the spot are left out, and the walk goes on from the second one.
    // Two anchors are the same spot within kAnchorSameSpotYd in the plane and kAnchorSameSpotDz in height (the way
    // out and the way back are laid out apart from each other, and a spot on another floor is not the same). Only
    // anchors before the resume step count, so a resume step inside the dead end still gets its way in. An anchor
    // with a zone (`near=`) may be passed without a visit and neither opens nor closes a loop.
    constexpr float kAnchorSameSpotYd = 5.0f;
    constexpr float kAnchorSameSpotDz = 2.0f;

    struct AnchorSpot
    {
        bool anchor = false;  // a path anchor with a position
        bool zone = false;    // walked only from its zone
        float x = 0.f, y = 0.f, z = 0.f;
    };

    inline bool SameAnchorSpot(AnchorSpot const& a, AnchorSpot const& b)
    {
        float const dx = a.x - b.x, dy = a.y - b.y;
        return a.anchor && b.anchor && !a.zone && !b.zone &&
               dx * dx + dy * dy <= kAnchorSameSpotYd * kAnchorSameSpotYd && std::fabs(a.z - b.z) <= kAnchorSameSpotDz;
    }

    // Per step: whether it is an anchor the walk back leaves out. From each anchor on, the latest visit of the same
    // spot ends the loop, so a dead end inside a dead end goes with it.
    inline std::vector<bool> AnchorsInDeadEnds(std::vector<AnchorSpot> const& spots, uint32_t before)
    {
        std::vector<bool> out(spots.size(), false);
        uint32_t const end = std::min<uint32_t>(before, uint32_t(spots.size()));
        for (uint32_t i = 0; i < end; ++i)
        {
            uint32_t last = i;
            for (uint32_t j = end; j-- > i + 1;)
                if (SameAnchorSpot(spots[i], spots[j]))
                {
                    last = j;
                    break;
                }
            for (uint32_t k = i + 1; k < last; ++k)
                out[k] = spots[k].anchor;
            if (last > i)
                i = last - 1;  // the walk goes on from the second visit
        }
        return out;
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

    // Why the core refused a character a map (Map::EnterState, the value MapMgr::PlayerCannotEnter
    // returns; 0 = nothing refuses it). For the log only: a refused teleport is silent otherwise.
    inline char const* EnterRefusalName(uint32_t state)
    {
        switch (state)
        {
            case 0: return "can enter";
            case 1: return "already in the map";
            case 2: return "no map entry";
            case 3: return "uninstanced dungeon";
            case 4: return "difficulty unavailable";
            case 5: return "not in a raid group";
            case 6: return "dead, corpse not in that instance";
            case 7: return "instance bind mismatch with the group";
            case 8: return "too many instances recently";
            case 9: return "map full";
            case 10: return "boss encounter in progress";
            case 11: return "unspecified (a module hook, the group's dungeon finder entry or the access requirement)";
            default: return "unknown state";
        }
    }

    // What a refused far teleport is blamed on. The core's entry check (MapMgr::PlayerCannotEnter) is
    // only one of the places Player::TeleportTo says no: it also refuses before it (invalid
    // coordinates, a disabled map, a battleground, the expansion level, the death knight check) and
    // after it (a module's before-teleport hook). When the entry check passes, the refusal came
    // from one of those, never from "can enter".
    inline std::string TeleportRefusalCause(uint32_t entryCheckState)
    {
        if (entryCheckState == 0)
            return "the entry check passes - a refusal then came from a pre-check (coordinates, disabled map, "
                   "battleground, expansion level, death knight) or a module's before-teleport hook";
        return std::string("entry check: ") + EnterRefusalName(entryCheckState);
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

    // The answer "is this member a healer by its talents" is a pure function of the class, the level, the active spec
    // mask and the talent entries the member has (spell id and spec mask of each). A signature of those inputs tells
    // whether an answer kept for the member is still the answer: the talent walk behind it is the dear part.
    // The entries are summed (so the order of the walk does not matter); Finish() adds the rest.
    inline uint64_t TalentEntrySignature(uint32_t spellId, uint32_t specMask)
    {
        uint64_t x = ((uint64_t(spellId) << 32) | specMask) * 0x9E3779B97F4A7C15ULL;
        x ^= x >> 29;
        x *= 0xBF58476D1CE4E5B9ULL;
        x ^= x >> 32;
        return x;
    }

    inline uint64_t TalentSignatureFinish(uint64_t entrySum, uint32_t cls, uint32_t level, uint32_t activeSpecMask)
    {
        return entrySum + TalentEntrySignature(0x80000000u | (cls << 8) | level, activeSpecMask);
    }

    // What the session keeps for one member: the signature the answer was worked out for, and the answer.
    struct HealerSpecMemo
    {
        uint64_t guid = 0;
        uint64_t signature = 0;
        bool healer = false;
    };

    // Where the time of a guard pass goes: a small fixed set of sections, each summed over the
    // sessions of one pass and summarised once a minute (heartbeat guard_parts_us), next to the
    // pass's own total (guard_us). The sections follow the order of the pass; Setup is what
    // is not in another section (the per-session checks before the work, and the early exits).
    enum class GuardSection : uint8_t
    {
        Setup,        // the per-session look-up and the early exits
        Observe,      // position, combat evidence, evades, first hits
        Recover,      // stranded members, simulated player, instance, area triggers, event assist
        Party,        // the party snapshot, the player's hold, party chat, the moon
        Target,       // the target manager
        Pull,         // the pull controller (with the crowd control, interrupt, pet hold and spacing passes)
        Controllers,  // interaction, recovery, brain, heal probe, route end, liveness, follow drop, jumps
        Strategies,   // the strategy check, the member snapshots and the reapplication
        Count
    };

    inline char const* ToString(GuardSection s)
    {
        switch (s)
        {
            case GuardSection::Setup: return "setup";
            case GuardSection::Observe: return "observe";
            case GuardSection::Recover: return "recover";
            case GuardSection::Party: return "party";
            case GuardSection::Target: return "target";
            case GuardSection::Pull: return "pull";
            case GuardSection::Controllers: return "controllers";
            case GuardSection::Strategies: return "strategies";
            default: return "";
        }
    }

    struct GuardParts
    {
        static constexpr size_t kCount = size_t(GuardSection::Count);
        DurationWindow windows[kCount];
        uint32_t passUs[kCount] = {};

        // time spent in a section, in the pass that is running
        void Charge(GuardSection s, uint32_t us)
        {
            uint32_t& sum = passUs[size_t(s)];
            sum = us > UINT32_MAX - sum ? UINT32_MAX : sum + us;
        }

        // the pass is over: each section's sum is one sample of its window (a section a pass never reached counts 0)
        void EndPass()
        {
            for (size_t i = 0; i < kCount; ++i)
            {
                windows[i].Add(passUs[i]);
                passUs[i] = 0;
            }
        }

        void Reset()
        {
            for (DurationWindow& w : windows)
                w.Reset();
        }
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

    // The three owned sets (non-combat, combat, dead) of one kind of bot in one setting: what is worked out from the switches
    // and from which strategies the bot's context can create. It stays the same for as long as the switches and the bot's class
    // do, so a session keeps it by this key instead of building the vectors again on every pass.
    struct StrategySetMemo
    {
        std::vector<OwnedStrategy> nonCombat, combat, dead;
    };

    inline uint32_t StrategySetKey(bool avoidAoe, bool ccOpen, bool ccHold, bool interrupts, bool petHold, bool coneDodge,
                                   uint32_t botClass, bool leaderRole)
    {
        return (avoidAoe ? 1u : 0u) | (ccOpen ? 2u : 0u) | (ccHold ? 4u : 0u) | (interrupts ? 8u : 0u) | (petHold ? 16u : 0u) |
               (coneDodge ? 32u : 0u) | (leaderRole ? 64u : 0u) | (botClass << 8);
    }

    // What a session sets: followers on "+follow" (and the run back's walk orders) with RPG, looting,
    // grinding and staying off, and
    // "+cc" in combat; the leader on "+dungeon lead,+dungeon lead pull" with the same off-list, and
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
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", true}, {"dungeon lead pull", true}, {"grind", false}, {"passive", false},
                                                     {"stay", false},        {"new rpg", false}, {"rpg", false},
                                                     {"loot", false}};
        return v;
    }
    // A druid leader tanks in bear form, and every crowd control spell of the class strategy's "cc" (Cyclone, Hibernate,
    // Entangling Roots) is cast in caster form: the strategy took the tank out of the form in a fight (its armor, threat
    // and rage gone) to hold the marked unit. A druid leader runs without it; the plan's own orders never go to the leader.
    constexpr uint32_t kLeaderClassDruid = 11;
    inline std::vector<OwnedStrategy> const& LeaderCombatStrategies(uint32_t botClass = 0)
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", true}, {"cc", true}, {"mark rti", true}};
        static std::vector<OwnedStrategy> const druid = {{"dungeon lead", true}, {"cc", false}, {"mark rti", true}};
        return botClass == kLeaderClassDruid ? druid : v;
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

    // The combat strategy that asks the holds of the damage dealers (ThreatHold, MeleeStand) before each attack and approach:
    // on every follower when one of them is not 0 or a route has a row that keeps its fight at the spot, never otherwise.
    inline std::vector<OwnedStrategy> WithFightHolds(std::vector<OwnedStrategy> owned, uint32_t threatHold, uint32_t meleeStand)
    {
        if (threatHold || meleeStand)
            owned.push_back({"dungeon lead fight", true});
        return owned;
    }

    // The strategy of the crowd control that goes with the pull (DungeonCcOpen): on every party bot of a session in
    // a dungeon the setting covers, never otherwise.
    inline std::vector<OwnedStrategy> WithCcOpen(std::vector<OwnedStrategy> owned, bool covered)
    {
        owned.push_back({"dungeon lead cc", covered});
        return owned;
    }

    // The strategy that keeps the party away from held units (DungeonCcHold), in the combat lists only.
    inline std::vector<OwnedStrategy> WithCcHold(std::vector<OwnedStrategy> owned, bool covered)
    {
        owned.push_back({"dungeon lead cc hold", covered});
        return owned;
    }

    // The strategy that assigns the party's interrupts (DungeonInterrupts), in the combat engine list of every party bot (the leader's and the followers').
    inline std::vector<OwnedStrategy> WithInterrupts(std::vector<OwnedStrategy> owned, bool covered)
    {
        owned.push_back({"dungeon lead interrupt", covered});
        return owned;
    }

    // The actions of the class AIs that make an enemy run in fear (AiPlayerbot.DungeonLead.NoFear): a feared unit runs for the next
    // pack and pulls it. Death Coil, which the warlock casts at an enemy for itself, is not among them.
    inline bool IsFearAction(std::string_view name)
    {
        static constexpr std::string_view kFear[] = {"fear",          "fear on cc",         "psychic scream", "howl of terror",
                                                     "intimidating shout", "scare beast", "scare beast on cc",
                                                     "turn undead", "turn evil"};
        for (std::string_view n : kFear)
            if (name == n)
                return true;
        return false;
    }

    // The strategy that keeps a hunter's or warlock's pet out of a pull (DungeonPetHold), in both engine lists of the
    // party.
    inline std::vector<OwnedStrategy> WithPetHold(std::vector<OwnedStrategy> owned, bool covered)
    {
        owned.push_back({"dungeon lead pet", covered});
        return owned;
    }

    // ---------------------------------------------------------------------------------------
    // Pet hold (AiPlayerbot.DungeonLead.PetHold)
    // ---------------------------------------------------------------------------------------
    //
    // A pet is a second attacker that the bot's AI does not steer: a defensive or aggressive pet attacks what its
    // owner casts a harmful spell at (Distracting Shot, a sting, a curse) and, aggressive, the nearest enemy in its
    // reach - so it can open a fight, and it takes the first hit of a held unit. The core's own pet AI leaves a unit
    // under breakable crowd control alone once it fights it, not before the hold lands.
    //   - While no one of the party and not the pet fights, the pet is passive and follows (its stance is put back
    //     the moment a fight is on, or the session ends).
    //   - In a fight a pet that goes for a held unit (one a hold is on, or being cast at) is called off.
    // Hunters and warlocks only.
    enum class PetHoldStep : uint8_t { None, Hold, Restore, Release, Default };

    struct PetHoldFacts
    {
        bool fighting = false;      // a member of the party, or the pet, is in combat
        bool petPassive = false;    // the pet's stance is passive now
        bool weHold = false;        // the stance was put on passive by the hold and is not put back yet
        bool petHasVictim = false;  // the pet attacks something
        bool victimHeld = false;    // ... which is held or ordered to be held
        bool orderLive = false;     // the hunter's trap order is on and its unit is not held yet: the shot would send the pet in
        bool petRecreated = false;  // a pet other than the one seen last for this owner, passive, and no stance of ours to put back
    };

    inline bool PetHoldClass(uint8_t classId) { return classId == 3 /* hunter */ || classId == 9 /* warlock */; }

    // A pet that is called again (a teleport, a logout, Call Pet) is a new pet: it comes back from the database with the
    // stance it was saved with, which is passive when it was saved during a hold. With no record of ours to put back, such a
    // pet is given the default stance at once. The first pet seen for an owner, and a pet that stays the same, that is
    // passive without a record of ours, is a player's choice and is left alone.
    inline PetHoldStep DecidePetHold(PetHoldFacts const& f)
    {
        if (f.petRecreated && !f.weHold)
            return PetHoldStep::Default;
        // while the trap's unit runs to the hunter the pet stays out, fight or not: a harmful spell of its owner sends it in
        if (f.orderLive)
            return (!f.petPassive || f.petHasVictim) ? PetHoldStep::Hold : PetHoldStep::None;
        if (!f.fighting)
            return (!f.petPassive || (f.weHold && f.petHasVictim)) ? PetHoldStep::Hold : PetHoldStep::None;
        if (f.weHold)
            return PetHoldStep::Restore;
        return f.petHasVictim && f.victimHeld ? PetHoldStep::Release : PetHoldStep::None;
    }

    // ---------------------------------------------------------------------------------------
    // Follower spacing at a ranged pull (AiPlayerbot.DungeonLead.FollowerSpacing)
    // ---------------------------------------------------------------------------------------
    //
    // The pull shot is the tank's, and the pack runs at the nearest member - the damage dealers and the healer stand a
    // few yards from the tank (the formation "leader"), so about as near to the pack as it is. While the arrival hold of a
    // pack is live every member but the leading tank stands `yards` farther from the pack than the tank does: on the
    // line from the pack through the tank, behind it, spread sideways by 2 yards per slot (five slots, from the
    // member's guid) so the party does not stack on one spot. Melee, ranged and healer alike: the melee members go
    // in as soon as the pack has arrived, the others heal and shoot from there. A pack that is already at the tank
    // (nearer than kSpacingMinPackYd) or far away (kSpacingMaxPackYd) is no case for it. A spot is kept while the new
    // one is within kSpacingKeepYd of it, so a pack that closes in does not make the party walk on every pass.
    constexpr float kSpacingMinPackYd = 6.0f;
    constexpr float kSpacingMaxPackYd = 70.0f;
    constexpr float kSpacingLateralYd = 2.0f;
    constexpr float kSpacingKeepYd = 3.0f;
    constexpr uint32_t kSpacingMinYards = 2;
    constexpr uint32_t kSpacingMaxYards = 20;
    constexpr uint32_t kSpacingDefaultYards = 8;

    struct SpacingSpot
    {
        bool ok = false;
        float x = 0.0f, y = 0.0f;
    };

    inline int SpacingSlot(uint64_t guid) { return int(guid % 5) - 2; }

    inline SpacingSpot ComputeSpacingSpot(float leaderX, float leaderY, float packX, float packY, float yards, int slot)
    {
        SpacingSpot out;
        float const dx = leaderX - packX, dy = leaderY - packY;
        float const d = std::sqrt(dx * dx + dy * dy);
        if (d < kSpacingMinPackYd || d > kSpacingMaxPackYd || yards <= 0.0f)
            return out;
        float const ux = dx / d, uy = dy / d;  // from the pack to the tank
        out.x = leaderX + ux * yards - uy * kSpacingLateralYd * float(slot);
        out.y = leaderY + uy * yards + ux * kSpacingLateralYd * float(slot);
        out.ok = true;
        return out;
    }

    // A pack that closes in to under kSpacingMinPackYd of the tank gives no new spot; the hold is still live then, and the
    // place of the hold stays (the members do not run forward before the hold ends).
    inline bool SpacingKeepsOldSpot(bool newSpotOk, bool haveOldSpot, bool sameHold) { return !newSpotOk && haveOldSpot && sameHold; }

    inline bool SpacingKeepsSpot(float oldX, float oldY, float newX, float newY)
    {
        return std::sqrt((newX - oldX) * (newX - oldX) + (newY - oldY) * (newY - oldY)) <= kSpacingKeepYd;
    }

    // The ground a bot is sent to stand on. The navmesh marks the top of a guardrail walkable, and the core's height query
    // for a point answers with the highest surface under it, the rail's top; a bot sent there stands on the rail and falls
    // off in the fight. A spot is judged from the ground around it: `kSpotRingPoints` points on a ring of
    // `kSpotRingRadiusYd` around it, each with the ground height found there and whether the navmesh walks there. A rail is
    // above the floor of the party (the leader's, the anchor's) and thin: the ring is level and walkable only along it.
    //  - Raised: the spot is more than kSpotRailRiseYd above the floor. A broad raised ground (a ramp, a step, a dais) is
    //    no rail: its ring is level and walkable nearly all round (kSpotBroadNum of kSpotBroadDen of the points).
    //  - Thin: fewer than half of the ring is level and walkable, whatever the height (a rail along the deck's edge, a
    //    ledge as wide as a plank).
    // A level point is walkable and within kSpotRingStepYd of the spot's height.
    constexpr float kSpotRailRiseYd = 0.8f;
    constexpr float kSpotRingRadiusYd = 0.9f;
    constexpr float kSpotRingStepYd = 0.6f;
    constexpr size_t kSpotRingPoints = 8;
    constexpr size_t kSpotBroadNum = 3;
    constexpr size_t kSpotBroadDen = 4;
    // A spot that fails is tried again nearer the anchor: at 1, 3/4, 1/2 and 1/4 of its offset from it.
    constexpr size_t kSpotFallbackTries = 4;

    struct SpotRingSample
    {
        bool walkable = false;  // ground found there and the navmesh walks there
        float z = 0.0f;         // the ground height found there
    };

    enum class SpotVerdict
    {
        Ok,
        Raised,  // above the floor of the party and not broad: a rail's top
        Thin,    // level and walkable in too few directions
    };

    // The offset of ring point `i` of `n` from the spot.
    inline void SpotRingOffset(size_t i, size_t n, float& dx, float& dy)
    {
        float const a = n ? 2.0f * 3.14159265358979f * float(i) / float(n) : 0.0f;
        dx = kSpotRingRadiusYd * std::cos(a);
        dy = kSpotRingRadiusYd * std::sin(a);
    }

    inline SpotVerdict JudgeStandingSpot(float spotZ, float floorZ, SpotRingSample const* ring, size_t n)
    {
        if (!ring || n == 0)
            return SpotVerdict::Ok;  // nothing sampled: no verdict against the spot
        size_t level = 0;
        for (size_t i = 0; i < n; ++i)
            if (ring[i].walkable && std::fabs(ring[i].z - spotZ) <= kSpotRingStepYd)
                ++level;
        if (spotZ - floorZ > kSpotRailRiseYd && level * kSpotBroadDen < n * kSpotBroadNum)
            return SpotVerdict::Raised;
        if (level * 2 < n)
            return SpotVerdict::Thin;
        return SpotVerdict::Ok;
    }

    // The `step`-th try of a spot: the spot itself first, then nearer the anchor.
    inline SpacingSpot SpotFallbackPoint(float anchorX, float anchorY, float x, float y, size_t step)
    {
        SpacingSpot out;
        if (step >= kSpotFallbackTries)
            return out;
        float const f = 1.0f - float(step) / float(kSpotFallbackTries);
        out.x = anchorX + (x - anchorX) * f;
        out.y = anchorY + (y - anchorY) * f;
        out.ok = true;
        return out;
    }

    // An enemy that is not of the pack and not fighting keeps a place this far from it - as the creature notices (in space,
    // so one on the floor above is not near), and only where the place is nearer to it than the tank stands: a member
    // without a place follows a few yards from the tank, and in front of it as often as behind.
    constexpr float kSpacingOtherEnemyYd = 22.0f;
    inline bool SpacingOtherEnemyBlocks(float spotYd, float leaderYd) { return spotYd < kSpacingOtherEnemyYd && spotYd < leaderYd; }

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

    // ---------------------------------------------------------------------------------------
    // Freezing Trap in the fight (AiPlayerbot.DungeonLead.CcTrap)
    // ---------------------------------------------------------------------------------------
    //
    // A hunter lays its trap in front of itself (the spell's dest is in front of the caster), steps back and makes the unit
    // run into it with Distracting Shot (a taunt: the unit attacks the hunter for 6 s). The hunter stands off to the side of
    // the tank, so that the way of the rest of the pack to the tank does not cross the trap: only the unit that was
    // taunted runs at the hunter. The trap is laid before the pull (it lasts 30 s, and is armed at once when the hunter
    // is not in a fight); Distracting Shot goes out after the pull has taken effect, like the other holds. A trap catches
    // the nearest enemy in its radius: the unit that is caught is the held one, whichever it is, and the marker follows it.
    constexpr float kTrapLayFromUnitYd = 20.0f;   // the hunter lays the trap at least this far from the unit (its aggro range + slack if more)
    constexpr float kTrapFrontYd = 2.0f;          // the trap lands this far in front of the hunter: the spell's radius (2 yd), or the hunter's combat reach if larger
    constexpr float kTrapBackYd = 6.0f;           // the hunter then stands this far behind the trap
    constexpr float kTrapAggroSlackYd = 4.0f;     // the lay place and the walk keep this far outside the aggro range of every unengaged enemy
    constexpr float kTrapShotMaxYd = 33.0f;       // Distracting Shot reaches 35 yd; from the waiting place and from the live positions at the shot
    constexpr float kTrapStopYd = 3.5f;           // the follow action stops this near its place (its distance plus the hunter's combat reach)
    constexpr uint32_t kTrapStillMs = 1200;       // standing still this long that near counts as at the place
    constexpr uint32_t kTrapRunMs = 7000;         // the taunt's 6 s and a second: the unit that runs to the hunter is kept away from this long, and the shot waits for the freeze this long
    constexpr uint32_t kTrapReachedMs = 1500;     // the unit at the hunter this long without a freeze got through (a late trap may still catch it)
    constexpr uint32_t kTrapShotGraceMs = 1500;   // the shot waits this long for a good check from the live positions, then the trap is left
    constexpr float kTrapOnWayYd = 2.5f;          // the trap's radius: the unit's way to the hunter passes this near
    constexpr float kTrapClearUnitYd = 10.0f;     // another unit of the pack this near the trap would trip it
    constexpr float kTrapClearWayYd = 7.0f;       // the way of another unit to the tank keeps this far from the trap
    constexpr float kTrapClearTankYd = 10.0f;
    constexpr float kTrapAtSpotYd = 2.0f;
    constexpr float kTrapReachedYd = 6.0f;        // the unit this near the hunter without a hold has got through
    constexpr float kTrapLateMinYd = 14.0f;       // a trap laid after the pull needs the unit this far
    constexpr uint32_t kTrapPrepMaxMs = 14000;    // the walk and the lay take no longer than this from the order
    constexpr uint32_t kTrapMaxLays = 2;

    struct TrapSpot
    {
        bool ok = false;
        float layX = 0.f, layY = 0.f;     // where the hunter stands to lay it
        float trapX = 0.f, trapY = 0.f;   // where the trap lands (the hunter facing the unit)
        float standX = 0.f, standY = 0.f; // where the hunter waits
    };

    inline TrapSpot TrapSpotAt(float layX, float layY, float unitX, float unitY, float front = kTrapFrontYd, float back = kTrapBackYd)
    {
        TrapSpot s;
        float const dx = unitX - layX, dy = unitY - layY;
        float const d = std::sqrt(dx * dx + dy * dy);
        if (d < front + 4.0f)
            return s;
        float const fx = dx / d, fy = dy / d;
        s.layX = layX;
        s.layY = layY;
        s.trapX = layX + fx * front;
        s.trapY = layY + fy * front;
        s.standX = s.trapX - fx * back;
        s.standY = s.trapY - fy * back;
        s.ok = true;
        return s;
    }

    // An enemy that does not fight yet and notices the hunter at `aggro` yards (Creature::GetAttackDistance).
    struct TrapWatcher
    {
        float x = 0.f, y = 0.f, aggro = 0.f;
    };

    // A place is clear of every watcher: outside its aggro range and the slack.
    inline bool TrapPointClear(float px, float py, std::vector<TrapWatcher> const& watchers)
    {
        for (TrapWatcher const& w : watchers)
            if (std::hypot(px - w.x, py - w.y) < w.aggro + kTrapAggroSlackYd)
                return false;
        return true;
    }

    // The walk (a list of points) stays outside every watcher's aggro range and the slack, or - where the hunter starts
    // inside it already - gets no nearer than where it starts.
    inline bool TrapWayClear(std::vector<std::pair<float, float>> const& way, std::vector<TrapWatcher> const& watchers)
    {
        if (way.empty())
            return true;
        for (TrapWatcher const& w : watchers)
        {
            float const need = std::min(w.aggro + kTrapAggroSlackYd, std::hypot(way.front().first - w.x, way.front().second - w.y) - 1.0f);
            for (size_t i = 0; i + 1 < way.size(); ++i)
                if (DistanceToSegment2D(w.x, w.y, way[i].first, way[i].second, way[i + 1].first, way[i + 1].second) < need)
                    return false;
        }
        return true;
    }

    // A caster's walk into reach (CcExtrasApproach): the way from where it stands to the spot keeps outside the aggro range of every
    // enemy that does not fight yet, and the slack - or, where it starts inside that range, gets no nearer than where it starts.
    constexpr float kCcApproachWatchSlackYd = 5.0f;
    inline bool CcApproachWayClear(float fromX, float fromY, float toX, float toY, std::vector<TrapWatcher> const& watchers)
    {
        for (TrapWatcher const& w : watchers)
        {
            float const need = std::min(w.aggro + kCcApproachWatchSlackYd, std::hypot(fromX - w.x, fromY - w.y) - 1.0f);
            if (DistanceToSegment2D(w.x, w.y, fromX, fromY, toX, toY) < need)
                return false;
        }
        return true;
    }

    // ... and does not take the caster out of the fight: with a combat anchor set, the spot is no more than kCcApproachAnchorSlackYd
    // farther from it than the caster is now.
    constexpr float kCcApproachAnchorSlackYd = 12.0f;
    inline bool CcApproachNearAnchor(bool anchorSet, float spotFromAnchorYd, float casterFromAnchorYd)
    {
        return !anchorSet || spotFromAnchorYd <= casterFromAnchorYd + kCcApproachAnchorSlackYd;
    }

    // The trap is clear of the rest of the pack (`others` are their places) and of the tank.
    inline bool TrapSpotClear(TrapSpot const& s, std::vector<std::pair<float, float>> const& others, float tankX, float tankY)
    {
        if (!s.ok || std::hypot(s.trapX - tankX, s.trapY - tankY) < kTrapClearTankYd)
            return false;
        for (auto const& o : others)
            if (std::hypot(s.trapX - o.first, s.trapY - o.second) < kTrapClearUnitYd ||
                DistanceToSegment2D(s.trapX, s.trapY, o.first, o.second, tankX, tankY) < kTrapClearWayYd)
                return false;
        return true;
    }

    // The places to try, the one nearest the hunter first: on the circle around the unit, off the line to the tank by
    // 35 to 95 degrees to either side, and where the hunter stands now.
    inline std::vector<TrapSpot> TrapCandidates(float unitX, float unitY, float hunterX, float hunterY, float tankX, float tankY,
                                                float layYd = kTrapLayFromUnitYd, float front = kTrapFrontYd)
    {
        std::vector<TrapSpot> out;
        float const toTank = std::atan2(tankY - unitY, tankX - unitX);
        float const toHunter = std::atan2(hunterY - unitY, hunterX - unitX);
        std::vector<float> bearings{toHunter};
        for (float deg : {35.0f, 55.0f, 75.0f, 95.0f})
            for (float sign : {1.0f, -1.0f})
                bearings.push_back(toTank + sign * deg * 3.14159265f / 180.0f);
        for (float b : bearings)
        {
            TrapSpot s = TrapSpotAt(unitX + std::cos(b) * layYd, unitY + std::sin(b) * layYd, unitX, unitY, front);
            if (s.ok)
                out.push_back(s);
        }
        std::stable_sort(out.begin(), out.end(), [&](TrapSpot const& a, TrapSpot const& b)
                         { return std::hypot(a.layX - hunterX, a.layY - hunterY) < std::hypot(b.layX - hunterX, b.layY - hunterY); });
        return out;
    }

    // The point `back` yards before the end of a way (a list of points x, y, z; the end is where the hunter stands): where a
    // Freezing Arrow is put on the unit's way to the hunter.
    struct WayPoint
    {
        float x = 0.f, y = 0.f, z = 0.f;
    };

    inline bool PointBeforeEnd(std::vector<WayPoint> const& way, float back, WayPoint& out)
    {
        float left = back;
        for (size_t i = way.size(); i-- > 1;)
        {
            WayPoint const& a = way[i - 1];
            WayPoint const& b = way[i];
            float const len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
            if (len > 0.0f && len >= left)
            {
                float const t = (len - left) / len;
                out = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
                return true;
            }
            left -= len;
        }
        return false;
    }

    enum class TrapPhase : uint8_t
    {
        Walk,        // to the lay place
        Lay,         // cast the trap
        StepBack,    // to the waiting place
        Stand,       // wait for the pull
        Shoot,       // the hold goes out: the generic hold machine takes over
        Wait,
        EndNoSpot,   // no place where the trap lies on the unit's way and clear of the rest
        EndNoTrap,   // no trap on the ground in time (the walk, the cooldown, a trap that never came)
        EndExpired,  // the trap lay and is gone, and the pull has not come
        EndReached,  // the unit is at the hunter and not held
    };

    inline char const* ToString(TrapPhase p)
    {
        switch (p)
        {
            case TrapPhase::Walk:      return "walk";
            case TrapPhase::Lay:       return "lay";
            case TrapPhase::StepBack:  return "step_back";
            case TrapPhase::Stand:     return "stand";
            case TrapPhase::Shoot:     return "shoot";
            case TrapPhase::Wait:      return "wait";
            case TrapPhase::EndNoSpot: return "no_spot";
            case TrapPhase::EndNoTrap: return "no_trap";
            case TrapPhase::EndExpired:return "expired";
            case TrapPhase::EndReached:return "reached";
        }
        return "wait";
    }

    struct TrapFacts
    {
        bool spotFound = false;
        bool trapDown = false;         // a trap of the hunter's is on the ground
        bool pullTaken = false;
        bool canLay = true;            // the spell is known, ready and castable
        bool shotCast = false;         // Distracting Shot has gone out (or the hold is on)
        bool auraOn = false;           // the unit is held by the hunter's trap
        bool unitAtHunter = false;     // the unit is within kTrapReachedYd of the hunter
        uint32_t lays = 0;
        uint32_t msSinceIssue = 0;
        float distToLay = 0.f;
        float distToStand = 0.f;
        float distToUnit = 0.f;
        uint32_t msStill = 0;          // the hunter has stood still this long
        uint32_t msAtHunter = 0;       // the unit has been within kTrapReachedYd of the hunter this long
        bool everDown = false;         // a trap of the hunter's has lain on the ground
    };

    // At a place: within kTrapAtSpotYd, or standing still near it where the follow action's own stop distance left it.
    inline bool TrapAtSpot(float dist, uint32_t msStill)
    {
        return dist <= kTrapAtSpotYd || (dist <= kTrapStopYd && msStill >= kTrapStillMs);
    }

    // The shot is made from where the hunter and the unit stand now: in reach, in sight, and the unit's way to the hunter
    // passes the trap.
    inline bool TrapShotGood(float distToUnit, bool lineOfSight, bool wayFound, float trapOffWayYd)
    {
        return distToUnit <= kTrapShotMaxYd && lineOfSight && wayFound && trapOffWayYd <= kTrapOnWayYd;
    }

    // The unit that runs to the hunter on the taunt is kept away from (as a held one is) until it is frozen, reaches the
    // hunter, or the taunt is over.
    inline bool CcRunningKept(bool shotCast, bool frozen, bool atHunter, uint32_t msSinceShot)
    {
        return shotCast && !frozen && !atHunter && msSinceShot < kTrapRunMs;
    }

    inline TrapPhase DecideTrapPhase(TrapFacts const& f)
    {
        if (f.auraOn)
            return TrapPhase::Shoot;
        if (f.shotCast)
        {
            // got through: at the hunter for a while and nothing to freeze it (a late trap may still catch it on its way
            // in), or no trap on the ground any more
            if (f.unitAtHunter && (!f.trapDown || f.msAtHunter >= kTrapReachedMs))
                return TrapPhase::EndReached;
            return TrapPhase::Shoot;
        }
        if (!f.spotFound)
            return TrapPhase::EndNoSpot;
        // the trap lay and is gone before the pull took effect (it lies for 30 seconds): the pull came too late
        if (f.everDown && !f.trapDown && !f.pullTaken)
            return TrapPhase::EndExpired;
        if (f.trapDown)
        {
            if (f.pullTaken)
                return TrapPhase::Shoot;
            return TrapAtSpot(f.distToStand, f.msStill) ? TrapPhase::Stand : TrapPhase::StepBack;
        }
        // no trap on the ground
        if (f.lays >= kTrapMaxLays || f.msSinceIssue >= kTrapPrepMaxMs)
            return TrapPhase::EndNoTrap;
        if (f.pullTaken)  // late: laid where the hunter stands, when the unit is far enough off to run into it
            return f.distToUnit >= kTrapLateMinYd && f.canLay ? TrapPhase::Lay : TrapPhase::Wait;
        if (!TrapAtSpot(f.distToLay, f.msStill))
            return TrapPhase::Walk;
        return f.canLay ? TrapPhase::Lay : TrapPhase::Wait;
    }

    // ---------------------------------------------------------------------------------------
    // Sap as the opening of a pull (AiPlayerbot.DungeonLead.CcSapOpen)
    // ---------------------------------------------------------------------------------------
    //
    // At a pack row, with the party ready and nobody in combat, a rogue goes in stealth to the back of the unit that is
    // worth holding most and saps it (the spell needs no position behind the unit: the way in from behind is for the
    // unit's sight, and the cast is made from melee range, 5 yards). The pull waits in Marking while the Sap is on its way
    // (PullFacts::openerWaiting, bounded by kSapOpenerWaitMs); the opening ends with the Sap, with the first sign of a
    // discovery (the rogue in combat, a unit of the pack in combat or on the rogue, the stealth gone), with the time
    // of the order, or when the unit moves off. The way must be clear: no other unit of the pack near the unit's back
    // or the way, no enemy that is not of the pack near the way (as the follower spacing keeps it), no patrol near the pack.
    constexpr float kSapBackYd = 2.5f;           // the rogue goes to this far behind the unit
    constexpr float kSapCastYd = 4.0f;           // and casts from this near (the spell reaches 5)
    constexpr float kSapPackClearYd = 9.0f;      // another unit of the pack keeps this far from the way and the place
    constexpr float kSapStrangerClearYd = 22.0f; // an enemy that is not of the pack keeps this far from the way (kOtherEnemyYd)
    constexpr float kSapMovedYd = 6.0f;          // the unit that has moved this far from where it was ordered is off
    constexpr uint32_t kSapHeldWindowMs = 8000;  // the rogue is left out of the party's spread this long after the Sap landed

    struct SapSpot
    {
        float x = 0.f, y = 0.f;
    };

    inline SapSpot SapBackSpot(float unitX, float unitY, float orientation)
    {
        return {unitX - std::cos(orientation) * kSapBackYd, unitY - std::sin(orientation) * kSapBackYd};
    }

    enum class SapWay : uint8_t { Clear, PackNear, StrangerNear };

    inline char const* ToString(SapWay w)
    {
        switch (w)
        {
            case SapWay::Clear:        return "clear";
            case SapWay::PackNear:     return "pack_near";
            case SapWay::StrangerNear: return "stranger_near";
        }
        return "clear";
    }

    // The straight way from the rogue to the place behind the unit. `pack` are the other units of the pack, `strangers`
    // the enemies that are not of it and not fighting.
    inline SapWay JudgeSapWay(float rogueX, float rogueY, SapSpot const& spot, std::vector<std::pair<float, float>> const& pack,
                              std::vector<std::pair<float, float>> const& strangers)
    {
        for (auto const& o : pack)
            if (DistanceToSegment2D(o.first, o.second, rogueX, rogueY, spot.x, spot.y) < kSapPackClearYd)
                return SapWay::PackNear;
        for (auto const& o : strangers)
            if (DistanceToSegment2D(o.first, o.second, rogueX, rogueY, spot.x, spot.y) < kSapStrangerClearYd)
                return SapWay::StrangerNear;
        return SapWay::Clear;
    }

    // Whether a pack row is opened with a Sap, and if not why: the answers are the strings of the record.
    enum class SapOpen : uint8_t
    {
        Go,
        NotCovered,   // not a row of a trash pack, or the setting does not cover the dungeon
        SmallPack,
        InCombat,     // somebody fights
        PatrolNear,
        NoRogue,
        NoUnit,       // no unit that may be held (or only the one the tank pulls)
        Verdict,      // the Sap cannot hold the unit (type, rank, level)
        Way,          // the way to the unit is not clear
        UnitMoves,    // the unit walks
    };

    inline char const* ToString(SapOpen v)
    {
        switch (v)
        {
            case SapOpen::Go:         return "go";
            case SapOpen::NotCovered: return "not_covered";
            case SapOpen::SmallPack:  return "small_pack";
            case SapOpen::InCombat:   return "in_combat";
            case SapOpen::PatrolNear: return "patrol_near";
            case SapOpen::NoRogue:    return "no_rogue";
            case SapOpen::NoUnit:     return "no_unit";
            case SapOpen::Verdict:    return "verdict";
            case SapOpen::Way:        return "way";
            case SapOpen::UnitMoves:  return "unit_moves";
        }
        return "go";
    }

    struct SapOpenFacts
    {
        bool covered = false;      // the setting covers the dungeon and the row is a pack row (not a boss)
        uint32_t packSize = 0;
        bool anyFight = false;     // a member of the party fights, or a unit of the pack does
        bool patrolNear = false;
        bool rogue = false;        // a rogue bot that is not the tank, alive, with Sap and Stealth
        bool unit = false;         // a unit that may be held and that is not the pull target
        SapVerdict verdict = SapVerdict::Possible;
        SapWay way = SapWay::Clear;
        bool unitMoves = false;
    };

    inline SapOpen DecideSapOpen(SapOpenFacts const& f)
    {
        if (!f.covered)
            return SapOpen::NotCovered;
        if (f.packSize < kCcOpenMinPack)
            return SapOpen::SmallPack;
        if (f.anyFight)
            return SapOpen::InCombat;
        if (f.patrolNear)
            return SapOpen::PatrolNear;
        if (!f.rogue)
            return SapOpen::NoRogue;
        if (!f.unit)
            return SapOpen::NoUnit;
        if (f.verdict != SapVerdict::Possible)
            return SapOpen::Verdict;
        if (f.way != SapWay::Clear)
            return SapOpen::Way;
        if (f.unitMoves)
            return SapOpen::UnitMoves;
        return SapOpen::Go;
    }

    // What the rogue's tick does with its Sap order, before the hold machine casts it.
    enum class SapPhase : uint8_t
    {
        Stealth,        // cast Stealth (not in stealth yet)
        Approach,       // walk to the place behind the unit
        Cast,           // the hold machine casts the Sap
        EndDiscovered,
        EndNoStealth,   // not in stealth and Stealth cannot be cast
        EndMoved,       // the unit left the place it was ordered at
    };

    inline char const* ToString(SapPhase p)
    {
        switch (p)
        {
            case SapPhase::Stealth:       return "stealth";
            case SapPhase::Approach:      return "approach";
            case SapPhase::Cast:          return "cast";
            case SapPhase::EndDiscovered: return "discovered";
            case SapPhase::EndNoStealth:  return "no_stealth";
            case SapPhase::EndMoved:      return "unit_moved";
        }
        return "cast";
    }

    struct SapTickFacts
    {
        bool stealthOn = false;
        bool everStealthed = false;   // the order saw the rogue in stealth
        bool canStealth = true;
        bool rogueFights = false;     // the rogue is in combat, or a unit of the pack is, or one attacks the rogue
        bool landed = false;
        float distToUnit = 0.f;
        float unitMovedYd = 0.f;      // from where the unit stood when ordered
    };

    inline SapPhase DecideSapPhase(SapTickFacts const& f)
    {
        if (f.landed)
            return SapPhase::Cast;  // the hold machine judges what follows
        if (f.rogueFights || (f.everStealthed && !f.stealthOn))
            return SapPhase::EndDiscovered;
        if (f.unitMovedYd >= kSapMovedYd)
            return SapPhase::EndMoved;
        if (!f.stealthOn)
            return f.canStealth ? SapPhase::Stealth : SapPhase::EndNoStealth;
        return f.distToUnit > kSapCastYd ? SapPhase::Approach : SapPhase::Cast;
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

    // A real player who can resurrect (an alive member of the group on the map with a resurrection spell that is off
    // cooldown) is waited for during the fight and for this long after it, and no longer than kPlayerRezHoldMaxMs after
    // the death: the leader cannot order a player to cast, and he is not always in reach of the corpse.
    constexpr uint32_t kPlayerRezCastWindowMs = 90000;
    constexpr uint32_t kPlayerRezHoldMaxMs = 3u * 60u * 1000u;

    // Whether a session holds a dead bot for a real player's resurrection: a run a player asked for, never a test run, a
    // validation campaign or the unattended canary (bots alone behave as they always did).
    inline bool PlayerRezHoldApplies(bool sessionRequestedByPlayer, bool testMode, bool campaign)
    {
        return sessionRequestedByPlayer && !testMode && !campaign;
    }

    struct RezFacts
    {
        bool resurrecterAlive = false;  // a living party bot with a resurrection spell, on this map
        bool playerResurrecter = false;  // a living real player of the group with one off cooldown, on this map
        bool releaseWord = false;        // the session's player said "release" after this death
        bool partyInCombat = false;
        uint32_t msDead = 0;
        uint32_t msOutOfCombat = 0;  // since the party's last fight ended (0 while in combat)
    };

    // Keep a dead bot from releasing while someone can still resurrect it in place: during the
    // fight (bounded by kRezHoldMaxMs) and for kRezCastWindowMs after it.
    inline bool HoldRelease(RezFacts const& f)
    {
        if (f.releaseWord)
            return false;
        if (f.playerResurrecter && f.msDead < kPlayerRezHoldMaxMs &&
            (f.partyInCombat || f.msOutOfCombat < kPlayerRezCastWindowMs))
            return true;
        if (!f.resurrecterAlive || f.msDead >= kRezHoldMaxMs)
            return false;
        return f.partyInCombat || f.msOutOfCombat < kRezCastWindowMs;
    }

    // The release word of the session's player counts for the bots that were dead when he said it (`wordTs` is when,
    // 0 = never; `diedTs` the death; wrap-safe like the game's clock).
    inline bool ReleaseWordAfterDeath(uint32_t wordTs, uint32_t diedTs)
    {
        return wordTs != 0 && uint32_t(wordTs - diedTs) < 0x80000000u;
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

    // The slots held in all: the running sessions, the parties still assembling or waiting in the finder, and the solo
    // queue fills of real players. The budget of the test bots counts all three (a fill holds bots); what asks whether a
    // test or canary session is running (the start of a validation campaign or a scan) does not count the fills: they are
    // a real player's own queue, no session of the tests, and a campaign may start with one going.
    inline uint32_t CanarySlotsHeld(uint32_t sessions, uint32_t pendingParties, uint32_t queueFills, bool withQueueFills)
    {
        return sessions + pendingParties + (withQueueFills ? queueFills : 0u);
    }

    // The autostart of a campaign or a scan waits for what stands in its way (a test session, a scan, a campaign, a fill
    // is not one) instead of giving up at the first try: it tries again every kAutostartRetryMs and gives up after
    // kAutostartGiveUpMs from the first try.
    constexpr uint32_t kAutostartRetryMs = 30 * 1000;
    constexpr uint32_t kAutostartGiveUpMs = 15 * 60 * 1000;
    enum class AutostartStep { Try, Wait, GiveUp };
    inline AutostartStep JudgeAutostart(bool triedBefore, uint32_t sinceFirstTryMs, uint32_t sinceLastTryMs)
    {
        if (!triedBefore)
            return AutostartStep::Try;
        if (sinceFirstTryMs >= kAutostartGiveUpMs)
            return AutostartStep::GiveUp;
        return sinceLastTryMs >= kAutostartRetryMs ? AutostartStep::Try : AutostartStep::Wait;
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
    // strategy in the non-combat and combat engines, the pull strategy ("dungeon lead pull") and the mark
    // strategy ("mark rti") it switches on, and the dead engine's run back. What a session switched
    // off ("loot", "rpg", ...) cannot be told from what the bot had off before, and the combat
    // strategy "cc" is a stock one: both stay as they are. Used with StrategyDelta, so only what the
    // bot actually has is named.
    inline std::vector<OwnedStrategy> const& OrphanNonCombatStrips()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", false}, {"dungeon lead pull", false}, {"dungeon lead cc", false},
                                                      {"dungeon lead pet", false}};
        return v;
    }
    inline std::vector<OwnedStrategy> const& OrphanCombatStrips()
    {
        static std::vector<OwnedStrategy> const v = {{"dungeon lead", false}, {"mark rti", false}, {"dungeon lead cc", false},
                                                      {"dungeon lead cc hold", false}, {"dungeon lead interrupt", false},
                                                      {"dungeon lead pet", false}};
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

    // ---------------------------------------------------------------------------------------
    // A living bot of a session is teleported out of its dungeon
    // ---------------------------------------------------------------------------------------
    //
    // Another system's teleport out of the dungeon is cancelled once: a bot must not be moved out of
    // a run by a stray order. Two things are never cancelled:
    //  - the core's own reset of the instance. The core takes every unbound player out of the
    //    instance (a teleport to the nearest graveyard), drops the instance's save, and then orders
    //    every player still in the map out to its homebind in every map update until the map is
    //    empty - and while it is not empty the map is not updated at all. A cancel therefore freezes
    //    the whole party for good. The reset shows as a map that is alive without its instance save
    //    (the core keeps the save of a live map for as long as the map exists, so nothing else
    //    removes it).
    //  - a teleport that the core orders again and again. A cancel that is repeated every tick is a
    //    frozen run. After kTeleportCancelLimit cancels in a row (each within kTeleportRepeatGapMs of
    //    the one before) the next one is let through. A teleport retried with longer gaps is still
    //    cancelled each time.
    // Either way the session ends, with its own failure reason (ForcedExit).
    constexpr uint32_t kTeleportRepeatGapMs = 2000;
    constexpr uint32_t kTeleportCancelLimit = 5;

    // The map is a dungeon whose instance save is gone: the core reset it.
    inline bool InstanceWasReset(bool dungeonMap, bool instanceSaveExists)
    {
        return dungeonMap && !instanceSaveExists;
    }

    // How many cancels in a row the bot has, given how many it had and how long ago the last one was.
    inline uint32_t CancelsInRow(uint32_t cancelsSoFar, uint32_t msSinceLastCancel)
    {
        return cancelsSoFar > 0 && msSinceLastCancel < kTeleportRepeatGapMs ? cancelsSoFar : 0;
    }

    enum class SessionTeleport : uint8_t
    {
        Cancel,
        AllowInstanceReset,  // let it through; the session ends as instance_reset
        AllowRepeated,       // let it through; the session ends as teleport_repeated
    };

    struct SessionTeleportFacts
    {
        bool instanceReset = false;  // InstanceWasReset
        uint32_t cancelsInRow = 0;   // CancelsInRow, before this teleport
    };

    inline SessionTeleport DecideSessionTeleport(SessionTeleportFacts const& f)
    {
        if (f.instanceReset)
            return SessionTeleport::AllowInstanceReset;
        return f.cancelsInRow >= kTeleportCancelLimit ? SessionTeleport::AllowRepeated : SessionTeleport::Cancel;
    }

    // Why a session is ended from outside: noted when the teleport is let through, read when the
    // session is closed out.
    enum class ForcedExit : uint8_t
    {
        None,
        InstanceReset,
        TeleportRepeated,
    };

    // What the close-out of a noted forced exit does: nothing without a note; only forget the note
    // when the run has its result already (a run held at its end, a stop that came first); else end
    // the run with the forced exit as its reason.
    enum class ForcedExitStep : uint8_t
    {
        Nothing,
        Forget,
        End,
    };

    inline ForcedExitStep DecideForcedExit(ForcedExit noted, bool resultWritten)
    {
        if (noted == ForcedExit::None)
            return ForcedExitStep::Nothing;
        return resultWritten ? ForcedExitStep::Forget : ForcedExitStep::End;
    }

    // The first note of a session stands: a second bot's teleport in the same tick does not replace
    // it, and an instance reset is not hidden by a repeated teleport noted before it.
    inline ForcedExit MergeForcedExit(ForcedExit noted, ForcedExit incoming)
    {
        if (noted == ForcedExit::None || (noted == ForcedExit::TeleportRepeated && incoming == ForcedExit::InstanceReset))
            return incoming;
        return noted;
    }

    // The words a real player's party hears (one line in party chat); empty when the party has no
    // real player: bots and test parties are told nothing.
    inline std::string ForcedExitSay(ForcedExit why, bool realPlayerInParty)
    {
        if (!realPlayerInParty)
            return std::string();
        switch (why)
        {
            case ForcedExit::InstanceReset:
                return "Dungeon lead: the server reset this instance, so the run ends here";
            case ForcedExit::TeleportRepeated:
                return "Dungeon lead: something keeps moving the party out of the dungeon, so the run ends here";
            case ForcedExit::None:
                break;
        }
        return std::string();
    }
}

#endif
