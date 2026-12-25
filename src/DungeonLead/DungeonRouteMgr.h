/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef PLAYERBOTS_DUNGEONROUTEMGR_H
#define PLAYERBOTS_DUNGEONROUTEMGR_H

#include "DungeonExtraPack.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteTypes.h"
#include "Common.h"
#include "ObjectGuid.h"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// One step of a hand-authored dungeon route (table playerbots_dungeon_route).
struct DungeonRouteStep
{
    uint32 step = 0;
    DungeonRouteKind kind = DungeonRouteKind::Unknown;
    std::string boss;
    uint32 entry = 0;
    float x = 0.f, y = 0.f, z = 0.f;
    std::string note;
    // Door rows: the world gameobject spawn at (x, y, z), resolved once at load; 0 = none found.
    // Lets a door that is gone be told apart from bad data (WalkDoorStep).
    uint32 doorSpawnId = 0;
    // Spawn points of the row's creature, the row's own first and the rest nearest first, resolved
    // once at load: for a boss with several (a pooled spawn, one alive per instance), and for an
    // optional named mob with at most a few (to tell whether it is in the instance at all).
    // Empty otherwise.
    struct SpawnSpot
    {
        uint32 spawnId;
        float x, y, z;
    };
    std::vector<SpawnSpot> spawnSpots;
    // Boss rows: the bit of the instance's completed-encounter mask that is this boss's credit
    // (DungeonEncounter's encounterIndex), resolved once at load from the row's entry or its note's
    // `encounter=` token; -1 = the instance has no state for it. See DungeonLeadKernel::DecideBossState.
    int8 encounterBit = -1;
    // Every static spawn of the row's creature on its map (a boss has a few at most), resolved at
    // load: whether one of them is alive tells a done boss from a boss that came back. Empty for a
    // boss that is summoned.
    std::vector<uint32> bossSpawnIds;
    // Boss, required, optional (not path anchors), event and heroic_only rows: the spot named by `stand=<x>/<y>/<z>` in the note, where the party
    // holds this step's fight (DungeonLeadKernel::ParseStandNote). Parsed once at load.
    bool hasStand = false;
    float standX = 0.f, standY = 0.f, standZ = 0.f;
    // Boss, required and event rows: the creature entries named by `first=<entry>[/<entry>...]` in the
    // note, which the party kills before the row's own unit while they live and are in the fight
    // (DungeonLeadKernel::ParseFirstNote). Parsed once at load; empty = none.
    std::vector<uint32_t> killFirst;
    // With a stand spot: `fight=spot` in the note, the tank and the melee stay at it (DungeonLeadKernel::ParseFightNote).
    bool fightAtSpot = false;
    // Path anchor rows: the zone named by `near=<x>/<y>/<z>/<r>` in the note, the only place the row is walked
    // from (DungeonLeadKernel::ParseNearNote). Parsed once at load.
    bool hasNear = false;
    float nearX = 0.f, nearY = 0.f, nearZ = 0.f, nearR = 0.f;
    // A path anchor row that is an authored jump: the row's position is the take-off and `drop=<x>/<y>/<z>` in
    // the note the landing (DungeonLeadKernel::ParseDropNote). Parsed once at load.
    bool hasDrop = false;
    float dropX = 0.f, dropY = 0.f, dropZ = 0.f;
    // A row for one faction: `team=alliance` / `team=horde` in the note (DungeonLeadKernel::ParseTeamNote). For a party
    // of the other faction the row is passed at once (its unit does not exist for that party). Parsed once at load.
    DungeonLeadKernel::TeamNoteKind team = DungeonLeadKernel::TeamNoteKind::None;

    bool HasPosition() const { return entry != 0 && !(x == 0.f && y == 0.f && z == 0.f); }
    bool IsWalkable() const
    {
        return HasPosition() && (kind == DungeonRouteKind::Boss || kind == DungeonRouteKind::Optional ||
                                  kind == DungeonRouteKind::Required || kind == DungeonRouteKind::HeroicOnly ||
                                  kind == DungeonRouteKind::Event || kind == DungeonRouteKind::Door ||
                                  kind == DungeonRouteKind::Use || kind == DungeonRouteKind::Talk);
    }
    // A door row with a position names its game object (entry = gameobject entry, not a creature).
    bool IsDoorObject() const { return kind == DungeonRouteKind::Door; }
    // Steps whose entry is not a creature to kill (a game object, or an NPC to talk to): no pack,
    // no kill memory.
    bool IsInteractionStep() const
    {
        return kind == DungeonRouteKind::Door || kind == DungeonRouteKind::Use || kind == DungeonRouteKind::Talk;
    }

    // Policy boundary for "must this be satisfied for the run to count as Complete rather than
    // Partial" - kept as one named function instead of repeating a kind check at every call site.
    //
    // Derived from Requirement(), so the two agree by construction: whichever kinds Requirement()
    // calls Required or Boss are exactly the kinds IsMandatory() reports true for - including
    // Door/Use/Talk rows ("nothing past it is reachable"), which DungeonLead::FailObjective retries
    // and aborts on. A route with a resolved boss plus an unresolved required door therefore cannot
    // report Complete without ever attempting the door. Requirement() already carries the
    // path-anchor exemption (entry==kPathAnchorEntry is always Optional regardless of kind).
    bool IsMandatory() const { return Requirement() != DungeonObjectiveRequirement::Optional; }

    // entry=1 is AzerothCore's "Waypoint (Only GM can see it)" creature template - never real
    // gameplay content, only used here as a dummy entry for a pure navigation anchor (e.g. bridge
    // waypoints, kind=Optional). Without this distinction AiPlayerbot.DungeonLead.SkipOptional=1
    // would delete the anchors some routes need just to be walkable at all, reintroducing the
    // direct NOPATH hops they exist to prevent - see the skip condition in
    // DungeonLeadNextAction::Execute.
    bool IsPathAnchor() const { return entry == kPathAnchorEntry; }

    // What the leader goes there to do (see DungeonRouteTypes.h) - derived, not stored.
    DungeonRouteNodeType NodeType() const { return ClassifyRouteStep(kind, entry); }
    // Whether it may be skipped if it can't be completed (DungeonLead::FailObjective).
    DungeonObjectiveRequirement Requirement() const { return ClassifyRequirement(kind, entry); }
};

// Run-level outcome. Only Running/Complete/Partial are produced by the current engine;
// Blocked/Failed/Aborted are reserved and not populated yet.
enum class DungeonRunOutcome : uint8
{
    Running,
    Complete,
    Partial,
    Blocked,
    Failed,
    Aborted
};

enum class DungeonFailureDomain : uint8
{
    None,
    Navigation,
    PartyCoordination,
    PullPlanning,
    Combat,
    Encounter,
    Recovery,
    Infrastructure
};

enum class DungeonFailureReason : uint8
{
    None,
    PathFailed,
    ObjectiveTimeout,
    BossEvade,
    PartyWipe,
    PlayerMissing,
    UnsupportedEvent,
    InternalInvariant,
    // A mandatory-by-kind row (boss/required/door/use/talk) has no resolved position -
    // invalid/unresolved route data, not a live-run failure. See FailObjective's call site in the
    // step-advance skip loop (DungeonLeadNextAction::Execute).
    RouteDataInvalid,
    // No event and no leader movement for DungeonLeadKernel::kSessionStallMs (liveness rule).
    SessionStalled,
    // The leader bot left the world mid-run (logged out, or out of the world past the limit):
    // the session is closed out from the guard pass, with no AI left to stop it.
    LeaderDisconnected,
    // A party bot was brought to the leader again and again (DungeonLeadKernel::StragglerLimitHit):
    // the party cannot be kept together.
    StragglerLimit,
    // A recovery ran out its windows on a bot's reason (a straggler, a lost or dead member, a wait
    // for a bot's mana or health): no player is missing. See DungeonLeadKernel::RecoveryFailureFor.
    RecoveryTimeout,
    // A directly formed validation party was asked to run a dungeon on one difficulty and its
    // instance came up on another: the run ends at once (DungeonLeadKernel::VerifyDungeonDifficulty).
    DifficultyMismatch,
    // The core reset the instance under a running party (the daily reset of heroic dungeons) and took
    // everyone out: nothing the party did or failed to do. The run is left out of the figures.
    InstanceReset,
    // A teleport out of the dungeon came again and again after it was cancelled
    // (DungeonLeadKernel::kTeleportCancelLimit) and was let through.
    TeleportRepeated,
    // A validation run whose members did not fit the tier it was sent in for (their level, or their gear outside the
    // gear band): the run ends at once and is left out of the figures (DungeonLeadKernel::FitReasons).
    SetupMismatch
};

char const* ToString(DungeonRunOutcome v);
char const* ToString(DungeonFailureDomain v);
char const* ToString(DungeonFailureReason v);

// Who/what asked for this session - lets the reconciliation loop, logging, and the CSV all tell a
// human-requested run apart from one the AutoBot Canary controller started on its own (see
// DungeonLeadCanary.h). Manual is the only origin that existed before the canary controller;
// nothing about Manual's behavior changes because this enum exists.
enum class DungeonLeadSessionOrigin : uint8
{
    Manual,      // "startdungeon" chat command, requested by a real player
    AutoCanary,  // AutoBot Canary controller - unattended, config-gated, off by default
    Queue,       // a dungeon-finder group with a real player (AiPlayerbot.DungeonLead.QueueAutoStart)
};

char const* ToString(DungeonLeadSessionOrigin v);


struct DungeonRoute
{
    uint32 lfgId = 0;
    uint32 mapId = 0;
    uint32 difficulty = 0;
    std::string name;
    std::vector<DungeonRouteStep> steps;

    // A route with no mandatory step at all (only optional/event/door/skip rows) would report
    // Complete having done no movement or combat. Used at the terminal-outcome call site to
    // downgrade that case to Blocked instead of Complete: a route that structurally could never
    // prove anything. It does not verify an *optional* step's own claimed completion.
    bool HasAnyMandatory() const
    {
        for (DungeonRouteStep const& s : steps)
            if (s.IsMandatory())
                return true;
        return false;
    }

    // What the route models of its dungeon, and the rows it does not.
    std::vector<std::string> UnmodeledSteps() const
    {
        std::vector<std::string> out;
        for (DungeonRouteStep const& s : steps)
            if (UnmodeledContent(s.kind, s.HasPosition()))
                out.push_back(s.boss);
        return out;
    }
    DungeonRouteScope Scope() const
    {
        return ClassifyRouteScope(HasAnyMandatory(), uint32_t(UnmodeledSteps().size()));
    }

    // The route's authored jump (at most one is used), or null: the step that goes down by a jump.
    DungeonRouteStep const* JumpStep() const
    {
        for (DungeonRouteStep const& s : steps)
            if (s.hasDrop)
                return &s;
        return nullptr;
    }

    // First walkable step - the fallback entrance when the map has no entrance teleport (see
    // DungeonRouteMgr::GetEntrance). Note it is usually the first boss/pack, not a safe spot.
    DungeonRouteStep const* RecoveryPoint() const
    {
        for (DungeonRouteStep const& s : steps)
            if (s.IsWalkable())
                return &s;
        return nullptr;
    }
};

// A follower's formation/strategy set as it was right before "startdungeon" touched it, so
// "stopdungeon" can restore it exactly instead of applying a generic default (chaos formation,
// whatever strategies happen to be left over from dungeon-lead's own +/- deltas).
struct DungeonLeadMemberSnapshot
{
    ObjectGuid guid;
    std::string formation;
    std::vector<std::string> nonCombatStrategies;
    std::vector<std::string> combatStrategies;
    std::vector<std::string> deadStrategies;
};

// One party bot on its way back (DungeonLead::RunBackMembers): a dead bot held for a resurrection
// in place, a ghost walking from the graveyard to the portal, or a living bot walking to the party
// (after a revival at the entrance, or a straggler).
struct DungeonRunBackEntry
{
    DungeonLeadKernel::RunBackPhase phase = DungeonLeadKernel::RunBackPhase::None;
    bool straggler = false;   // a living straggler's walk order, not a death
    bool cutOff = false;      // ... given for a member cut off from the leader (DungeonLeadKernel::CutOffWalkDone ends it)
    uint32 wayTs = 0;         // its way to the leader, measured for that test (without sight only), when
    float way = -1.f;
    bool teleported = false;  // the fallback brought it
    bool toLeader = false;    // ... to the leader (not to the entrance)
    bool dead = false;        // the bot is dead (a ghost included); the time-since-death bound is for these
    bool gaveUp = false;      // dead past every bound of its own: no longer held for (until it is alive)
    uint32 diedTs = 0;        // death (or the straggler's walk order)
    uint32 walkTs = 0;        // current walk started
    uint32 progressTs = 0;    // last time it came kWalkProgressYd closer
    uint32 limitMs = 0;
    float bestDist = -1.f;
    bool pathFound = true;
    // A bot walking back after a death that fights beyond the hard range of the leader: the party
    // does not wait in combat for it, for kRejoinFightApartMaxMs from the first such fight
    // (RejoinerFightsApart); `apartSpent` = that time is used up.
    uint32 apartTs = 0;
    bool apartOn = false;
    bool apartSpent = false;
    uint32 retryTs = 0;       // last release or teleport attempt (retried at most every few seconds)
    uint32 rezOrderTs = 0;    // last order to the party's resurrecter (0 = none)
    bool rezOrdered = false;  // an order was given (and recorded)
    bool rezNoted = false;    // the `rez_order` event of this death was written
    bool rezTold = false;     // the bot said in party chat that it waits for a resurrection
    DungeonLeadKernel::RezOrderWhy rezWhy = DungeonLeadKernel::RezOrderWhy::PartyInCombat;  // last answer
    uint32 lastPathType = 0;  // PathGenerator type of the last leg searched (diagnostics)
    uint32 legs = 0;          // legs walked
    uint32 pauseTs = 0;       // last pass the walk was held up by a combat flag no enemy backs (0 = not held)
    uint32 pausedMs = 0;      // how long it has been held up so (DungeonLeadKernel::kRunBackPauseCapMs)
    bool viaJump = false;     // the walk goes to the take-off of the route's authored jump (the leader is below it)
    std::vector<int64_t> explored;  // the ground a ghost's walk to the portal has covered (DungeonLeadKernel::WalkExplores)
};

// Deaths of one bot on its way back to the party (DungeonLeadKernel::CountRejoinDeath).
struct DungeonRejoinDeaths
{
    uint8 count = 0;
    uint32 lastTs = 0;  // the last such death
};

// Per-bot progress through a route (kept here instead of an AI value to survive strategy resets).
//
// Split into two groups on purpose: route-progress fields are cleared by ResetRouteProgress()
// (a fresh ResolveRoute() after entering a new instance, or "startdungeon reset"), while session
// fields survive that and are only cleared by a full Reset() (a real "startdungeon"/"stopdungeon").
struct DungeonLeadState
{
    // --- route progress: cleared by ResetRouteProgress() ---
    uint32 lfgId = 0;
    uint32 mapId = 0;
    uint32 instanceId = 0;
    uint32 stepIndex = 0;
    uint32 stuckTs = 0;
    uint32 stuckAttempts = 0;
    float bestDist = 0.f;
    // The walk's stuck measurement across an interruption (DungeonLeadKernel::DecideWalkClockAtTravel):
    // when the brain last left Travelling, and whether a creature of a fight died since the measurement
    // began.
    uint32 walkLeftTs = 0;
    bool walkKillSeen = false;
    // Last spot the route walk made real progress from, and whether the current step already used
    // its one move back there (MoveRouteTo: a leader left somewhere with no path at all).
    bool lastGoodSet = false;
    float lastGoodX = 0.f, lastGoodY = 0.f, lastGoodZ = 0.f;
    bool unstuckUsed = false;
    // Drop handling (MoveRouteTo): a jump in flight from the ledge to a landing point below, the
    // attempts on the current step, the last refused verdict (logged once), and the last landed drop
    // for the members to follow (DungeonLead::FollowDrop).
    bool dropJumping = false;
    uint32 dropJumpTs = 0;
    uint8 dropAttempts = 0;
    uint8 dropLastRefused = 0;
    float dropFromX = 0.f, dropFromY = 0.f, dropFromZ = 0.f;
    float dropToX = 0.f, dropToY = 0.f, dropToZ = 0.f;
    uint32 dropDoneTs = 0;
    uint32 dropProbeTs = 0;
    uint8 dropProbeOffset = 0;  // first bearing of the next ledge probe
    // The walk stands where the mesh ends with no way on (DungeonLeadKernel::DecideMeshEnd): since when.
    uint32 meshEndTs = 0;
    // the last spot the leader had a whole path to an objective from (PocketRescueDue)
    bool wayRefValid = false;
    float wayRefX = 0.0f, wayRefY = 0.0f, wayRefZ = 0.0f;
    uint8 pocketRescues = 0;
    // An authored jump step (DungeonLeadKernel::JumpPhase, DungeonLead::TickJumpStep): where it stands, since when, the
    // last take-off, since when the jumper whose turn it is has been waited for, whether the real players were told in chat,
    // whether a real player went first, and who went (take-off getMSTime(); 0 = passed over).
    DungeonLeadKernel::JumpPhase jumpPhase = DungeonLeadKernel::JumpPhase::None;
    uint32 jumpPhaseTs = 0;
    uint32 jumpLastTs = 0;
    ObjectGuid jumpLastGuid;
    uint32 jumpTurnTs = 0;
    bool jumpTold = false;
    bool jumpPlayerFirst = false;
    bool jumpHealerTold = false;  // the player who is the only healer was told the bots follow him (once per run)
    bool jumpMarkerTold = false;  // the leader holds at the hole for a real player who has not jumped (said once)
    std::vector<std::pair<ObjectGuid, uint32>> jumpSent;
    void ResetJump()
    {
        jumpPhase = DungeonLeadKernel::JumpPhase::None;
        jumpPhaseTs = jumpLastTs = jumpTurnTs = 0;
        jumpLastGuid = ObjectGuid::Empty;
        jumpTold = jumpPlayerFirst = jumpMarkerTold = false;
        jumpSent.clear();
    }
    std::vector<std::pair<ObjectGuid, uint32>> dropMembersSent;  // member, getMSTime() of its jump (0: landed)
    // use/talk steps: time spent waiting at the step for its event (route walk ticks only), and
    // the last gossip attempt.
    uint32 eventWaitMs = 0;
    uint32 eventWaitLastTs = 0;
    DungeonLeadKernel::EventHoldClock eventHold;  // the event of an event step that someone else started (StepEventHold)
    bool eventHoldEndTold = false;                 // the end of the hold was said
    uint32 talkTriedTs = 0;
    // where the talk step's NPC was last seen and since when it hasn't moved
    float talkNpcX = 0.f, talkNpcY = 0.f;
    uint32 talkNpcStillSince = 0;
    bool talkGoneTold = false;  // the talk step's wait for an NPC that is not alive was reported
    uint8 useAttempts = 0;  // a chest use step: attempts made, and when the last one was
    uint32 useAttemptTs = 0;
    uint32 talkGoneAtSpotMs = 0;  // time at the spot of a talk NPC that is not there (DungeonLeadKernel::kTalkMissingMaxMs)
    uint32 talkGoneLastTs = 0;
    bool talkSeen = false;  // the step's NPC was found in this round, and where (talkSeenX/Y/Z)
    float talkSeenX = 0.f, talkSeenY = 0.f, talkSeenZ = 0.f;
    // The use/talk action (cast/Use/gossip select) was issued for the current step and we
    // are now waiting for its real effect to be observed, not re-issuing it every tick. Cleared by
    // ResetStepState()/AdvanceStep() like every other per-step field.
    bool interactionIssued = false;
    // Scripted area triggers already fired for this instance run (DungeonLead::FireAreaTriggers).
    std::unordered_set<uint32> firedAreaTriggers;
    uint32 lastPathLogTs = 0;  // throttle for the "pathing" telemetry line in MoveRouteTo():
                                // one line per ~3 s per bot (position/target/distance/path
                                // type) to both LOG_INFO and RecordEvent, so the walking trace is
                                // visible, not just milestone events (reached/stuck/mark).
    bool noRouteTold = false;
    bool doneTold = false;
    // The route's end asked from the guard pass (DungeonLead::CheckRouteEnd): since when no mandatory
    // step is left (0 = one is), the time the party was held from walking since then, the last pass.
    DungeonLeadKernel::RouteEndClock routeEnd;
    uint32 lastWaitLogTs = 0;
    // The session's player is dead within the leash and the party holds for it (HoldForPlayer): read
    // by the strategy's multiplier, which keeps the leader from following the corpse.
    bool playerHold = false;
    uint32 playerHoldSince = 0;
    uint32 playerHoldTellTs = 0;   // the last time the party said why it waits
    bool playerHoldTold = false;   // ... and whether that was for this hold
    // Party chat of the session's player (DungeonLead::StepPartyChat): the hold "oom" starts (the
    // readiness reads it through DungeonPartyState), the time of the last pass, when the party last
    // said something about the hold; the wait of a bot healer that drinks and when it last said so.
    DungeonLeadKernel::PlayerRestHold playerRest;
    uint32 partyChatStepTs = 0;
    uint32 playerRestTellTs = 0;
    DungeonLeadKernel::HealerDrinkWait healerDrink;
    // The hold at the start of a run (and after a wipe recovery) for the party's buffs (DungeonLeadKernel::BuffUpHold,
    // DungeonLeadBrain::ArmBuffUp): the clock, the time of its last pass, and what the last pass saw of the
    // members' auras (the hash of the friendly buffs from party members and since when it is known).
    DungeonLeadKernel::BuffUpHold buffUp;
    uint32 buffUpStepTs = 0;
    uint32 buffUpAuraSig = 0;
    bool buffUpAuraSigSeen = false;
    std::vector<std::pair<std::string, uint32>> chatRejectTs;  // "word/reason" -> when a refused word was last recorded
    uint32 healerDrinkTellTs = 0;
    // Damage dealer bots held for their mana (DungeonLeadKernel::DpsManaLow): bot -> how long the party waited for it (an entry ends
    // when the bot sits, has its mana or is in a fight, and its clock runs only while the wait is its mana); the player's `ready` for his own mana wait, until his mana is back or a fight begins.
    std::map<uint64, std::pair<uint32, uint32>> dpsGateWaited;  // bot -> (ms the party waited for it, time of the last look)
    bool playerManaReady = false;
    std::map<uint64, uint32> drinkOrderTs;  // bot -> when it was last told to drink (the hold for a damage dealer's mana)
    uint32 rezReleaseTs = 0;  // the session's player said "release" (0 = never): the dead bots held for a resurrection let go
    uint32 playerResourceSince = 0;  // since when the party waits for a real player's drink, health or mana (0 = it does not)
    DungeonLeadKernel::StillClock masterStill;  // how long the player we wait for has stood still
    bool masterWait = false;         // waiting for a real player who is too far (DungeonLeadKernel::MasterWaitNext)
    bool farFromMasterTold = false;  // one-shot "We're waiting for you!" until the player catches up
    // The water hold (DungeonLeadKernel::WaterHoldNext): on while the real player is in the water out of reach, since when, when the
    // leader was last sent out of the water, and the hold's last event (so that the record is made once per hold).
    bool waterHold = false;
    uint32 waterHoldSinceTs = 0;     // the last change of the hold (on or off), 0 = none yet
    uint32 waterHoldExitTs = 0;
    uint32 waterHoldNoGroundTs = 0;  // the last no_ground record
    uint32 farFromMasterTellTs = 0;  // the last "waiting for you" in party chat
    std::string spreadOffenderTold;  // name of the last bot we pinged about for a too-spread group, "" if none
    int32 announcedStep = -1;        // one-shot "heading to X" per step, not spammed every tick
    uint8 spotIndex = 0;             // which of the step's spawnSpots the walk is on (0 = the row's)
    bool arrivedTold = false;        // one-shot "reached X" - doesn't by itself advance the route
    uint32 arrivedTs = 0;            // when arrivedTold was set; used to give up if nothing is ever found there
    uint32 packId = 0;               // DungeonPack::id of the pack being worked on (0 = none)
    uint32 packFallenTold = 0;       // pack whose unit that dropped off its floor was reported (pack_unit_fallen)
    uint32 packFarTold = 0;          // pack whose ignored far group was reported (pack_far_unit_ignored)
    DungeonLeadKernel::PackState packState = DungeonLeadKernel::PackState::Unknown;
    std::vector<ObjectGuid> packLocked;  // the pack's members, locked when it first engaged
    uint32 packResolutionKey = 0;        // last logged resolution (debug telemetry on change)
    DungeonLeadKernel::PullState pullState = DungeonLeadKernel::PullState::None;  // DungeonPullController
    uint32 pullStateTs = 0;          // getMSTime() of the last pull state change
    uint8 pullAttempts = 0;          // pulls initiated on the current pack
    bool pullOrderRefused = false;   // upstream's Attack() refused the current attempt's order
    bool pullOrderGiven = false;     // the order of the current Initiating try has been given (a bear tank's waits for its form)
    DungeonLeadKernel::OpenerWait openerWait;  // the wait in Marking for a Sap or a trap (pull_start tells it)
    uint32 openerWaitMs = 0;         // how long that wait took, once it has ended
    bool openerWaitRanOut = false;   // that wait ended with the opener still live (the bound ended it)
    uint32 pullFormSince = 0;        // since when a bear tank has been asked into its form for this try
    uint32 walkFormTs = 0;           // last shift of a bear tank back into its form on the walk (TankFormOnWalk)
    uint32 walkFormShifts = 0;       // such shifts since the last fight began (fight_started tells them)
    uint32 idleForm = 0;             // the leader's form as of the last pass without a fight (fight_started tells it)
    uint32 pullNoSightSince = 0;     // leader standing still in pull range without sight of the target
    uint32 pullPatrolSince = 0;      // first wait for a patrol on the current pack (bounds the waits)
    DungeonLeadKernel::ScriptHold scriptHold;  // the bound of the hold on a scripted boss that feigns death (ScriptHoldPass)
    uint32 pullStopSince = 0;        // walk stopped in pull range, waiting for the controller (StopForPull)
    uint8 pullFights = 0;            // fights in which the pack itself engaged and survived (resets)
    bool pullPackFought = false;     // the pack itself engaged during the current fight
    // The tank opens a boss fight (DungeonLeadKernel::DecideBossOpen): when the pull order was given for
    // the current boss row, since when the leader is in combat with a unit of it, and since when the
    // party's hold has lasted (0 = none of them).
    uint32 bossOpenOrderTs = 0;
    uint32 bossOpenLeaderSince = 0;
    uint32 bossOpenHeldSince = 0;
    // The leader waits for the controller's pull (DungeonLeadKernel::DecideLeaderHold): since when its own
    // opening actions have been set aside (0 = no hold) and for which row, since when the party has been
    // ready with the target in range and no order, and whether the hold was released for good for this
    // pull (a row with no stand spot).
    uint32 leaderHoldSince = 0;
    std::vector<uint64> holdPack;  // the pack the holds of the row cover (DungeonLeadKernel::HoldPackLooksUp) ...
    uint32 holdPackId = 0;         // ... and which row it is for
    bool pullMemberFights = false;  // a member fights something where the leader is held: our marks are off
    uint32 leaderHoldPackId = 0;  // the row the hold of leaderHoldSince is for
    uint32 leaderHoldReadySince = 0;
    bool leaderHoldReleased = false;
    bool leaderHoldStand = false;
    bool leaderHoldBoss = false;
    std::string leaderHoldName;
    // The look at where the leader stands after the controller's pull order (pull_stay): when the order
    // was given (0 = none to look at), where, the farthest the leader was seen from there since, and what
    // the order was.
    uint32 openerTs = 0;
    float openerX = 0.f, openerY = 0.f, openerZ = 0.f;
    float openerMaxDist = 0.f;
    bool openerAccepted = false;
    std::string openerHow;
    std::string openerName;
    // The pause after a fight held for a hurt member (a heroic dungeon, DungeonLeadKernel::
    // PostCombatPauseMs): since when (0 = no hold), and the lowest health % the party began it with.
    uint32 restHeldSince = 0;
    float restStartHealthPct = 100.f;
    // ... and whether it was held for a member that bleeds out (DungeonLeadKernel::BleedRestHold): now, and at any
    // time of this rest.
    bool restBleed = false;
    bool restBleedSeen = false;
    // Combat anchor: where the current fight began (set by DungeonLeadBrain at the start of every
    // fight, cleared once the session walks on). The tank does not chase a target beyond the leash
    // radius of it, nor a mob beating a party member beyond PickupRadius (DungeonLeadKernel::ChaseAllowed).
    bool anchorSet = false;
    uint32 anchorFightId = 0;  // the fight (fightId) the anchor was taken for; 0 = not opened yet
    float anchorX = 0.f, anchorY = 0.f, anchorZ = 0.f;
    float anchorRadius = 0.f;  // leash for this anchor; 0 = CombatLeashRadius
    // Current pack is a boss (set by the pull controller): its strategy and whether it is engaged
    bool bossPackCurrent = false;
    bool bossEngaged = false;
    float bossTankX = 0.f, bossTankY = 0.f, bossTankZ = 0.f, bossLeash = 0.f;
    // Current pack has a stand spot (set by the pull controller, like the boss facts above): the spot,
    // how far the pack's unit stands from it (-1 = not seen) and whether the party waits for that unit
    // because it cannot be attacked (DungeonLeadKernel::StandHoldsParty).
    bool standCurrent = false;
    bool standHold = false;
    float standX = 0.f, standY = 0.f, standZ = 0.f, standUnitYd = -1.f;
    // The leader's hold at the spot is bounded (DungeonLeadKernel::AdvanceStandIdle): time at the spot
    // with nothing under way, when it was last counted, and whether the hold's start was recorded.
    uint32 standIdleMs = 0;
    // since when only another unit of the row than the plan's first is in reach of the spot (StandOpensOther); 0 = not
    uint32 standOtherSince = 0;
    uint32 standIdleLastTs = 0;
    bool standHoldTold = false;
    // The step's first_hit record was written (once per step and round, DungeonLead::ObserveFirstHits).
    bool firstHitTold = false;
    // The step's mark_hold record was written (DungeonTargetManager::Update).
    bool markHoldTold = false;
    // DungeonRecoveryController: the open recovery (if any), since when, and the last step taken
    DungeonLeadKernel::RecoveryTimers recovery;
    // Wipe checkpoint: last step confirmed safe (cleared pack / reached travel node), -1 = none.
    int32 checkpointStep = -1;
    uint8 objectiveFailures = 0;  // failed rounds on the current step (DungeonLead::FailObjective)
    // DungeonInteractionController: a route blocker being handled (a closed door)
    DungeonLeadKernel::InteractionType interactionType = DungeonLeadKernel::InteractionType::None;
    DungeonLeadKernel::InteractionState interactionState = DungeonLeadKernel::InteractionState::None;
    ObjectGuid interactionTarget;
    bool interactionActed = false;   // the one attempt to open it ourselves was made
    bool interactionAskedPlayer = false;  // a key only a player holds was asked for
    uint32 interactionActiveMs = 0;  // time actually spent holding at it (AdvanceInteractionClock)
    uint32 interactionLastTs = 0;
    uint32 lastLeashLogTs = 0;
    uint32 lastWalkCutTs = 0;  // the last walk_cut record (a walk that is ordered again at once is told once in 2 s)
    uint32 walkCuts = 0;       // walks cut in this run
    // the enemy the walk stopped for (DungeonPullController::WayStopHolds)
    uint64 wayUnit = 0;        // its guid, 0 = none
    uint32 waySeenTs = 0;      // the last look that found it in the way
    uint32 wayHoldTs = 0;      // since when the leader stands at the stop (0 = still walking there)
    uint32 wayOrderTs = 0;     // the last attack order
    uint64 waySpent = 0;       // the enemy that was given up, and when
    uint32 waySpentTs = 0;
    // the ranged pull the leader stands for (DungeonPullController::PullStandHolds): when it was ordered (0 = none),
    // and how many of its moves were set aside since
    uint32 pullStandTs = 0;
    uint32 pullStandBlocked = 0;
    bool pullOrderRanged = false;  // the last pull order was a ranged one
    // the leader's charge in a fight (DungeonLeadKernel::DecideLeaderCharge): the last search for an idle enemy at the target,
    // and the last `charge_hold` record
    ObjectGuid chargeLookGuid;
    uint32 chargeLookTs = 0;
    bool chargeLookIdle = false;
    uint32 chargeToldTs = 0;
    // the standing enemy beside an idle group that the leader does not walk to (DungeonLeadKernel::DecideTankStand): the unit,
    // since when, the last time it was asked for, and whether the wait is on
    ObjectGuid tankStandGuid;
    uint32 tankStandTs = 0;
    uint32 tankStandAskedTs = 0;
    bool tankStandOn = false;
    uint32 pullEndHeld = 0;     // times the pull's early end was set aside since the order (DungeonPullController::PullEndHolds)
    uint32 pullStandEndTs = 0;  // when the last such wait ended (0 = none has)
    bool shotRangeGiven = false;  // the leader's "shoot" range is ours (GiveShotRange), Stop() takes it back
    uint32 followHoldTs = 0;       // the last time the follow was set aside for a pull (follow_hold)
    uint32 lastOwnPullHoldTs = 0;  // the last time a gate on the leader's own pull was reported
    // wipeCount is how many times the leader has died this run, reported in the run summary so a
    // "completed" result can never hide that it took several wipes to get there.
    uint32 wipeCount = 0;
    uint32 lastWipeTs = 0;  // getMSTime() of the last wipe (valid when wipeCount > 0)
    // The heal probe (DungeonLeadKernel::HealProbeDue, DungeonHealProbe.cpp): since when a member has been below the
    // probe's line (0 = none), the last probe of this spell and its health reading per member, and how many of the run.
    uint32 healProbeLowSince = 0;
    uint32 healProbeLastTs = 0;
    uint32 healProbeSpellWritten = 0;
    uint32 healProbeWrittenBleed = 0;  // probes of this run about a member that bleeds (kHealProbeCapBleed)
    uint32 healProbeWrittenPlain = 0;  // ... and about any other (kHealProbeCapPlain)
    std::vector<std::pair<ObjectGuid, float>> healProbeHealth;
    std::vector<std::pair<ObjectGuid, uint32>> healProbeTapBase;  // per bot: the engine's action count at its first note of this run
    std::vector<uint8> visited;
    std::vector<uint8> wipesAtStep;  // per route step: wipes with it as the current step (DungeonLeadKernel::SkipAfterWipe)
    // Per route row, the last boss-state verdict written to the telemetry plus one (0 = none yet);
    // see DungeonLeadKernel::BossStateChanged.
    std::vector<uint8> bossStateTold;
    std::vector<std::string> skippedSteps;  // bosses skipped (stuck/not-found) - reported at "route complete"
    bool mandatorySkipped = false;  // true if any of the above was IsMandatory() - run outcome PARTIAL, not COMPLETE
    DungeonRunOutcome outcome = DungeonRunOutcome::Running;
    DungeonFailureDomain failureDomain = DungeonFailureDomain::None;
    DungeonFailureReason failureReason = DungeonFailureReason::None;

    // --- session: survives a route reset, only a full Reset() (real stop/start) clears these ---
    uint64 runId = 0;      // correlates every telemetry row from one "startdungeon" session
    // The route walk's "useful?" answer for the world tick it was last evaluated in (-1: never):
    // asked again in the same tick, it is not evaluated again (DungeonLeadNextAction::isUseful).
    DungeonLeadKernel::TickMemo nextActionMemo;
    // Telemetry v2 (docs/telemetry-schema-v2.md): event_seq is the canonical order of a run's
    // events; campaign/scenario name the validation campaign that started it (empty otherwise).
    uint32 eventSeq = 0;
    std::string campaignId;
    std::string scenarioId;
    std::string partyId;  // "P1".."P5": the party of the validation party set the run is for, else empty
    uint32 tierLevel = 0;      // the level tier the validation run was sent in for (0 = none)
    std::string fitJson;       // the party fit check of the run start (members, their level and gear), empty when not made
    // last position_sample, for the sampling policy (DungeonTelemetryV2.h)
    bool sampleHave = false;
    float sampleX = 0.f, sampleY = 0.f, sampleZ = 0.f;
    uint32 sampleTs = 0;
    DungeonLeadKernel::LeadState sampleState = DungeonLeadKernel::LeadState::WaitingReady;
    uint32 sampleStep = 0;
    uint32 escalationDeferSince = 0;  // recovery escalation waiting for the leader to be on the ground
    DungeonLeadKernel::GapClock bringHold;  // recovery escalation waiting for the leader's spot to be clear of enemies
    DungeonLeadKernel::GapClock packLockGone;  // how long the creatures an engaged pack is locked to have all been out of the world
    uint32 lastEventTs = 0;         // getMSTime() of this session's last v2 event
    DungeonLeadKernel::LivenessMark livenessMove;  // the stall watch's movement clock (LivenessSinceMove)
    // Fight watch (DungeonLeadKernel::FightWatchApplies): the last event that says a fight moved on
    // (FightCountsEvent: a kill), the last time the enemies holding it lost health (FightDamageProgress)
    // and that function's mark. All restart while the fight is not watched.
    uint32 fightEventTs = 0;
    uint32 fightDamageTs = 0;
    DungeonLeadKernel::FightHealthMark fightHealth;
    // An enemy that holds a fight and cannot be hurt (DungeonLeadKernel::EvaluateStuckEnemy): each
    // enemy's own clocks while a fight is watched, and the units the module's combat rule leaves out.
    std::vector<DungeonLeadKernel::StuckEnemyTracker> stuckTrackers;
    std::vector<DungeonLeadKernel::StuckIgnoreEntry> stuckIgnored;
    uint32 stuckLeftOutTs = 0;     // a unit was left out at this time and the party has not walked on yet (0 = none)
    bool stuckHeldTold = false;    // "still held" written for it
    // forgets them all: a new route, a checkpoint, a wipe
    void ForgetStuckEnemies()
    {
        stuckTrackers.clear();
        stuckIgnored.clear();
        stuckLeftOutTs = 0;
        stuckHeldTold = false;
    }
    uint32 walkBlockedSince = 0;    // Travelling, but the leader's combat flag keeps the walk idle
    uint32 walkBlockedReportTs = 0; // last walk_blocked event (0 = none in this episode)
    std::map<uint64, DungeonLeadKernel::StragglerBrought> stragglerBrought;  // times each bot was brought to the leader
    std::map<uint64, DungeonRunBackEntry> runBack;  // party bots on their way back, by guid
    // The fall watch of each party bot (DungeonLead::RescueFallenMembers), by guid.
    std::map<uint64, DungeonLeadKernel::FallWatch> fallWatch;
    std::map<uint64, DungeonRejoinDeaths> rejoinDeaths;  // deaths on the way back, by guid
    uint32 partyOutOfCombatSince = 0;               // the party's last fight ended (0 = in a fight)
    uint32 teleportReturnTs = 0;                    // last return of a dead bot by teleport (RunBackOnFoot = 0)
    ObjectGuid stragglerGuid;          // the straggler whose stillness is timed (recovery, PartyFragmented)
    uint32 stragglerStillSince = 0;    // since when it has not moved (0 = moving / not timed)
    uint32 stragglerSeenTs = 0;        // last recovery pass that saw it as the offender
    bool recoveryWalkBack = false;  // the leader is on a recovery walk back to a straggler
    std::vector<std::pair<ObjectGuid, uint32>> staleCombatSince;  // members in combat with no enemy, since
    // Group::GetFirstMember() (and PlayerbotAI::GetMaster() once mod-playerbots'
    // own RandomPlayerbotMgr::OnPlayerLogout clears it on a full logout) only ever resolve a live
    // Player*; a fully offline member/master produces no object at all, not merely a "not ready"
    // one. Both facts below are session-owned, last-known-value caches so DungeonPartyState can
    // still describe someone who just isn't resolvable anymore, instead of silently dropping them.
    // Cleared by ResetState() like every other session field (states.erase() takes the lot); never
    // touched outside an active session (see DungeonPartyState::Evaluate()'s HasState() guard).
    ObjectGuid masterGuid;  // last Player* the real master resolved to - persists past its logout
    std::vector<std::pair<ObjectGuid, bool>> knownHealerRole;  // guid -> last-seen isHealerRole; a
                                                                // guid never seen online defaults to
                                                                // false (unknown = not a healer, not
                                                                // a guess) - see DungeonPartyState.cpp
    // The answer "healer by its talents" per member, with the signature of the talents it was worked out for
    // (DungeonLeadKernel::TalentSignatureFinish): the talent walk is done again only when the signature differs.
    std::vector<DungeonLeadKernel::HealerSpecMemo> healerSpecMemo;
    // The owned strategy sets of ApplyLeaderFollowerStrategies by DungeonLeadKernel::StrategySetKey (a std::map: the
    // entries stay where they are while others are added).
    std::map<uint32_t, DungeonLeadKernel::StrategySetMemo> strategySets;
    // Party togetherness near enemies (DungeonPartyState::Evaluate): the last look for an enemy near
    // the leader, the approach hold's own clock (and the hold already reported), and what was
    // measured of members that may be cut off (guid, getMSTime() of the measurement, the way along
    // the navmesh to the leader, whether it has sight of the leader).
    uint32 approachScanTs = 0;
    float approachEnemyYd = DungeonLeadKernel::kNoEnemyNear;
    DungeonLeadKernel::ApproachHoldClock approachHold;
    DungeonLeadKernel::EnemyOnPartyClock displacedClock;  // the same for the displaced enemy that keeps a pack from being cleared
    DungeonLeadKernel::EnemyOnPartyClock enemyOnPartyClock;  // how long the enemies on the party have been the same
    uint32 approachHoldTold = 0;  // approachHold.since of the hold that was reported
    struct ApproachPath
    {
        ObjectGuid guid;
        uint32 ts;
        float length;
        uint32 sightTs;
        bool sight;
    };
    std::vector<ApproachPath> approachPaths;
    // the distance of each member to the leader at its last look (guid, getMSTime(), yards, coming)
    struct ApproachTrack
    {
        ObjectGuid guid;
        uint32 ts;
        float dist;
        bool closing;
    };
    std::vector<ApproachTrack> approachTracks;
    uint32 routeWaypointTs = 0;             // last search for a route stop to walk to (MoveRouteTo)
    // the end of the last cut (INCOMPLETE) path that search walked, and the step it was for: the same end is
    // not walked twice for one step (DungeonLeadKernel::PartialWaypointRepeats)
    bool partialWpSet = false;
    uint32 partialWpStep = 0;
    float partialWpX = 0.f, partialWpY = 0.f, partialWpZ = 0.f;
    uint32 lastPathDecisionTs = 0;          // path_decision throttle (MoveRouteTo)
    char const* lastPathDecisionKind = "";
    uint32 fightId = 0;
    uint32 fightStartTs = 0;
    // Combat evidence (DungeonLead::ObserveCombatEvidence): the current fight's units - everything
    // that attacked a party member - and which of them were reported dead; party members' last
    // seen alive flag, for member_died / member_revived.
    std::vector<ObjectGuid> fightUnits;
    std::vector<ObjectGuid> fightDead;
    std::vector<ObjectGuid> fleeReported;  // mob_fleeing written once per unit and fight
    std::vector<ObjectGuid> fleeGuardReported;  // flee_guard (target) written once per unit and fight
    // Which of the fight's units came with the pull and which joined from another pack (telemetry only).
    DungeonExtraPack::Tracker extraPack;
    // Units that went into evade mode (DungeonLeadKernel::NoteEvade): when, how often, and the fight
    // the unit_evaded event was last written for. Read by the pull gates (EvadeVerdictFor).
    std::vector<DungeonLeadKernel::EvadeEntry> evaded;
    // Route bosses in this fight and the lowest health each has had (fight_ended reports them).
    struct FightBoss
    {
        ObjectGuid guid;
        uint32 entry = 0;
        float lowPct = -1.0f;
        // boss_fight_sample / boss_phase: when the last sample was written, how the unit looked on the
        // last pass, and how many phase changes were written for it
        uint32 sampleTs = 0;
        DungeonLeadKernel::BossPhaseView view;
        uint8 phaseEvents = 0;
        // A scripted boss pair that stops half way (DungeonLeadKernel::DecideScriptStall): since when
        // the unit has been unattackable / attackable at its floor, since when its helper has been
        // idle, what was done about it, and the act whose result is still to be written
        uint32 unattackableSince = 0;
        uint32 floorSince = 0;
        uint32 helperIdleSince = 0;
        uint8 stallActs = 0;
        uint32 stallActTs = 0;
        DungeonLeadKernel::ScriptStallKind stallPending = DungeonLeadKernel::ScriptStallKind::None;
    };
    std::vector<FightBoss> fightBosses;
    FightBoss scriptPair;  // the scripted boss pair watched while no fight record holds its boss (DungeonLead::ObserveCombatEvidence)
    uint8 stallActsRun = 0;  // acts of DecideScriptStall in this run
    std::vector<std::pair<ObjectGuid, bool>> memberAlive;
    // Evidence for the telemetry of a death (DungeonLead::ObserveCombatEvidence, one sample per guard
    // pass): each member's health over the last seconds and the units that held it, and what the
    // healers were casting. Nothing here decides anything.
    struct MemberWatch
    {
        ObjectGuid guid;
        DungeonLeadKernel::HealthRing health;
        std::vector<DungeonLeadKernel::DeathUnit> units;
        uint32 unitsTs = 0;
    };
    std::vector<MemberWatch> memberWatch;
    struct HealerCastNote
    {
        std::string name;
        bool alive = false;
        uint32 spell = 0;
        ObjectGuid target;
        std::string targetName;
        uint32 manaPct = 0;
    };
    std::vector<HealerCastNote> healerCasts;  // of the previous guard pass
    uint32 healerCastsTs = 0;
    // The tank's refused pickups (DungeonLeadMultiplier writes it from the bot's own update, the
    // guard pass reads it), behind its own lock.
    struct HoldBook
    {
        std::mutex mtx;
        DungeonLeadKernel::HoldLedger ledger;
    };
    std::shared_ptr<HoldBook> holdBook = std::make_shared<HoldBook>();
    // The session's one authoritative state - only DungeonLeadBrain::TransitionTo changes it.
    // Starting: leadership requested, not observed yet. Stopping: strategies restored, handback
    // not observed yet. Everything in between is an active session (see DungeonLeadBrain).
    DungeonLeadKernel::LeadState state = DungeonLeadKernel::LeadState::WaitingReady;
    uint32 stateSinceTs = 0;  // getMSTime() of the last transition
    // Leadership transfer in flight (Starting: to the tank; Stopping: back to leadershipTarget).
    ObjectGuid leadershipTarget;   // who must end up leader
    ObjectGuid leadershipFrom;     // who held it when the transfer was requested
    uint32 leadershipRequestTs = 0;  // getMSTime() of the last request
    uint8 leadershipAttempts = 0;    // requests made so far, failed enqueues included
    // Which transfer the queued requests belong to: new for each acquire (StartSession)
    // and each handback (Stop), kept across retries; a queued request of another generation, or of
    // a session that is gone, is rejected when the world thread runs it.
    uint32 leadershipGeneration = 0;
    // Walking time on the current step (AdvanceStepWalkClock): which step, how long, last tick.
    uint32 walkStep = UINT32_MAX;
    uint32 walkStepMs = 0;
    uint32 walkStepLastTs = 0;
    // The path anchor row whose zone let the walk begin (step index + 1; 0 = none): the walk to it goes on
    // wherever the leader is (DungeonLeadKernel::AnchorNeeded). Cleared with the step's state.
    uint32 anchorLatch = 0;
    // Leader out of the world (GuardActiveSessions): since when, and whether that was logged.
    uint32 notInWorldSince = 0;
    bool notInWorldLogged = false;
    ObjectGuid leadershipGroup;      // the group the transfer was requested in
    DungeonLeadSessionOrigin origin = DungeonLeadSessionOrigin::Manual;
    // A hard disconnect never runs any Stop() call site, and every other RecordRunSummary() call
    // site reads the tank's name off a live Player*. Cached at StartSession() so
    // GuardActiveSessions() can still name the run in DungeonLeadRuns.csv after the character
    // object itself is gone.
    std::string tankName;

    // What a directly formed test party was sent in for (StartSession): the dungeon finder entry it
    // was formed for, and the dungeon difficulty that entry stands for
    // (DungeonLeadKernel::ExpectedDungeonDifficulty; kNoExpectedDifficulty = none asked). The route
    // is the one of the requested entry, and the run ends at once when the instance runs on another
    // difficulty. 0 / kNoExpectedDifficulty for every other session.
    uint32 requestedLfgId = 0;
    int expectedDifficulty = -1;

    uint32 sessionStartTs = 0;  // getMSTime() at StartSession() - used by the canary controller's
                                 // timeout check; also generally useful (duration is otherwise only
                                 // reconstructable from the CSV's own "start" row timestamp)
    // This run's one terminal result has already been written: RecordRunSummary produces exactly
    // one DungeonLeadRuns.csv row per run - no second row when a held, completed route is later
    // stopped with "stopdungeon", and no row claiming Running for an early stop. Set once inside
    // RecordRunSummary() itself; only cleared by the full ResetState() a new run starts from.
    bool runSummaryRecorded = false;
    ObjectGuid ccGuid;      // creature currently moon-marked by us, if any
    // Creatures our CC never landed on during this step (immune, out of reach of the CC class): not
    // marked for CC again - re-marking would keep the party off a mob that may be beating the
    // healer. Route progress: cleared per step.
    std::vector<ObjectGuid> ccFailed;
    // The last unit the leader opened on because every enemy left was under crowd control (DungeonLeadKernel::ControlledOpening).
    ObjectGuid ccdOpenGuid;
    uint32 ccdOpenTs = 0;
    // The unit the tank was last turned to because it stood on a healer (DungeonLeadKernel::PickPeel), when, and the unit and the
    // time of the last `healer_peel` record (one per unit and 10 seconds).
    ObjectGuid peelGuid;
    uint32 peelTs = 0;
    ObjectGuid peelToldGuid;
    uint32 peelToldTs = 0;
    // Bots of the party with no enemy of the fight in sight (DungeonLeadKernel::AdvanceFarFight), by guid counter.
    std::map<uint32, DungeonLeadKernel::FarFightClock> farFight;
    uint32 ccMarkedTs = 0;  // when it was marked; if no CC lands within CcTimeoutSeconds, unmark it
    bool ccLandedTold = false;  // whether "cc_landed" has already fired for the current ccGuid -
                                 // logged once per landing, not every tick it stays crowd
                                 // controlled. Reset alongside ccGuid.
    uint32 ccMarkedAbsoluteTs = 0;  // when it was FIRST marked - never reset (unlike ccMarkedTs,
                                     // which holds open while waiting for the target to enter
                                     // combat/for CC to land). Absolute ceiling: a target that
                                     // never enters combat at all would otherwise hold the mark
                                     // forever under the combat-aware wait, permanently excluding
                                     // it from normal DPS targeting for no reason - see
                                     // CcAbsoluteTimeoutSeconds and CheckCcMark().
    ObjectGuid skullGuid;   // unit currently skull-marked by us, if any (so Stop() only clears our own)
    ObjectGuid crossGuid;   // same for the cross (secondary target)
    ObjectGuid squareGuid;  // same for the square (third kill target, KillOrder)
    // DungeonTargetManager's current plan (kept between updates so it stays stable)
    ObjectGuid targetPrimary, targetSecondary, targetCc, targetThird;
    bool paused = false;    // "startdungeon pause" / "startdungeon continue"
    bool debugMode = false; // "startdungeon debug": verbose per-wait diagnostics to DungeonLeadDebug.log
    std::vector<DungeonLeadMemberSnapshot> memberSnapshots;  // pre-"startdungeon" state, for exact restore

    // The leader's own pre-"startdungeon" state: a plain botAI->Reset() does not remove active
    // strategies, so Stop() restores the leader through the same RestoreMember() helper used for
    // followers. Captured before ApplyLeaderFollowerStrategies first touches the leader in
    // StartSession().
    DungeonLeadMemberSnapshot leaderSnapshot;
    bool hasLeaderSnapshot = false;

    // "startdungeon test": reports a structured RunResult summary once the run reaches a terminal
    // outcome, instead of just the normal chat lines. Wipes are reported via wipeCount above.
    bool testMode = false;
    uint32 testStartTs = 0;
    uint32 manualInterventions = 0;  // pause/continue/reset invoked mid-test - not a clean smoke run

    void ResetRouteProgress()
    {
        lfgId = 0;
        mapId = 0;
        instanceId = 0;
        stepIndex = 0;
        stuckTs = 0;
        stuckAttempts = 0;
        bestDist = 0.f;
        walkLeftTs = 0;
        walkKillSeen = false;
        lastGoodSet = false;
        unstuckUsed = false;
        dropJumping = false;
        ResetJump();
        jumpHealerTold = false;
        dropAttempts = 0;
        dropLastRefused = 0;
        dropDoneTs = 0;
        dropProbeTs = 0;
        dropProbeOffset = 0;
        meshEndTs = 0;
        wayRefValid = false;
        pocketRescues = 0;
        dropMembersSent.clear();
        firedAreaTriggers.clear();
        lastPathLogTs = 0;
        noRouteTold = false;
        doneTold = false;
        routeEnd = DungeonLeadKernel::RouteEndClock();
        lastWaitLogTs = 0;
        farFromMasterTold = false;
        masterWait = false;
        rezReleaseTs = 0;
        masterStill = DungeonLeadKernel::StillClock();
        playerResourceSince = 0;
        waterHold = false;
        waterHoldSinceTs = 0;
        waterHoldExitTs = 0;
        waterHoldNoGroundTs = 0;
        farFromMasterTellTs = 0;
        spreadOffenderTold.clear();
        announcedStep = -1;
        arrivedTold = false;
        arrivedTs = 0;
        spotIndex = 0;
        // per-step waits and flags (ResetStepState clears the same on a retry)
        eventWaitMs = eventWaitLastTs = talkTriedTs = 0;
        eventHold = DungeonLeadKernel::EventHoldClock();
        eventHoldEndTold = false;
        talkNpcStillSince = 0;
        talkGoneTold = false;
        talkGoneAtSpotMs = talkGoneLastTs = 0;
        talkSeen = false;
        useAttempts = 0;
        useAttemptTs = 0;
        interactionIssued = false;
        interactionAskedPlayer = false;
        pullNoSightSince = pullPatrolSince = pullStopSince = 0;
        scriptHold = DungeonLeadKernel::ScriptHold();
        packResolutionKey = 0;
        ccFailed.clear();
        ccdOpenGuid.Clear();
        ccdOpenTs = 0;
        dpsGateWaited.clear();
        displacedClock = DungeonLeadKernel::EnemyOnPartyClock();
        playerManaReady = false;
        peelGuid.Clear();
        peelTs = 0;
        peelToldGuid.Clear();
        peelToldTs = 0;
        farFight.clear();
        ForgetStuckEnemies();
        packId = 0;
        packFarTold = 0;
        packFallenTold = 0;
        packState = DungeonLeadKernel::PackState::Unknown;
        packLocked.clear();
        pullState = DungeonLeadKernel::PullState::None;
        pullStateTs = 0;
        pullAttempts = 0;
        pullOrderRefused = false;
        pullOrderGiven = false;
        openerWait.Clear();
        openerWaitMs = 0;
        openerWaitRanOut = false;
        pullFormSince = 0;
        pullFights = 0;
        pullPackFought = false;
        bossOpenOrderTs = bossOpenLeaderSince = bossOpenHeldSince = 0;
        leaderHoldSince = leaderHoldReadySince = leaderHoldPackId = openerTs = 0;
        leaderHoldReleased = false;
        restHeldSince = 0;
        restBleed = restBleedSeen = false;
        checkpointStep = -1;
        objectiveFailures = 0;
        interactionType = DungeonLeadKernel::InteractionType::None;
        interactionState = DungeonLeadKernel::InteractionState::None;
        bossPackCurrent = bossEngaged = false;
        standCurrent = standHold = false;
        standIdleMs = standIdleLastTs = standOtherSince = 0;
        standHoldTold = false;
        firstHitTold = false;
        markHoldTold = false;
        anchorSet = false;
        anchorFightId = 0;
        targetPrimary = targetSecondary = targetCc = targetThird = ObjectGuid::Empty;
        visited.clear();
        wipesAtStep.clear();
        bossStateTold.clear();
        skippedSteps.clear();
        mandatorySkipped = false;
        outcome = DungeonRunOutcome::Running;
        failureDomain = DungeonFailureDomain::None;
        failureReason = DungeonFailureReason::None;
    }

    void Reset() { *this = DungeonLeadState(); }
};

// The telemetry lineage of a run, kept past its session state: what a v2 event of the run needs
// (envelope, event_seq continuing the session's last one) when the event is written after the state
// is gone - the end of a queue run, which the world update tells once the dungeon finder can be read.
struct DungeonRunTag
{
    uint64 runId = 0;
    uint32 eventSeq = 0;
    std::string campaignId;
    std::string scenarioId;
    std::string tankName;
    uint32 lfgId = 0;
    uint32 mapId = 0;
    uint32 instanceId = 0;
    uint32 sessionStartTs = 0;
    uint32 stepIndex = 0;
    uint32 packId = 0;
    bool positionKnown = false;
    float x = 0.f, y = 0.f, z = 0.f;
    DungeonLeadKernel::LeadState state = DungeonLeadKernel::LeadState::WaitingReady;
    DungeonRunOutcome outcome = DungeonRunOutcome::Running;
    DungeonFailureDomain failureDomain = DungeonFailureDomain::None;
    DungeonFailureReason failureReason = DungeonFailureReason::None;
};

inline DungeonRunTag MakeRunTag(DungeonLeadState const& st)
{
    DungeonRunTag t;
    t.runId = st.runId;
    t.eventSeq = st.eventSeq;
    t.campaignId = st.campaignId;
    t.scenarioId = st.scenarioId;
    t.tankName = st.tankName;
    t.lfgId = st.lfgId;
    t.mapId = st.mapId;
    t.instanceId = st.instanceId;
    t.sessionStartTs = st.sessionStartTs;
    t.stepIndex = st.stepIndex;
    t.packId = st.packId;
    t.positionKnown = st.sampleHave;
    t.x = st.sampleX;
    t.y = st.sampleY;
    t.z = st.sampleZ;
    t.state = st.state;
    t.outcome = st.outcome;
    t.failureDomain = st.failureDomain;
    t.failureReason = st.failureReason;
    return t;
}

class DungeonRouteMgr
{
public:
    static DungeonRouteMgr& instance()
    {
        static DungeonRouteMgr mgr;
        return mgr;
    }

    // Loads the route table exactly once per worldserver process, the first time any of the
    // getters below is called (std::call_once - no unsynchronized "loaded" bool read/write race).
    // Routes are immutable after that: nothing ever inserts/erases from `routes` again, so handing
    // out `DungeonRoute const*` into it and holding it past the lock below is safe.
    void Load();
    DungeonRoute const* GetByLfgId(uint32 lfgId);
    // Digest of the route table as loaded (normalized rows, load order) and its row count.
    std::string RouteDigest();
    uint32 RouteRows();
    // Whether any loaded row keeps its fight at the spot (DungeonRouteStep::fightAtSpot).
    bool AnyFightAtSpot();
    std::vector<DungeonRoute const*> GetByMap(uint32 mapId, uint32 difficulty);

    // DungeonLeadState is only ever read/written by its own bot's own AI update and the world-thread
    // guard pass (never both at once; other bots read what they need from copies, e.g. the run
    // back's gates in DungeonRunBack.cpp), so the mutex here only
    // needs to protect the `states` map's own structure (insertion via operator[], erasure), not
    // the returned DungeonLeadState& itself. The one real hazard is a caller holding a reference
    // across a ResetState()/ResetRouteProgress() call on the SAME guid from the SAME call chain;
    // callers avoid that by capturing any fields they still need before resetting (see Stop()).
    //
    // A session's entry exists from Begin() until ResetState(): State() never creates one. For a guid
    // without a session it answers an empty state that is thrown away (and logs the miss) - check
    // HasState() first wherever a bot may have no session.
    DungeonLeadState& State(ObjectGuid guid);
    // The one place a session entry is made: a fresh state for `guid`, called by StartSession().
    DungeonLeadState& Begin(ObjectGuid guid);
    void ResetState(ObjectGuid guid);          // full wipe: real "startdungeon"/"stopdungeon" only
    // Called (outside the lock) with the run's tag when ResetState() erases the state of a session of
    // origin queue: its last event_seq, for the events written after the session.
    using RunEndObserver = std::function<void(ObjectGuid, DungeonRunTag const&)>;
    void SetQueueRunObserver(RunEndObserver observer);
    void ResetRouteProgress(ObjectGuid guid);  // route fields only - "startdungeon reset" / re-resolution

    // Every guid with an entry here is, by definition, an active dungeon-lead session (ResetState()
    // is the only thing that erases an entry, and that only happens on a real stop). Used by
    // DungeonLead::GuardActiveSessions() to know which bots' strategy state to keep reasserting -
    // see that function for why this needs to be unbounded/ongoing rather than a one-shot check.
    std::vector<ObjectGuid> GetActiveSessionGuids();

    // Where a party enters the dungeon: the target of the map's entrance teleport (the spot real
    // players arrive at), choosing the one nearest the route's first step when a map has several
    // (Scarlet Monastery, Dire Maul, Maraudon wings). Falls back to the first walkable step.
    // Used to place test parties and to bring stranded members back. Cached per route.
    struct Entrance
    {
        float x = 0.f, y = 0.f, z = 0.f, o = 0.f;
        bool fromTrigger = false;
    };
    bool GetEntrance(DungeonRoute const& route, Entrance& out);

    // Read-only membership test. True for any lifecycle stage, so "is this bot already busy with a
    // session" includes Starting and Stopping.
    bool HasState(ObjectGuid guid);
    // Whether a queued leader change of `generation` is still this session's current
    // transfer (entry exists, Starting or Stopping, same generation). Read-only, like HasState().
    bool LeadershipRequestCurrent(ObjectGuid guid, uint32 generation);

    // Per-instance "already killed" memory: survives a per-bot state reset (startdungeon reset, a
    // fresh ResolveRoute after a route mismatch, ...) so a boss confirmed dead once is never
    // walked back to just because its corpse/entity is no longer within probe range or a later
    // bot session lost track of it. Keyed by the WoW instance id, not the bot - shared by every
    // dungeon-lead bot in the same run. Does not survive a worldserver restart (that's fine: a
    // restart also resets the instance's own creature respawns for a fresh instance anyway).
    bool IsStepKilled(uint32 instanceId, uint32 entry);
    void MarkStepKilled(uint32 instanceId, uint32 entry);
    // Takes the entry's kill back: the boss is alive again (DungeonLeadKernel::BossStateUnmarks).
    void ClearStepKilled(uint32 instanceId, uint32 entry);

    // Drops one instance's kill memory outright - called when that instance is actually destroyed
    // (every dungeon-lead session in it is long over by then), so this map doesn't otherwise grow
    // for as long as the process runs. Harmless to call for an instance id that was never marked.
    void ClearInstance(uint32 instanceId);

    // Deaths of route creatures in the party's fights, by spawn (home) position, per instance -
    // a unit that died away from its spot still settles its step (DungeonLeadKernel::
    // RememberedKillClears). Bounded per instance.
    void RememberKill(uint32 instanceId, uint32 entry, float x, float y, float z);
    bool KilledNear(uint32 instanceId, uint32 entry, float x, float y, float z, float radius);

private:
    void EnsureLoaded();

    std::once_flag loadOnce;
    std::mutex mtx;
    std::unordered_map<uint32, DungeonRoute> routes;
    std::string routeDigest = "unknown";
    uint32 routeRows = 0;
    bool anyFightAtSpot = false;  // written by Load() only
    std::unordered_map<ObjectGuid, DungeonLeadState> states;
    RunEndObserver queueRunObserver;  // under mtx
    std::unordered_map<uint32, std::unordered_set<uint32>> killedByInstance;
    using RememberedKill = RememberedKillPoint;
    std::unordered_map<uint32, std::vector<RememberedKill>> killsByInstance;
    std::unordered_map<uint32, Entrance> entranceByLfg;
};

#define sDungeonRouteMgr DungeonRouteMgr::instance()

#endif
