/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef PLAYERBOTS_DUNGEONLEADACTIONS_H
#define PLAYERBOTS_DUNGEONLEADACTIONS_H

#include "ChatShortcutActions.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteMgr.h"
#include "NewRpgBaseAction.h"

class Creature;
class Unit;
struct DungeonPack;
struct DungeonPackSighting;
struct DungeonPartySnapshot;
class PlayerbotAI;
class Player;

// "Dungeon lead": a bot (normally the tank) in a group WITH a real player walks the hand-authored
// route of the current 5-man dungeon (playerbots_dungeon_route), pulling with "dungeon lead pull" on the way,
// marking bosses/CC targets and holding back when the healer is low on mana or the group is spread.
// Everything lives in the non-combat engine; combat itself is handled by the existing class AI.
namespace DungeonLead
{
    bool InFiveMan(Player* bot);
    bool IsOn(PlayerbotAI* botAI);
    // A session exists for this bot in any state (Starting, active or Stopping) - IsOn()
    // only becomes true once it is Active. Use this for "is this bot/group already busy".
    bool HasSession(PlayerbotAI* botAI);
    // Readiness (healer, deaths, resting, mana, leash, spread) lives in DungeonPartyState; this
    // is the one piece of it other code (the canary's "don't take over mid-pull") needs directly.
    bool GroupInCombat(PlayerbotAI* botAI);
    // A group member the module may act through (cast, Use, loot, move) - a bot, not a
    // real player and not a player's self-bot. The one policy for every autonomous side effect.
    bool IsBotActor(Player* p);
    // The run context (module/core/playerbots commits, route/config/mmap digests),
    // computed once on first use - at a session or campaign start, not in the AI tick.
    DungeonLeadKernel::RunContext const& Context();
    // The same as one JSON object, for "start" and campaign_started.
    std::string ContextJson();
    Creature* FindBossNear(PlayerbotAI* botAI, float range);

    // Route progress, shared by the route walk and the pull controller.
    // Current step done - move on. `confirmed`: it was cleared/reached (a wipe checkpoint), not
    // merely given up on.
    void AdvanceStep(DungeonLeadState& st, bool confirmed);
    // After a wipe: resume right after the checkpoint and re-observe everything about the current
    // step (packs reset when a party wipes). Records "checkpoint_restore".
    void RestoreCheckpoint(PlayerbotAI* botAI, DungeonLeadState& st);
    // Give up on the current step, recorded (never silent): a skipped mandatory step makes the
    // run Partial with the given failure domain/reason. Only FailObjective decides to skip.
    void SkipStep(DungeonLeadState& st, DungeonRouteStep const& step, DungeonFailureDomain domain,
                  DungeonFailureReason reason);
    // The current step's objective could not be completed (`why` for the record). Optional content
    // is skipped; a boss/required objective gets another round (step state reset) and, when out of
    // rounds, ends the run as partial - the route never advances past it. Returns true if the
    // session was stopped (the caller must not touch it any more).
    bool FailObjective(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRouteStep const& step,
                       DungeonFailureDomain domain, DungeonFailureReason reason, std::string const& why);
    // Forget everything observed about the current step (pack, pull, target plan, anchor,
    // arrival, stuck baseline) so it is looked at afresh. Not the objective failure count.
    void ResetStepState(DungeonLeadState& st);
    // The only writer of DungeonLeadState::packId/packState (logs "pack_state" on change).
    void SetPackState(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack,
                      DungeonLeadKernel::PackState next);
    // Observe the current pack, update its state, lock its members once it engages, and (debug
    // mode) record how it was resolved. Used by the route walk and the pull controller alike.
    DungeonPackSighting TrackPack(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack);
    // The route's bosses that the instance credits as done, with nothing of them alive: remembered as
    // killed, so the walk passes them (DungeonLeadKernel::DecideBossState). Writes `boss_state`.
    void SyncBossStates(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRoute const& route);
    void CheckCcMark(PlayerbotAI* botAI);

    // One-shot diagnostic: runs the EXACT same PathGenerator call MoveRouteTo() uses, from `bot`'s
    // current position to (dx, dy, dz), and dumps path type + actual end position + a sample of
    // waypoints - to see directly why a bot makes no progress toward a point (e.g. a platform far
    // above), instead of guessing from telemetry. Called for every skip_stuck event; it is
    // also a manual diagnostic.
    std::string DiagnosePath(Player* bot, float dx, float dy, float dz);

    // Reconciliation loop (see its definition in DungeonLeadActions.cpp): continuously re-asserts
    // the desired strategy state for every active session, for as long as it stays active, to heal
    // an external AI reset regardless of how long it takes to land. Called from the world update -
    // not tied to any particular bot's own Strategy/Engine state (which is exactly what can get
    // wiped).
    void GuardActiveSessions();

    // Logs where the dead bots of the party are (dead_member_state, every 15 s per bot) and runs
    // the run back (DungeonLead::RunBackMembers). Called from GuardActiveSessions() on every pass
    // of an active session.
    void RecoverStrandedMembers(PlayerbotAI* botAI, DungeonLeadState& st);

    // Re-validates the instance of party members who are in the leader's group and instance but
    // were marked invalid by AzerothCore after a group change (they would be sent out in 60 s).
    void KeepInstanceValid(PlayerbotAI* botAI);

    // A bot has no client to send CMSG_AREATRIGGER, so scripted area triggers (a boss turning
    // hostile, an event starting) never fire for a bot-only party. Fires the scripted, non-teleport
    // triggers the leader is standing in, once each per instance run.
    void FireAreaTriggers(PlayerbotAI* botAI, DungeonLeadState& st);

    // While a talk step waits on its event, attack what fights its NPC or the NPC's friends, in any
    // state but a fight or a wipe (GuardActiveSessions, 2 s).
    void AssistEvent(PlayerbotAI* botAI, DungeonLeadState& st);
    Unit* FindEventAttacker(PlayerbotAI* botAI, Creature* npc);

    // An event step whose NPC runs its event, started by someone else (DungeonLeadKernel::StepEventHold): reads the NPC
    // and the party, steps the clock in the session state, keeps the stall watch and the step's own clocks off while
    // the event runs and writes the `event_hold` records. `npc` is the step's creature, alive.
    DungeonLeadKernel::EventHold TickEventHold(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRoute const& route,
                                               DungeonRouteStep const& step, Creature* npc);

    // Shared session-start logic behind both the "startdungeon" chat command and the AutoBot
    // Canary controller (DungeonLeadCanary.h) - leadership takeover, follower snapshot, strategy
    // application, state reset, the star icon, logging. Callers do their OWN preconditions first
    // (group/5-man/permission checks for the chat command; pure-bot/allowlist/concurrency checks
    // for the canary controller) since those differ by origin - this function assumes the caller
    // has already decided "yes, start here" and `bot` is already in `group`.
    // `master`: who to attribute/notify for a Manual session; pass nullptr for AutoCanary (nothing
    // asked permission, nothing to tell).
    // Returns true when the session was accepted: Active right away if `bot` already leads the
    // group, otherwise Starting until GuardActiveSessions() confirms the leadership transfer (or
    // gives up on it). False only when the bot or another member already has a session, or when a
    // requested dungeon difficulty is not the one the instance runs on (see below).
    // `requestedLfgId` / `expectedDifficulty`: a directly formed test party names the dungeon finder
    // entry it was formed for and the difficulty that entry stands for
    // (DungeonLeadKernel::ExpectedDungeonDifficulty). The route is then the one of that entry, and a
    // session whose instance runs on another difficulty is ended at once as failed
    // (difficulty_mismatch) instead of running the wrong mode. 0 / kNoExpectedDifficulty = none asked.
    bool StartSession(PlayerbotAI* botAI, Group* group, DungeonLeadSessionOrigin origin, Player* master,
                       bool testMode = false, uint32 requestedLfgId = 0,
                       int expectedDifficulty = DungeonLeadKernel::kNoExpectedDifficulty);
    // True when the last StartSession call returned false because the party did not fit its tier (setup_mismatch,
    // ValidationFitCheck): the run is over and recorded, so the caller must not try the same group again.
    bool LastStartWasSetupMismatch();
    // The chat shortcuts run in the leader's own AI tick (a map update thread). A session changes
    // the strategies, formations and marks of several bots and the group, which is the world thread's
    // work: these hand the request over; RunDeferredRequests() carries it out. The facts are decided
    // again there, as the party may have changed meanwhile.
    void RequestStart(PlayerbotAI* botAI, Player* master, bool testMode);
    void RequestStop(PlayerbotAI* botAI, Player* master);
    // World update, first, every tick: the requests above, and the close-out of leaders that logged
    // out. Marks the calling thread as the world thread.
    void RunDeferredRequests();
    // World update, throttled inside: a bot that carries the leader strategy and has no session (it
    // came back from a logout with the strategies the bot store kept) loses what a session adds, and
    // the cleaned strategies are saved to the bot store.
    void SweepOrphanStrategies();
    // PlayerScript logout hook, any thread: a leader's logout closes its session in the next world
    // update. The logout of a member bot or of the session's player closes nothing by itself.
    void OnPlayerLogout(Player* player);

    // Ends an Active session (restores strategies, marks), then waits in Stopping until the
    // handback to the master is confirmed. A Starting session is dropped; a Stopping one is left
    // to finish.
    void Stop(PlayerbotAI* botAI, bool giveLeaderBack);

    // Leadership lifecycle internals, see StartSession()/Stop() and DungeonLeadBrain.
    void ActivateSession(PlayerbotAI* botAI, Group* group, Player* master, DungeonLeadKernel::TransitionReason reason);
    // Starts a new transfer (target, the leader it moves away from, the bot's group, a new
    // generation); RequestLeadership() then queues it and its bounded retries.
    void BeginLeadershipTransfer(Player* bot, DungeonLeadState& st, ObjectGuid target, ObjectGuid from);
    void RequestLeadership(Player* bot, DungeonLeadState& st);
    void ReconcileLeadership(PlayerbotAI* botAI);
    // Always-on structured logging to DungeonLeadSessions.csv (player, dungeon, tank, group,
    // event, detail) - see README "Debugging". Not gated behind "startdungeon debug". The same
    // event also goes to DungeonLeadEvents.v2.jsonl (docs/telemetry-schema-v2.md); `payload` is a
    // serialized JSON object (DungeonLeadKernel::JsonLine) whose members join "detail" there.
    void RecordEvent(PlayerbotAI* botAI, std::string const& event, std::string const& detail,
                     std::string const& payload = "");
    // A schema v2 event with no CSV row (position_sample: too frequent for the v1 file).
    void RecordEventV2(PlayerbotAI* botAI, std::string const& event, std::string const& payload);
    // A v2 event of a run whose session has ended or is ending (world update only): written through
    // the session's state while it still exists, otherwise from `tag` - the run's last known lineage,
    // whose event_seq it advances - so the numbering of the run's events never repeats.
    void RecordRunEventAfterSession(ObjectGuid tank, DungeonRunTag& tag, std::string const& event,
                                    std::string const& payload);
    // From GuardActiveSessions(), after the brain: reports a route walk the leader's combat flag
    // keeps idle while the brain says Travelling ("walk_blocked"), and ends a session that produced
    // no event and no leader movement for DungeonLeadKernel::kSessionStallMs - or a fight that
    // showed neither an event nor damage for DungeonLeadKernel::kFightStallMs - ("session_stalled",
    // with a snapshot of its state). Returns false if it ended the session - the caller must not
    // touch it any more.
    bool WatchSessionLiveness(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party);

    // The route is over: tells the party, writes the run's terminal summary and stops a session that
    // nobody holds for a player. Only the first call of a run does anything.
    void FinishRoute(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRoute const& route);
    // From GuardActiveSessions(), after the brain: ends the route once its last mandatory step is done
    // (DungeonLeadKernel::DecideRouteEnd), also while a member is dead or walking back, a recovery
    // or a wait for readiness holds the leader from walking on; "route_end_early" records why.
    // Returns false if it ended the session - the caller must not touch it any more.
    bool CheckRouteEnd(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party);

    // From GuardActiveSessions(): bot members still on the ledge the leader jumped down from follow
    // it down (DungeonLeadKernel::MemberFollowsDrop), once each per drop.
    void FollowDrop(PlayerbotAI* botAI, DungeonLeadState& st);

    // An authored jump step (a path anchor row with `drop=`, DungeonLeadKernel::JumpPhase). From the route walk on
    // such a step: true when the walk has nothing to do this pass - the party gathers or goes down, the jump is
    // over and the step is done, or the leader is below the drop and the order still runs. `arrived`: the leader
    // is at the take-off. The jump is never started without it.
    bool HandleJumpStep(PlayerbotAI* botAI, DungeonLeadState& st, DungeonRouteStep const& step, bool arrived);
    // From GuardActiveSessions(), next to FollowDrop: the gather at the take-off and the bots' jumps one after
    // another (tank first, the leader last), whether or not the party is ready to walk. A real player is never
    // moved: the leader says in chat where the way goes; a player who goes down first brings the bots after him.
    void TickJumpStep(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party);
    // From GuardActiveSessions(), every pass: which of the party's bots hold their own follow (RunBackGate::jumpHold),
    // in a dungeon whose route has the jump.
    void UpdateJumpHolds(PlayerbotAI* botAI, DungeonLeadState& st);
    // Whether `m` has been sent down the jump (or is still in its flight window): the fall watch leaves it alone.
    bool JumpInFlight(DungeonLeadState const& st, Player const* m, uint32 now);
    // Whether `m` is in the air on the authored jump: sent down, within the flight's bound, not yet on the landing
    // (DungeonLeadKernel::JumpAirborne). Every stop, clear and hold that could cut a member's flight short asks this
    // one question - the authored jump never sets dropJumping, which is the staged drop's flag.
    bool JumpAirborne(DungeonLeadState const& st, Player const* m, uint32 now);
    // The leader's own guard: in the staged drop's jump (dropJumping) or in the air on the authored one. A stop,
    // a hold or a pause that would cut a leader's move short asks this.
    bool MidJump(DungeonLeadState const& st, Player const* m, uint32 now);

    // Whether the unit's dungeon has a route with an authored jump (`drop=`): the one kind of dungeon where a line is
    // judged to hang in the air (below). Every other dungeon walks its straight lines as it always did.
    bool MapHasJumpRoute(Unit const* unit);

    // A path that must not be followed: a partial path of two points that ends at its destination
    // (the straight line the core hands out where the mesh ends under the walker) whose line hangs
    // in the air (DungeonLeadKernel::PathIsStraightToDest, LineHangsInAir). `end` is the path's
    // actual end position, the target the destination asked for. One floor probe per 4 yd of the
    // line's first 40 yd, only for a path of that shape: a point is in the air when a floor lies more than 150 yd
    // below it; no floor is rock, which a line may run through.
    bool PathHangsInAir(Unit const* walker, uint32 pathType, size_t pointCount, G3D::Vector3 const& end, float tx,
                        float ty, float tz);

    // From GuardActiveSessions(): while the session's player is dead within the leash
    // (DungeonLeadKernel::HoldForDeadPlayer) the party holds - the leader is stopped and kept from
    // following the corpse (DungeonLeadMultiplier), a pull is not opened - and says why once in
    // party chat; "player_hold" events record start and end.
    void HoldForPlayer(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party);
    // Whether the hold applies on this snapshot (DungeonLeadKernel::HoldForDeadPlayer, with the
    // session's own facts); `st.playerHold` is the hold already on, for the leash hysteresis.
    bool PlayerHoldNow(DungeonLeadState const& st, DungeonPartySnapshot const& party);

    // From GuardActiveSessions(): a position_sample for the leader when the sampling policy says so.
    void SamplePosition(PlayerbotAI* botAI, DungeonLeadState& st);
    // From GuardActiveSessions() (world thread, ~2 s): schema v2 combat evidence - fight_started /
    // combat_unit_joined / mob_died / fight_ended from the party's attackers, member_died /
    // member_revived from the party. Reads only what the units already hold; no world scans.
    void ObserveCombatEvidence(PlayerbotAI* botAI, DungeonLeadState& st, Group* group);
    // From GuardActiveSessions() (world thread), right after it: the hostile creatures of the leader's
    // instance that the core sent into evade mode since the last pass (NoteCreatureEvade) go into the
    // session's memory of evading units (`DungeonLeadState::evaded`) and are written once per unit and
    // fight as "unit_evaded".
    void ObserveEvades(PlayerbotAI* botAI, DungeonLeadState& st);
    // The core's evade hook (UnitScript, any map thread): remembers that a creature of a dungeon went
    // into evade mode, for ObserveEvades. `reason` is CreatureAI::EvadeReason.
    void NoteCreatureEvade(Creature const* creature, uint8 reason);
    // From GuardActiveSessions(), next to ObserveEvades: the first time a player of the group (or its pet)
    // engaged the current stand row's unit since the last pass (NoteCreatureEngaged) is written once per
    // step as "first_hit": who, its role, how far from the unit and from the leader, and where the leader
    // stood in relation to the stand spot at that moment. Telemetry only.
    void ObserveFirstHits(PlayerbotAI* botAI, DungeonLeadState& st);
    // The core's engagement hook (UnitScript::OnUnitEnterCombat, any map thread): remembers that a creature
    // of a dungeon was engaged by `victim`, a player or a player's pet (the first unit on its threat list),
    // for ObserveFirstHits. Nothing is kept for any other creature or victim.
    void NoteCreatureEngaged(Creature const* creature, Unit const* victim);
    // Whether `unit` is a target for the leader's pulls and the target plan as far as evading goes:
    // not while it is in evade mode, and for the leader's own pulls not for a while after it went into
    // evade mode (DungeonLeadKernel::JudgeEvade). A unit that beats the party is always Fine.
    DungeonLeadKernel::EvadeVerdict EvadeVerdictFor(Player* bot, DungeonLeadState const& st, Unit const* unit);
    // One validation campaign manifest line (DungeonLeadCampaigns.jsonl).
    void RecordCampaign(std::string const& json);
    // "startdungeon debug" verbose dump (position/distances every wait), plain file, no logger config
    // dependency. Gated behind DungeonLeadState::debugMode, defaulting to
    // AiPlayerbot.DungeonLead.DebugDefault (0 by default).
    void RecordDebug(PlayerbotAI* botAI, std::string const& line);
    // Writes buffered telemetry (RecordEvent/RecordRunSummary/RecordDebug only queue lines) to the
    // files. World thread only: every world tick (self-throttled to ~2 s, sooner if the buffer
    // fills) and with `force` at shutdown.
    void FlushTelemetry(bool force = false);
    // Once, on the first world tick: brings the data files already on disk under their limits.
    void StartTelemetry();

    // Called before any player teleport (PlayerScript hook). False cancels it: a living bot of an
    // active session must not be moved out of the dungeon by another system mid-run. Real players,
    // the dead, teleports within the map, and a party whose real player has already left are not
    // touched. Every cancel is recorded as "unexpected_teleport" with its target and the spell
    // being cast, so the source can be found. A cancel is not repeated without end for a teleport the core retries within 2 s:
    // the core's own reset of the instance, and a teleport that comes again and again, are let
    // through (see EndForcedExit).
    bool AllowTeleport(Player* player, uint32 mapId, float x, float y, float z, uint32 options);
    // Two teleports out of the dungeon are never cancelled (DungeonLeadKernel::DecideSessionTeleport):
    // the core's reset of the instance, and one that keeps coming after it was cancelled five times in a
    // row. AllowTeleport lets it through and notes it for the session; this ends the session's run
    // (event `instance_reset` / `teleport_repeated`, failure domain infrastructure, a line in party chat
    // when a real player is in the party). Called from the guard pass and the stop action for a leader
    // that is in the world; false when nothing was noted or the run has its result already.
    bool EndForcedExit(PlayerbotAI* botAI);

    // DungeonLeadSessions.csv is a per-event stream; reconstructing how a run ended from it means
    // grouping interleaved rows by run_id, and a restart or a crash can leave no terminal row at
    // all. This writes ONE row to DungeonLeadRuns.csv at the point a run's outcome becomes final, so
    // "how did run N end" is a single lookup. Wired into every Stop()/left-instance/
    // route-completion exit plus a hard-disconnect cleanup in GuardActiveSessions().
    void RecordRunSummary(PlayerbotAI* botAI, std::string const& terminalReason);

    // Core the overload above delegates to (it just reads guid/name off a live Player*) - exposed
    // separately so GuardActiveSessions() can close out a session whose character object is already
    // gone (a hard disconnect), using DungeonLeadState::tankName cached at StartSession() instead of
    // a live GetName().
    void RecordRunSummary(ObjectGuid guid, std::string const& tankName, std::string const& terminalReason);
}

class DungeonLeadNextAction : public NewRpgBaseAction
{
public:
    DungeonLeadNextAction(PlayerbotAI* botAI) : NewRpgBaseAction(botAI, "dungeon lead next") {}

    bool Execute(Event event) override;
    bool isUseful() override;

private:
    // The body of isUseful(): runs the brain and the one-shot tells; isUseful() calls it once per tick.
    bool EvaluateUseful();
    DungeonRoute const* ResolveRoute(DungeonLeadState& st);
    bool MoveRouteTo(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step);
    // Move along exactly these accepted path points (MotionMaster::MoveSplinePath), with
    // the same "last movement" bookkeeping MovementAction::MoveTo does.
    bool MoveAlongPath(Movement::PointsArray points, float pathLength);
    // Drop handling (DungeonLeadKernel::DecideDrop): the walk has reached the end of a path that
    // stops above the objective; jump down to the floor below. TryStartDrop returns true when it
    // started a jump; AdvanceDrop holds the walk while one is in flight and returns false once it
    // is over (landed or given up).
    bool TryStartDrop(DungeonLeadState& st, WorldPosition const& dest);
    bool AdvanceDrop(DungeonLeadState& st);
    bool WalkDoorStep(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step);
    bool WalkUseStep(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step);
    bool WalkTalkStep(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step);
    bool WalkTalkTargetGone(DungeonLeadState& st, WorldPosition const& dest, DungeonRouteStep const& step);
    bool EventWaitExpired(DungeonLeadState& st);
    Unit* EventAttacker(Creature* npc);
};

// Releases a moon (CC) mark nobody manages to actually crowd-control within CcTimeoutSeconds.
// Its own trigger must fire regardless of combat state: while the marked target is alive and
// fighting anyone in the group (even just a shaman's totem), the tank's own IsInCombat() stays
// true via shared combat tagging, so this can NOT live inside DungeonLeadNextAction::isUseful()
// (which bails out on IsInCombat()) - otherwise a CC mark nobody can act on would stay forever,
// keeping the mob excluded from DPS targeting.
class DungeonLeadCcWatchAction : public Action
{
public:
    DungeonLeadCcWatchAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead cc watch") {}

    bool Execute(Event event) override;
    bool isUseful() override;
};

// Cuts a walk of the leader that was ordered before the fight it is in and leads to none of its enemies
// (DungeonLeadKernel::DecideStaleWalk). Nothing else ends such a walk: the leader that has an enemy at its
// side needs no new move, and the leash only refuses new ones.
class DungeonLeadCutWalkAction : public Action
{
public:
    DungeonLeadCutWalkAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead cut walk") {}

    bool Execute(Event event) override;
    bool isUseful() override;
};

class DungeonLeadMarkAction : public Action
{
public:
    DungeonLeadMarkAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead mark") {}

    bool Execute(Event event) override;
    bool isUseful() override;
};

class DungeonLeadStopAction : public Action
{
public:
    DungeonLeadStopAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead stop") {}

    bool Execute(Event event) override;
};

class StartDungChatShortcutAction : public PositionsResetAction
{
public:
    StartDungChatShortcutAction(PlayerbotAI* botAI) : PositionsResetAction(botAI, "startdungeon chat shortcut") {}

    bool Execute(Event event) override;
};

class StopDungChatShortcutAction : public PositionsResetAction
{
public:
    StopDungChatShortcutAction(PlayerbotAI* botAI) : PositionsResetAction(botAI, "stopdungeon chat shortcut") {}

    bool Execute(Event event) override;
};

// "canarytest <lfgId>" (see DungeonLeadCanary.h): GM-only, on-demand equivalent of
// waiting for CanaryTick() to spot the right bots organically. Whichever bot is whispered is just
// the entry point - it does not itself join anything, it dispatches DungeonLead::TriggerTargetedTest()
// which acts on other, currently-idle bots server-wide.
class CanaryTestChatShortcutAction : public Action
{
public:
    CanaryTestChatShortcutAction(PlayerbotAI* botAI) : Action(botAI, "canarytest chat shortcut") {}

    bool Execute(Event event) override;
};

#endif
