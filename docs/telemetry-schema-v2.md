# Telemetry schema v2

Structured run telemetry for replay, comparison and evidence-based verdicts. v2 is written next to
the v1 files, not instead of them: `DungeonLeadSessions.csv`, `DungeonLeadRuns.csv` and
`DungeonLeadDebug.log` stay unchanged for at least one release.

```text
worldserver (map threads) --RecordEvent--> bounded buffer --world thread, ~2 s--> files
  DungeonLeadSessions.csv      v1, one row per event (unchanged)
  DungeonLeadRuns.csv          v1, one row per finished run (unchanged)
  DungeonLeadEvents.v2.jsonl   v2, one JSON object per event   <- raw evidence
  DungeonLeadCampaigns.jsonl   v2, validation campaign records <- lineage
```

Producers only format a line and append it to the bounded buffer (`DungeonTelemetryBuffer.h`); no
file I/O, DB access or JSON DOM on the map threads. A full buffer drops lines and reports the count
(`telemetry_dropped` in both v1 and v2). Raw files are evidence: tools read them, never rewrite
them.

## 1. v1 inventory (what exists today)

Every v1 row carries timestamp (1 s), run_id, master, lfg_id, dungeon, tank, group members,
event, free-text `detail`, outcome / failure domain / failure reason, map, instance, state, step,
pack_id. Grouped by what they prove, with what a replay is missing:

| Area | v1 events | Proves | Missing for reconstruction |
|---|---|---|---|
| Lifecycle | `start`, `starting`, `leadership_request/confirmed/failed`, `leadership_request_rejected`, `stop`, `canary_stop`, `test_result`, `route_selected` (payload `scope`, `unmodeled`), `no_route`, `pause`, `continue`, `reset`, `reset_rejected` | session start/end, leadership, route length | build/commit, campaign, scenario; run-relative time |
| State machine | `state_transition` | every brain transition with reason, `after_ms`, objective, combat anchor (text) | anchor as numbers; leader position |
| Movement | `pathing` (pos/target/dist in text), `reached`, `travel_reached`, `skip_stuck`, `leader_unstuck`, `leader_to_floor` | progress toward a step, stuck handling | continuous leader path (only sparse `pathing` text) |
| Pull | `pull_state`, `pull_start`, `pull_established`, `pull_failed`, `pack_state`, `pack_resolution`, `pack_reset`, `already_dead`, `not_found` | pull lifecycle, pack state, member/add **counts** | member and add **identities** (guid/entry/position), pull id, expected vs engaged sets |
| Targets | `target_plan`, `mark_moon`, `cc_landed`, `cc_released`, `cc_target_gone` | the plan by name | GUIDs/entries; plan per pull |
| Combat | `boss_prep`, `boss_combat`, `leash_hold`, `waiting` (group in combat) | boss anchor, leash refusals | boss engaged/killed times, mob deaths, party deaths, add joins |
| Readiness | `waiting`, `post_combat_decision` | why the leader waited | party spread / healer distance as numbers |
| Recovery | `recovery_start/complete/failed`, `recovery_escalate(_deferred)`, `wipe_detected`, `wipe_recovered`, `wipe_recovery_teleport` (before run back on foot), `run_back`, `member_teleport`, `wipe_giveup`, `checkpoint_restore` | recovery episodes, wipes, checkpoint | who died, when, where, order; positions before/after |
| Interaction | `interaction_state`, `door_open`, `door_opened_by_us`, `door_not_found`, `door_needs_player`, `use`, `use_waiting`, `use_needs_player`, `use_failed`, `key_looted`, `talk`, `talk_waiting`, `talk_not_ours`, `talk_target_missing`, `talk_target_dead`, `event_assist`, `area_trigger` | what was opened/used/talked to and how | object position as numbers |
| Integrity | `unexpected_teleport`, `instance_validity_restored`, `strategy_restored`, `telemetry_dropped` | integrity events | - |
| Objectives | `objective_retry`, `objective_failed`, `objective_skipped`, `objective_absent`, `route_complete` | objective outcome with requirement and reason | - |

What v1 cannot answer at all: where the party walked between `pathing` lines, which mobs (not how
many) joined a pull, who died where, which build and campaign produced a run, the order of events
within the same second.

## 2. Envelope (every v2 line)

```json
{
  "schema_version": 2,
  "event_seq": 123,
  "event_type": "state_transition",
  "run_id": "100001",
  "campaign_id": "verify-YYYYMMDD-HHMM-abc1234",
  "scenario_id": "lfg8-lvl20-bot5-wtank-phealer-wmr-dps-lfg-target-level",
  "wall_time": "2026-10-06T15:11:22.481Z",
  "run_ms": 1240533,
  "build": {"commit_sha": "5f667c8", "module_version": "0.13.0-alpha", "context_id": "9f2c41b07d3e8a15"},
  "dungeon": {"lfg_id": 8, "name": "Shadowfang Keep", "map_id": 33, "instance_id": 4},
  "leader": {"guid": "1234", "name": "Aevar", "x": -190.12, "y": 2211.40, "z": 79.76, "o": 2.18, "alive": true},
  "state": "travelling",
  "step": 4,
  "pack_id": 5,
  "outcome": {"outcome": "running", "failure_domain": "none", "failure_reason": "none"},
  "payload": {"detail": "recovery->travelling reason=party_ready ..."}
}
```

- **Order**: `event_seq` is monotonic per run and is the canonical order; `run_ms` is milliseconds
  since the session started (monotonic clock). `wall_time` (UTC, ms) is for display and
  correlation only. Telemetry from different runs interleaves in the file - group by `run_id`.
- **leader**: the session's tank, read when the event is produced. Coordinates have 2 decimals.
- **payload**: `detail` is the v1 free text (kept so nothing is lost); events with structured data
  add their own members next to it (section 4). Tools must not parse `detail` when a structured
  member exists.
- `campaign_id` / `scenario_id` are empty for a run no validation campaign started (manual
  `startdungeon`, the automatic canary).
- `telemetry_dropped` is written by the flush itself and has only `schema_version`, `event_type`,
  `wall_time` and `payload.lines`.

Tools must reject a `schema_version` they do not know instead of guessing.

## 3. Lineage

| Field | Source |
|---|---|
| `build.commit_sha` | `tools/write_build_info.sh` writes `DungeonLeadBuildInfo.generated.h` (not in git) before a build; `<sha>-dirty` for uncommitted source changes, `unknown` without the file |
| `build.module_version` | `DungeonLeadBuildInfo.h` |
| `campaign_id` | `.dungeonlead validate`: `verify-<UTC yyyymmdd-hhmm>-<commit_sha>` |
| `scenario_id` | `lfg<id>-lvl<target level>-<validation profile>` for a campaign run |

### Run context

Computed once per worldserver process at the first world tick: `context_id` (FNV-1a 64 of the
parts below), `module_sha` (`DUNGEONLEAD_COMMIT_SHA`, `-dirty` for uncommitted sources),
`core_sha` (`GitRevision::GetHash()`), `playerbots_sha` (passed to `tools/write_build_info.sh` by
the build host, else `unknown`), `route_digest` + `route_rows` (playerbots_dungeon_route as
loaded), `config_digest` + `config_keys` (the `AiPlayerbot.DungeonLead.*` keys set in config
files; unset keys are the code defaults of `module_sha`), `mmap_digest` + `mmap_files` (mmaps
file names and sizes), `incomplete` (a part unknown or a dirty module). The full object is in the
`start` event's payload (`context`) and in `campaign_started`; every event carries
`build.context_id`. Runs recorded before the run context existed have none - their metadata says `null`. A
config reload or a route-table change without a restart is not reflected until the next start of
the process.

`DungeonLeadCampaigns.jsonl` records, one object per line, each with `schema_version`, `record`
and `campaign_id`:

- `campaign_started`: `started_at`, `commit_sha`, `module_version`, `validation_profile`,
  `parallelism`, `timeout_minutes`, `repeat` (passes over the list, 0 = until stopped), `dungeons`
  (LFG ids, in queue order), `context` (run context).
- `run_result`: `lfg_id`, `pass` (1 = first pass over the list), `run_started_at` (UTC time the
  party was sent in; joins the result to its run when a repeated list runs a dungeon again with the
  same tank), `tank`, `started`, `ended` (false = the campaign stopped a run that was still active -
  a campaign failure, not a dungeon one), `minutes`.
- `run_requeued`: `lfg_id`, `pass`, `reason`.
- `campaign_refill`: `pass` (the pass just queued), `runs_done`.
- `campaign_finished`: `finished_at`, `runs`, `stopped` (true = ended by `.dungeonlead validate stop`).
- `heartbeat` (no `campaign_id`; once a minute while the world tick runs): `time` (server local
  time), `active_sessions`, `queued_lines`, `lost_lines` (cumulative lines that left the buffer
  but did not reach their file - open, write or flush failed - since process start; 0 = no known
  loss), `guard_us` (wall time of the `GuardActiveSessions` passes since the previous
  heartbeat - `passes`, `p50`, `p95`, `max` in microseconds). A heartbeat proves the flush path
  ran, not that a session advanced. Losses are also
  logged to the core log (`playerbots.dungeonlead`) on the first loss per file, every 60 s while
  failing, and on recovery.

A run joins its campaign through `campaign_id` + `scenario_id` + tank name.

## 4. Event catalogue

v2 keeps the v1 event names (section 1) so both files describe the same events; the replay tools
map them onto the semantic catalogue below. New events and structured payloads are added in
increments, each with its own entry here.

| Semantic event | v2 event_type | Payload |
|---|---|---|
| run back | `run_back` | `phase`, `who`, `role`, `straggler` (a living straggler's walk order, not a death), `ms` (since the death or the walk order), `map`, `x`, `y`, `z`; per phase: `held` - release held for a resurrection in place (`resurrecter`); `rez_order` - once per held death: out of combat the leader ordered the resurrecter to cast now (`ordered` true, `resurrecter`, `accepted` - the cast was started; false also when the order only stood a drinking bot up, `dist`, `los`, `mana_pct`, `sitting`), or the hold ended - released, revived by someone else or a ghost - without an order (`ordered` false, `why`: the last reason while the party was out of combat - `party_in_combat` if it never was, `not_its_target`, `in_combat`, `casting`, `gap`, `moving`, `out_of_range`, `no_mana`); an order goes only to a bot resurrecter whose own target is this bot, repeated every 6 s while held; `released` - a ghost outside the dungeon walks to the portal (`portal_dist`, `limit_ms`, `portal` false = no portal of the dungeon on that map); `at_entrance` - stepped into the portal (`how`, `walk_ms`); `revived` (`how`: `resurrected` in place, `portal` - revived on entering, `teleport` - after a fallback); `walk_order` - a straggler walks to the leader, who waits (`leader_dist`, `limit_ms`); `rejoined` - within the soft range of the leader (`how` walk/teleport, `walk_ms`); `died_rejoining` - a bot died on its way back to the party (`counted`: it died alone, beyond the soft range, with the leader alive and no fight of the party's; `deaths`: how many counted deaths on this walk, within 20 minutes, without a walk getting through); `fight_apart` / `fight_apart_end` - a bot walking back after a death fights farther from the leader than the hard range, so the party does not wait in combat for it (`leader_dist`; the end adds `how`: `over`, `time_limit` - after 5 minutes from the first such fight the fight is the party's again, or `died`, `rejoined`, `brought`, `left_group` (written without `who` and `role`, with the member's raw `guid` only: the member is gone); a bot dead past all its bounds together gets a `fallback` with `reason` `time_limit` once and is no longer waited for while it stays dead); `fallback` - the walk failed within its bound, or a dead bot was on its way back longer than all its bounds together (`reason`: `no_path` - no 3 yd progress in 20 s and the last search found no way, `stuck` - no 3 yd progress in 20 s, `time_limit` - distance at the walker's speed x 1.6 + 45 s, at least 60 s, at most 240 s to the portal and 300 s to the party, `no_portal`, `other_map`, `rejoin_deaths` - the bot died twice alone on the walk back and is brought to the leader, when neither it nor the party is in a fight, instead of walked again (`deaths`), `combat_flag` - the walk was held up for a minute in all by a combat flag that no enemy the brain counts backs (`paused_ms`); `portal_dist` or `leader_dist`; diagnostics `best_dist`, `legs`, `path_type` of the last leg (PathGenerator flags; 0x10000 = a 50 yd leg toward a target the search could not reach, 0x20000 = a ghost's leg over the ground where the navmesh search found no way, 0x40000 = the run back's own search (steep ground included; | 0x04 when it ended short of the target)), `walker_probe` / `leader_probe` - the path type of a one-yard search from the walker / the leader: `NOT_USING_PATH` (0x08) there means it stands where no path can start) |
| member teleport | `member_teleport` | `who`, `role`, `context` (`run_back`, `rejoin`, `straggler`, `recovery`, `stuck_enemy`), `reason` (as in `run_back` fallback, `rejoin_deaths` and `combat_flag` among them; `stuck_enemy` - the bot was taken out of its fight with an enemy the session leaves out of its combat rule, the leader in place and the others to the leader; `escalation` - the recovery brings a bot that kept falling behind; `teleport_return` - `RunBackOnFoot = 0`: a dead bot released outside the dungeon is put back at the entrance), `from_map`, `from_x/y/z`, `to_map`, `to_x/y/z`, `distance` (-1 across maps) - every teleport of a party bot; a real player is never moved |
| dead bots | `dead_member_state` (v2 only, every 15 s per dead bot) | `name`, `role`, `map`, `ghost`, `x`, `y`, `z`, `moving`, `has_corpse`, `corpse_map`, `corpse_dist`, `leader_dist` |
| leader path | `position_sample` (v2 only) | `moving`, `in_combat`, `far_followers[]` (followers over 30 yd from the leader: `name`, `role`, `dist`, `x`, `y`, `z`, `los`, `alive`, `moving`, `sitting`, `in_combat`, `motion` = movement generator type) (+ envelope position) |
| walk decision | `path_decision` (v2 only) | `kind` (direct / direct_rejected / path_end / short_detour / route_waypoint / probe / no_path), `objective`, `dest_*`, `move_*`, `path_type`, `path_points`, `path_length`, `path` (<= 16 `[x,y,z]` points). The recorded path is the one the leader is sent along (for probe/no_path it is computed for the record) |
| party | `party_roster` (v2 only, first guard pass) | `members[]`: `name`, `guid`, `role`, `class`, `level`, `leader`, `bot` |
| fight | `fight_started`, `fight_ended` (v2 only) | `fight_id`; end: `duration_ms`, `units`, `killed`, `leader_alive` |
| combat_add_joined | `combat_unit_joined` (v2 only) | `fight_id`, `unit` {guid (per-instance counter), spawn (world DB creature.guid), entry, name, x, y, z}, `level`, `elite`, `in_pack`, `pack_id`, `victim` |
| mob_died | `mob_died` (v2 only) | `fight_id`, `unit` |
| mob_fleeing | `mob_fleeing` (v2 only) | `name`, `entry`, `spawn`, `health_pct`, `x`, `y`, `z`, `fight_id` - a fight member started running for help (flee for assistance) or fleeing; once per unit and fight |
| moon outcome | `cc_outcome` (v2 only, once per moon: landed or released) | `outcome` (`landed`, `released_timeout`, `released_absolute`, `released_last_enemy`), `name`, `entry`, `spawn`, `marked_ms`, `in_combat`, `health_pct`; `spell_id`, `spell`, `caster` when a breakable crowd control aura is on the target; `casters`: per party bot with the combat `cc` strategy `name`, `class`, `alive`, `dist`, `los`, `can_cast`, `casting` (spell id, 0 = none), `targets_it`, `moving` |
| pack_killed_elsewhere | `pack_killed_elsewhere` (v2 only) | `pack_id`, `name`, `entry` - the current step's pack counts as done because a unit of its entry spawned at its spot died in an earlier fight and nothing alive is there |
| spawn_spot | `spawn_spot` (v2 only) | `name`, `step`, `spot`, `spots`, `how` (`live`: the spawn alive in this instance, `next`: nothing at the previous point) - the walk to a boss with several spawn points moved to another of them |
| objective_absent | `objective_absent` | `name`, `step`, `entry`, `spots` - an optional named mob has no living creature at any of its spawn points in the instance; the step is passed at once with this outcome of its own: not an objective failure (no `objective_skipped` / `objective_failed`, no failure round) and not a skipped stop of the route; also written as a v1 event |
| player absence | `player_absence_start`, `player_absence_end` (v2 only) | The module's own clock of the player's absence in a session a player started - one start and one end per absence, written from the guard pass (every ~2 s) whatever state the leader is in. Start: `why` (`left_group`, `offline`, `dead`, `other_map`, `beyond_leash` - the first that applies, in this order (leaving the group before a disconnect or a death), when the first pass that misses the player sees it; it can change while the absence lasts; `other_map` and `beyond_leash` are measured from the leader and start an absence only while the leader is alive, in the world and on the dungeon's map - while it is dead, in the graveyard's map or on its way back, such passes neither start an absence nor count as the player being back, and an open absence does not run: its clock leaves those passes out), `distance` (to the leader in yards, -1 on another map), `state` (the leader's state). End: `ms` (how long the player was away, until the pass that saw it back, the frozen time left out), `why` (the cause at the last pass that counted the player as missing - when it differs from the start's, the absence changed cause on the way), `back_ms` (the presence that closed it, 60000), `how` (`back_for_minute` - online, alive, in the group and within the leash for a minute of consecutive passes; a shorter return, a fight or a recovery in between neither ends the absence nor writes an event), `state`. A session that ends first (stopped, failed) writes no end. A player marked away but present is not absent (`session_stalled` reports the mark's time) |
| recovery_failed | `recovery_failed` | `reason` (the recovery reason that ended the run), `member`, `player_wait` (true: the wait for the player ran out - `reason` is `master_unavailable` or `master_too_far`), `why` (the absence's cause at its last counted pass: `none` when no absence is open), `away_ms` (how long the player has been away, 0 = not away), `bound_ms` (15 minutes for a player wait, else 0) (+ `detail`); the run ends as failed (failure reason `player_missing`, `internal_invariant` for `leadership_lost`); also written as a v1 event |
| recovery_walk_stopped | `recovery_walk_stopped` (v2 only) | `reason` - the recovery ended while the leader was still on its walk back to a straggler; the walk was stopped |
| boss_killed | `boss_killed` (v2 only) | `name`, `step`, `entry`, `current_step` - a route boss died (also while another step was worked on: the step is then skipped as done) |
| member_died | `member_died`, `member_revived` (v2 only) | `name`, `guid`, `role`, `leader`, `x`, `y`, `z`, `fight_id`, `attackers`; died: `party[]` - each other member's `name`, `role`, `dist`, `los`, `alive`, `health_pct`, `mana_pct`, `casting`, `attackers` |
| pull_members_resolved | `pull_members_resolved` (v2 only, pack locked on engage) | `pack_id`, `objective`, `requirement`, `boss`, `expected_entry`, `pack_x/y/z`, `core_members[]` (units) |
| combat_anchor_set | `combat_anchor_set` (v2 only, at the start of every fight) | `kind` (fight_start / boss_home / held_at_fight), `x`, `y`, `z`, `radius`, `boss_home_dist` |
| state | `state_transition` | `from`, `to`, `reason`, `after_ms`, `objective` (+ `detail`) |
| pack | `pack_state` | `pack_id`, `name`, `type`, `boss`, `optional`, `from`, `to` (+ `detail`) |
| run_started / run_ended | `start`, `stop`, `canary_stop`, `test_result` | `detail`; `start` also `context` and `run_back` (true: dead and straggling bots of this run come back on foot - `run_back` / `member_teleport` events) |
| player hold | `player_hold` (v2 only) | `phase` (`start`, `end`), `who` (the session's player), `distance` (from the leader, start), `absent_ms` (the player's absence clock, start), `ms` (how long the party held, end), `player_alive` (end), `state`, `in_combat` (start) - the session's player is dead within the leash: the leader stands where it is, does not follow the corpse and opens no pull, a fight that is running goes on. One pair per hold; not progress for the stall watch. A dead player beyond the leash, a ghost on its way back and an offline player are `player_absence_start` / `player_absence_end` only |
| simulated player | `sim_player` | `who`, `action` (`lag`, `still`, `away`, `die`, `logout`, `leave`, `teleported`), `phase` (`start`, `end`, `back`, `online`, `resurrected`, `failed` for a logout that did not happen, `rejoin_failed` when it could not get back into its group after logging in, `skipped` for a logout in a dungeon-finder group (a bot leaving it on login would leave the dungeon); `observed` for a teleport of the simulated player during a session - the module never moves it, so this marks a teleport by something else; `resurrection` when that teleport is the core moving it to where a resurrection it accepted was cast), `ms`, `planned_ms`, `seed` (+ `from_map`, `to_map`, `to_x/y/z` for `teleported`) - the script of a validation party's simulated player (`ValidationSimPlayer`, test tool). Every absence (`lag`, `still`, `away`, `die`, `logout`) has one `start` carrying its planned duration (`ms` = `planned_ms`; for `die` the planned wait before it revives, also for a death the dungeon dealt) and its measured end, with `ms` = the time actually passed since the start and `planned_ms` = the plan: `end` (lag, still, away), `back` / `resurrected` (die: revived by the script / by a party resurrection), `online` (logout: in the world again; `back` is the moment the login was asked for, `failed` a logout that did not happen). The durations are those of the script times `ValidationSimAbsenceScale` / 100. An event the run's record could not take at its moment (its leader not resolvable for an instant, for example while a bot's login resets the party's strategies) is held and written once, in order, as soon as it can be - at most 60 s later - with `delayed_ms` (how long it waited); `who` of an offline character is its name as last seen |
| queue run end | `queue_run_end` (v2 only, once per queue-origin run) | `branch` (`finished` - the dungeon finder reports the dungeon finished, the bots leave later; `route_done` - the dungeon is fully modeled and its route done, the finder does not show it finished; `model_done` - the modeled route is done, parts of the dungeon are not modeled; `route_ended` - the route ended short), `finder_state` (the dungeon finder's state of the group when it was read: `none`, `rolecheck`, `queued`, `proposal`, `boot`, `dungeon`, `finished_dungeon`, `raidbrowser`), `finder_finished`, `route_complete`, `route_outcome` (`complete`, `partial`, `blocked`, ...), `route_scope` (`full`, `partial_model`, `no_mandatory`), `unmodeled_parts`, `player_in_group` (a player is recorded for the run), `since_route_end_ms` - written from the world update (the finder is read there) a few seconds after the route's end, with the run's `run_id` and an `event_seq` that continues the session's. Only a finished dungeon (`finder_finished`) ends with the bots leaving; every other branch hands the lead back and the party stays |
| queue break-up | `queue_breakup` (v2 only, queue-origin runs) | `phase`: `scheduled` (the finder reports the dungeon finished; `delay_ms` until the bots leave, `trigger` `route_end` or `finder_finished_later` - the party finished the dungeon after the route's end, `since_route_end_ms`), `carried_out` (`bots` that left the group, `waited_ms` since it was scheduled, `since_route_end_ms`, `player_in_place` - the player is still a member of the group, `members_left` in the group afterwards), `dropped` (nothing to carry out: `reason` `group_gone` or `player_left`, `classified` - `queue_run_end` was written already, `since_route_end_ms`). Written whenever a queue run's route ended while a group was watched; a group that never gets finished (the party leaves, the player goes) ends with `dropped` |
| leader disconnected | `leader_disconnected` (v2 only) | `how` (`hard_disconnect` - the leader bot logged out; `leader_not_in_world` - out of the world past the limit), `last_state`, `ms_gone` (how long it was out of the world; 0 = not measured, a logout), `position_known` (+ `detail`) - the run's terminal event when its leader left the world: no AI is left to stop the session, so the world update writes it (at the leader's logout, or in the guard pass for a leader the object map no longer has) with what the session last knew of the leader (map, instance, last sampled position; `alive` false) and outcome `failed` / `infrastructure` / `leader_disconnected` (a run already `partial` keeps that outcome) |
| route_step_* | `route_selected`, `reached`, `objective_*`, `skip_stuck`, `route_complete` | `detail` |
| pull lifecycle | `pull_state`, `pull_start`, `pull_established`, `pull_failed`, `pack_resolution`, `pack_reset` | `detail` |
| pack_far_unit_ignored | `pack_far_unit_ignored` (v2 only, once per pack) | `pack_id`, `name`, `entry`, `units` (living units of the row's entry that were not taken for it), `nearest_dist` (the nearest of them from the row's position, by spawn point or position), `state` (the pack's state after: `cleared` when corpses of the row's own group are there; `unknown` when none is left; `available` or `engaged` when a living unit that belongs to the row by position, or an add attacking the party, is the pack) - the row's own group is dead (a corpse that spawned at the row, or a remembered kill there, and no unit of the entry that spawned at the row alive) and the unit found has neither its spawn point nor its position within 30 yd of the row, so it is another group's |
| leash_hold | `leash_hold` (v1 `detail`: `<name> dist=<yd> why=pickup\|leash`) | the tank did not chase a target: `dist` from the combat anchor, `why=pickup` the target was beating a party member and stood beyond `PickupRadius`, `why=leash` it was not and stood beyond the leash radius |
| approach_hold | `approach_hold` (v2 only, once per hold, from whatever state it began in; not on a paused session) | `member` (the cut-off bot that is farthest), `healer`, `state` (the leader's state), `dist` (straight line to the leader), `level_diff` (height difference, yd), `sight` (line of sight), `closing` (coming closer to the leader), `enemy_dist` (to the nearest unengaged hostile creature on the leader's floor), and when the way along the navmesh was measured (only for a bot inside the soft range without sight of the leader) `path` (its length) or `no_way` (true: there is none) - a party bot is beyond the soft range and cut off from the leader (20 yd or more above or below, or a navmesh way twice the straight line) with an enemy within the pull range plus 10 yd; the wait ends with the `state_transition` back to `travelling` (`after_ms`), or - after 3 s when a cut-off bot is not coming, after 20 s at most - with a `party_fragmented` recovery whose walk orders (`run_back` `walk_order`) go to every cut-off bot |
| boss | `boss_prep`, `boss_combat`, `pack_state` of a boss pack | `detail` / structured `pack_state` |
| wipe / recovery | `wipe_*`, `recovery_*`, `checkpoint_restore` | `detail` |
| interaction | `interaction_state`, `door_*`, `use*`, `talk*`, `key_looted`, `area_trigger`, `event_assist` | `detail` |
| chest use | `use` (a chest, v1 detail text) | `loot_slots` (-1: no loot window opened), `attempt`, `chest` (`unopened`, `opened`, `looted`, `gone`), `held` (a party member holds an item that was in it), `dist_dm` (leader to chest, tenths of a yard), `in_reach` (the leader is within the chest's interaction distance), `verdict` (`done`, `retry`: another attempt after 3 s, from within 2.5 yards of the chest, `fail`) - one line per attempt, at most three; `objective_retry` / `objective_failed` with `why` `use_not_looted` only after a `fail` verdict |
| talk target gone | `talk_not_ours`, `talk_target_dead`, `talk_target_missing` (v2 payload) | `name`, `step`, `entry`, `why` (`missing`: not known dead, `lost`: not found at its spot for a minute, `effect_done`, `not_ours`, `wait_respawn`, `dead`), `outcome` (`skipped`, `done`, `failed`, `waiting`), `corpse` (a body of it is in the world), `hostile` (its faction is hostile to the leader), `respawn_in_s` (-1 = none or unknown), `wait_left_s` (what is left of the step's event wait), `at_spot_s` (seconds the leader has stood within 60 yards of the step's spot without finding the NPC) - a talk step whose NPC is not alive or not there. `talk_not_ours` (also written for an NPC alive and hostile, without payload): dead and hostile to the party, the step is skipped on the spot. `talk_target_dead`: `done` (the effect the talk is for, the door it opens, is already in the world), `failed` (dead for good; the objective fails at once, `why` `talk_target_dead` in `objective_retry` / `objective_failed`) or `waiting` (a respawn is due within the wait left). `talk_target_missing`: the NPC is not known dead - `waiting` (written when the wait starts; the wait is bounded by one minute at the NPC's spot, and by `EventWaitSeconds` as a whole), `done` (what the talk is for is already in the world: a door row of the route lists the NPC as its opener, `opener=<entry>` in its note, and that door is open) or `failed` (a minute at the spot without finding it; the objective fails through the usual retry rounds, `why` `talk_target_missing`) |
| integrity | `unexpected_teleport`, `instance_validity_restored`, `strategy_restored`, `telemetry_dropped` | `detail` |
| walk_blocked | `walk_blocked` (v2 only, after 30 s, then every 5 min while it lasts) | `detail`, `reason` (`standing_with_stale_combat`), `blocked_ms`, `combat_refs`, `attackers`, `has_victim`, `refs[]` (up to three units the leader is in combat with, nearest first, off-map last with distance -1: `unit`, `distance`, `alive`, `evading`, `has_victim`) - diagnostic: the brain says travelling, the leader stands outside a door or event wait, and its combat flag has no enemy behind it |
| stuck_enemy | `stuck_enemy` (also a v1 row; not a progress event for the stall watch) | an enemy that holds a fight and takes no damage, and what was done about it; `phase` is one of `detected`, `retarget`, `cleared`, `ignored`, `restored`, `objective_failed`, `walked_on`, `held`; every phase but the last two carries `unit` (`guid`, `spawn`, `entry`, `name`, `x`, `y`, `z`). A unit is judged only while a fight is watched (`FightWatchApplies`), as the last enemy: no kill for 20 s, and every other enemy untouched for 20 s. Its own clock restarts for as long as another enemy is still being fought, so a unit that waited its turn does not count that wait, and a held (excused) enemy counts as still active, so while one is crowd controlled, shielded or the like nothing else of the fight is judged. Any drop in its health between two passes is damage; the clock also holds while it is excused (crowd controlled, shielded, immune to damage by aura or flag, evading, running away, not attackable, swung at by a party member that can reach it - a melee victim within 6 yd or a cast or shot in progress within 40 yd, in sight - while the core does not say it cannot reach its target; that excuse holds for 3 minutes without a drop in its health, then the unit is judged from the start of the swings and no longer counts as active for the others) and while the party is still closing in. Found: `unreachable` (the core says it cannot path to its target) and no damage for 45 s, or no damage for 120 s while reachable. A unit the route needs (`required`: a dungeon boss, a locked member of the current pack, the creature the current step is about) is judged only on `unreachable` for 180 s; the objective policy acts on it while it belongs to the step it was first seen for (`belongs_to_step`); once that step is skipped, or when it is another step's unit, it is left out like any other unit that the core lets no hit through. `detected` is the snapshot, at most 5 per unit: `health_pct`, `health`, `max_health`, `attackable`, `evading`, `unreachable`, `crowd_controlled`, `immune_flag`, `fleeing`, `core_ignores_damage` (the core's own gate: evading or cannot reach its target, so every hit becomes an evade), `damage_immune`, `shielded`, `party_attacking`, `polymorphed`, `seen_by_leader`, `in_combat`, `ms_no_damage`, `ms_unreachable`, `ms_tracked`, `ms_since_kill`, `fight_id`, `fight_ms`, `required`, `required_why` (`boss`, `pack`, `step`, empty), `belongs_to_step`, `victim`, `victim_role`, `victim_in_party`, `victim_real_player`, `cannot_reach` (whom it cannot reach), `threat_list_size`, `motion` (its movement generator type), `moving`, `leader_dist`, `leader_dz` (its height above the leader), `path_type` (the navmesh path type from the leader to it, `PATHFIND_*` bits), `best_party_yd`, `home_x`, `home_y`, `home_z`, `home_dist` (its spawn point), and `members[]` - every living party member: `name`, `role`, `bot`, `leader`, `dist` (to the unit), `los`, `sees_it`, `targets_it`, `victim_is_it`, `on_threat_list`, `spell` and `casting_at_it`, `autorepeat`, `moving`, `attackers`, `in_combat`, `health_pct`, `mana_pct`. `retarget` (`attempt`, `ms_no_damage`): the unit is made the skull target and the plan's primary again, our crowd control mark and its refusal are lifted, and the attack order is given; 2 attempts 20 s apart, one unit per pass, and none for a unit that cannot reach its target. `cleared` (`why`: `damage`, `excused`, `fight_changed`, `gone`, `rearmed`). `ignored` (`ms_no_damage`, `ms_unreachable`, `released[]`): a unit the route does not need, whose victim is no real player, and that was left out fewer than twice before, is left out of the module's combat rule - the brain, the readiness, the walk, the combat evidence, the fight scan, the pack tracking and the target plan no longer count it - and every party bot that fights it (victim, attacker, combat reference or on its threat list) is taken out of the fight by a same-map teleport (`member_teleport`, reason `stuck_enemy`; the leader in place, the others to the leader), which ends their combat and threat. `restored` (`why`: `damaged` it lost health, `harmed` the one it fought lost health or died, `victim` it fights a party member again 6 s after it was left, `moved` it left where it was left by 6 yd while it can reach somebody, `time` after 10 minutes; `ms_ignored`, `moved_yd`, `restores`, `victim`, `victim_in_party`, `health_pct`): it counts again. A unit that died is forgotten. `objective_failed` (`required_why`): the unit goes to the objective failure policy (`objective_retry`, `objective_skipped` or `objective_failed` follow, with the reason `stuck_enemy`). `walked_on` (`ms`, `step`): after `ignored`, the brain is Travelling again - the time from leaving the unit out to the party walking on. `held` (`ms`, `state`, `holders[]`: `name`, `leader`, `bot`, `combat_refs`, `attackers`, `rule_counts`): a minute after `ignored` the brain is still not Travelling - who still holds a combat flag, and whether the module's rule counts it |
| session_stalled | `session_stalled` | `ms_since_event`, `ms_since_move`, `objective`, `readiness`, `moving`, `in_combat`, `combat_with_enemy`, `combat_refs`, `refs[]`, `pull_state`, `walk_step_ms`, `interaction` (interaction state), `player_away_ms` (how long the player has been away, 0 = not away), `player_afk_ms` (how long a present player has been marked away, 0 = not marked); a stalled fight adds `fight` (true), `fight_limit_ms`, `ms_since_damage`, `fight_id`, `fight_ms`, `fight_units`, `fight_killed`, `fight_members[]` (every living party member in combat, a real player included: `name`, `role`, `bot` (a party bot the module may act on, not a real player), `leader`, `distance` to the leader, `enemies` it has in reach, `attackers`, `combat_refs`), `stuck_enemy` (the ladder when the fight stalled: `tracked[]` - each tracked unit's `guid`, `rung`, `excused` (why its clock is held), `required`, `attempts`, `ms_no_damage`, `ms_unreachable` - and `ignored[]`, the units left out), `fight_enemy_count` and `fight_enemies[]` (up to five, nearest to the leader first: `unit`, `distance`, `alive`, `health_pct`, `attackable` (for the leader), `evading`, `unreachable` (it cannot reach its target), `crowd_controlled`, `immune`, `in_combat`, `target` (name, empty = none), `target_in_party`) (+ `detail`) - no progress event and no leader movement for 5 minutes in a watched state (waiting ready, travelling, pre-pull, pulling, post-combat, boss preparation) outside a pause, a bounded wait (an interaction in progress or issued, a step's event wait) and a wait for the session's real player (a session a player started whose master is dead, offline, out of the group or too far (beyond the leash or on another map), for up to 15 minutes of that absence, or marked away, for up to 15 minutes of the mark - never AutoBot Canary sessions); the stall clocks restart while the wait lasts, so the stall ends the session 5 minutes after the wait's bound; time outside a watched state does not count. `player_absence_start` / `player_absence_end` are not progress. A progress event is any event except the samples and diagnostics that say nothing has moved on - the list is `LivenessCountsEvent` in `DungeonLeadKernels.h`, the one place it is kept. A fight (combat, boss combat) is watched separately, with a limit of 10 minutes, outside a pause and the same wait for the real player (the limit counts from the end of that wait): it stalls when for 10 minutes there has been neither a kill (`mob_died`, `boss_killed`: the only events that count in a fight, `FightCountsEvent`) nor damage - the enemies holding the fight (what the living party members in combat fight, within reach) losing at least a hundredth of their total health below the lowest they have had since the set of enemies last changed; the leader's movement is not progress, and neither is anything an enemy that keeps evading, fleeing or reappearing writes over and over (target plans, crowd control marks, joins, deaths and revivals of members, pack and pull changes, `waiting`, `leash_hold`, `dead_member_state`) - and no bounded wait exempts it. The run ends as failed (`session_stalled`); also written as a v1 event |
| drop | `drop` (v2 only) | `phase` (`jump`, `landed`, `gave_up`, `refused` - once per verdict and step, `placed` - a member whose jump did not bring it down in 8 s is put on the landing), `who` (`leader` or the member's name); leader jump/refused: `verdict`, `fall`, `water` (landing in deep water), `fall_damage` (someone in the party takes fall damage: a real player or a self-bot), `horizontal`, `gain`, `end_gap`, `in_sight`, `sight_blocked` (`out` - from head height out to the point above the landing, `down` - from there to the landing, empty when seen, `unchecked` when the verdict came before the sight check; static M2 doodads of the map do not block, terrain, WMO buildings and all game objects do), `on_mesh`, `below_complete`, `connected`, `party_min_health`, `attempt`, `to_x/y/z`; landed/gave_up: `ms`, `z`, `to_z`; placed: `who`, `z`, `to_z`; member jump: `fall`, `to_edge` - the navmesh offers no path to the objective below (no path, or a partial one that ends where the leader stands or makes no progress) and the ledge probe (every 3 s at most, up to 4 landing candidates judged with path searches) finds a floor or deep water (2 yd, 4 yd with fall damage in the party) a drop below within 6 yd on one of 12 bearings, on a floor not linked to the edge; the leader jumps down; bot members on the ledge follow. Height limit 12 yd onto ground when someone takes fall damage, 40 yd into deep water or for a party of bots only |

Combat evidence (`fight_*`, `combat_unit_joined`, `mob_died`, `member_*`) comes from the session
guard on the world thread every ~2 s: the party members' current attackers and alive flags - no
world scans. A unit that joins and dies between two passes is not seen; times are ~2 s accurate.
Still on `detail` text (next increments): objectives, wipe/recovery reasons, interactions.

## 5. Position sampling

`position_sample` for the leader only, from the session guard (every ~2 s on the world thread, not
an AI tick). A sample is written when the leader moved >= 3 yd since the last one, after >= 3 s of
still moving, or whenever the state or route step changed; standing still writes nothing
(`DungeonLeadKernel::ShouldSamplePosition`). At run speed that is one sample per guard pass, about
30 per minute while walking.

## 6. Fixtures

`tests/fixtures/run_reconstruction/` holds sanitized v1 (and, once runs exist, v2) telemetry of
representative runs - clean full route, wipe and recovery, unexpected adds, interaction, objective
failure, campaign timeout - for the replay tools' tests. Only bot names and dungeon data; no
account or server details.

## 7. Performance

Watch per campaign: v2 bytes per run, events per minute, buffer size at flush, dropped lines. The
target is zero `telemetry_dropped` in validation campaigns.

Measured on one validation campaign (16 runs, 4 parties at a time):

| | median | max |
|---|---|---|
| events per run | 1072 | 2970 |
| bytes per run | 769 KB | 2.1 MB |
| events per minute (one party) | 45 | 59 |
| KB per minute (one party) | 32 | 41 |

Average line 730 bytes. With four parties that is ~240 lines a minute against a 20 000-line buffer
flushed every ~2 s: no `telemetry_dropped` in v1 or v2, nothing in Errors.log. The v2 file grows
~15 MB per 16-run campaign and is not rotated yet.
