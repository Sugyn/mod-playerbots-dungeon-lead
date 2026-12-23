# Dungeon scan

A test tool. It answers, from the running game and not from data tables, the questions a route needs answered
before a dungeon is run: where is a player stopped that a bot is not, which doors are closed, which creatures are
really there and where do they walk, what wakes for a character of the party's level, and what can see what.

The case it exists for: a bot walks the navigation mesh, and the mesh knows nothing of game object models. A closed
door stands in the way of a player and not of a bot, so a route can lead a party through a door that only the bots
get through. The scan finds such places for any dungeon that has a route, before a campaign runs it.

## What it does

`.dungeonlead scan <lfgId> [lfgId...]` (worldserver console, or `ScanAutostart`) takes one test bot of the pool, sends
it alone into a fresh instance of the dungeon and, row by row, goes along the dungeon's route the way the route's leader
would:

1. At the start, every game object and creature of the dungeon's spawn lists is written down: what the game has made
   of it (present or not, state, flags, lock, phase, position, collision model on or off) next to what the database
   says.
2. For every leg between two route rows the way a bot walks is searched with the game's own path finder (a long way in
   several pieces, as a bot's walk is). The way is cut into rays at two heights, and every ray is tested against the
   dynamic collision tree, which holds the models of game objects: a closed door, a gate, a prop. A hit is named (which
   game object, entry, state), noted with its place along the way, and judged against the route (below).
3. For every creature that is alive, in the bot's phase, hostile and aggressive, the scan finds the stretches of the way
   within its aggro range for the bot's level (the game's own range, with the server's aggro rate) and no more than
   3 yards above or below it, and asks the game whether the creature would see the bot there.
4. The bot is put at a spot every `ScanStepYards` along the way and at the row, so the creatures near it are awake
   (a creature moves only while a player is near). At a row its stay (`ScanDwellSeconds`) samples the positions of the
   creatures that patrol or wander near it, and the states of the doors, levers and buttons around it are written.
5. Sight lines from a probe file (`ScanProbeFile`) are tested: static models only, game object models only, and the
   core's own test, which is what a creature's aggro check uses.

It does not fight, open, use or move anything. It never casts. Doors stay closed: the scan shows what a player meets.

## The bot

A leased test bot of the pool (a warrior; the class does not matter), at the dungeon's finder level. It is safe on the
route for these reasons, in the order of their weight:

- it is immune to creatures, the state the pool already puts a waiting bot in: a creature's attack check refuses a
  target that is immune to creatures, so nothing in the dungeon attacks it and nothing is pulled;
- its AI is made to wait again at every update of the scan, from the entry to the exit, so it does not follow, loot,
  fight, wander or talk;
- it has no group (one left over from an earlier test is left first) and the module has no session for it, so nothing
  leads or recovers it; the pool's care of waiting bots leaves it alone for the whole scan;
- it is moved only by the scan, with near teleports inside the instance, to spots on the way the leg's path search
  found; it never touches a door or a lever;
- the instance is a fresh one (the bot's saves are dropped first) and the bot leaves it when the scan ends or is
  stopped: it is sent out once any teleport it is in has landed, and only then released.

No game master account, command or flag is involved in the instance: the console command only queues the scan.
No real player is in that instance, and the bot is in no group.

### The hourly instance limit

Every scan makes a new instance, and the game lets one account open only so many instances an hour
(`MaxInstancesPerHour` of the world settings; a teleport over the limit is refused without a word). A scan therefore
takes a character of the account with the fewest scan entries in the last hour, and of those the one that entered
longest ago, so successive scans (and a queue of dungeons) go through the accounts of the pool in turn. The module
counts only its own scan entries: instances that campaigns or test parties opened with the same accounts are not
known to it, so the limit can still be reached and the entry then fails (`entry_failed`). A scan that finds every
account at the limit for scans ends as `no_bot` without entering; wait, or raise the limit of the world settings for the
time of the tests.

## Cost

The scan runs on the world thread in pieces; one world update runs pieces only until `ScanTickBudgetMs` (3 ms by
default) are spent, and the scan runs at most ten times a second. One piece is one path search, a chunk of 48 objects of
the snapshot, a ray, or the aggro test of one creature; a path search is the largest piece and can run a little over. A scan of a dungeon of 25 route rows takes a few minutes of game time, mostly the dwells; the
file is a few hundred kilobytes. Only one scan runs at a time, and not while a validation campaign or test session
runs.

## How to run it

1. `AiPlayerbot.DungeonLead.ScanEnabled = 1`, restart.
2. Optional: write a probe file (see [Probes](#probes)) and put its path in `ScanProbeFile`.
3. In the worldserver console: `.dungeonlead scan 6` (one or more finder ids; `status`, `stop`).
4. The file `DungeonLeadScan_lfg<id>_<UTC time>.jsonl` appears in the server's log directory.
5. Judge it: `python3 tools/scan_check.py <file>`. Exit 0 = nothing on the route stops a player that no route row
   opens; 1 = a hit or an incomplete scan; 2 = unreadable input. Run this before the dungeon goes to a campaign.

## The gate

`tools/scan_check.py` fails when a blocker (a game object whose model a leg's way runs into) is not opened first by the
route:

| verdict | meaning |
|---|---|
| `door_row_before` | a route row of kind `door` for that game object entry, within 10 yards of the blocker, comes at or before the leg's first row |
| `door_row_at_arrival` | the leg ends at that door row and the hit is within 8 yards of the leg's end (the leader opens the door on arrival) |
| `use_row_object` | the leg ends or starts at the `use` row of the blocker itself, such as an altar, and the hit is within 8 yards of that row (the leader stops beside the object) |
| `boss_row_before` | the door's data (`data/route_doors.tsv`) names a creature whose death opens it, and a boss row of that creature (or of the unit its note names with `encounter=`) comes at or before the leg's first row |
| none | a failure: a player stands in front of it |

It also fails for a scan that did not run to its end, for a scan of rows other than the route's now (scan again after a
route change), for a leg with no record, and for a hit no game object could be named for. A leg with no navigation
path and a leg whose path ends more than 10 yards from its row were not judged (nothing is known of the way past the
end of the path), so they fail too; the summary line counts both. `--allow-incomplete` turns them, and a scan that did
not run to its end, into warnings (only the legs that were walked and judged count then). A bot that stood far from its
row and a door that was not closed at the start are warnings. An input that lacks a key the tool needs ends with
exit 2 and a message, not a stack trace. A blocker that is meant to stay is listed with its reason in `ACCEPTED` of the tool.

The tool and the module judge a blocker by the same rule (the module writes its verdict as `cover`, which the tool
recomputes from the route table; a difference is a warning), except `use_row_object`, which only the tool knows.

## The file

JSON Lines, one record per line; `record` names the kind. Coordinates are world coordinates in yards.

| record | content |
|---|---|
| `scan_start` | schema, dungeon, map, instance, difficulty, the bot's level and phase, the server's aggro rate, the settings in force, counts |
| `row` | the route rows the scan walks: step, kind, entry, name, spot |
| `go` | one per game object spawn of the dungeon: spawn id, entry, `present`, the database's spot and state, and for a present one name, type, `state` (0 active, 1 ready/closed, 2 alternative), lock id, flags, `has_model`, `model_on`, spot |
| `creature` | one per creature spawn: spawn id, entry, `present`, the database's spot, phase and movement; for a present one `alive`, `visible` (to a phase-1 player), spot, movement type, reaction state, `hostile`, `aggro_range` for the bot's level |
| `probe` | the answers to the probe file's lines: `los_static`, `los_dynamic`, `los_core` |
| `leg` | `from_step`, `to_step`, `path_type` (the path finder's bits), `no_path`, `length`, `end_gap`, `poly` (the walked way), `blocks` (each: `spawn_id`, `entry`, `name`, `type`, `state`, `along`, `hits`, `at`, `go_at`, `cover`), `unnamed_hits`, `aggro` (creatures that would wake for the bot on the way: spawn id, `dist`, `along`, `range`, `los_static`, `los_core`, `moving`) |
| `arrive` | at a row: where the bot stood, `go_states` (spawn id, state, model on) of the doors, buttons and models within 40 yards |
| `sample` | during a dwell: `[spawn id, x, y, z]` of the moving creatures within the sample radius, `t_ms` into the dwell |
| `scan_end` | `end` (`complete`, `no_bot`, `entry_failed`, `wrong_difficulty`, `hop_failed`, `bot_lost`, `stopped`, `timed_out`), counts |

## Probes

A probe file has one line per sight line: an id without blanks, then the x, y, z of the first spot and of the second,
separated by tabs; `#` starts a comment. Both ends are tested 2 yards above the given spot. The answers are written
to the scan file as `probe` records.

## Limits

- The scan sees what the game has at that moment of that instance: scripts that open a door later (a boss, a lever, an
  event) have not run. The gate therefore needs the route's door and boss rows to say what opens a door.
- A creature that a script summons is not in the spawn lists and is not written. A creature moves only near the bot, so
  a patrol is sampled only at the rows (and passes the hops of the legs).
- The aggro test uses the game's own range for the bot's level; it leaves out auras that change a range and the creature's
  combat reach. The way tested is the path finder's way from the previous row, which is the way a bot takes, not
  the way a player on foot would choose.
- Rays run at two heights; a model lower than 0.6 yards or entirely between the heights is missed.
- The bot's AI is held through the pool bot's own interface from the world thread; a bot that moves anyway shows as a
  row where `bot_off` is large (a warning).
