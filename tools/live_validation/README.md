# Live validation

Runs a set of dungeons one after another with a fresh bot-only test party at each dungeon's LFG
target level and logs one result line per dungeon. Built into the module; nothing to install.

## Requirements

- mod-playerbots' AddClass bot pool (offline characters of each class; the test party is a
  Protection warrior, a Holy priest and a warrior, mage and rogue as dps).
- `AiPlayerbot.DungeonLead.ValidationParallel` (3) dungeons run at the same time, each with its own
  party of 5 bots from the pool; also capped by `CanaryMaxConcurrent`. A run ends when its session ends: route end,
  a failure, or `AiPlayerbot.DungeonLead.CanaryTimeoutMinutes` (45 by default - raise it for full
  clears of long dungeons).

## Run

From the worldserver console or SOAP (GM level):

```
.dungeonlead validate 4 6 1 8          # tier 1 from validation_set.tsv
.dungeonlead validate status
.dungeonlead validate stop             # ends the campaign and releases the test bots
```

Without console or SOAP access, `AiPlayerbot.DungeonLead.ValidationAutostart = "4,6,1,8"` starts
the same campaign 2 minutes after the world starts. `AiPlayerbot.DungeonLead.ValidationRepeat`
queues the list again whenever the queue runs empty (0 = until stopped), so freed slots keep
starting runs and the server stays at the campaign's parallelism.

`DungeonLeadDebug.log` gets `[DungeonLead][Validation]` lines; each dungeon ends with
`RESULT lfg=<id> started=<0|1> ended=<0|1> minutes=<n>` and the campaign with
`RESULT campaign finished`.

## Summarize

```
tools/summarize_runs.py DungeonLeadSessions.csv DungeonLeadRuns.csv --since "YYYY-MM-DD HH:MM"
```

prints one block per run (result, bosses cleared, objective failures, wipes, recoveries,
interactions) and an `ALERT` line for anything that should never happen in a healthy run. The results
table of `README.md` and `docs/dungeons.md` is refreshed with `tools/results_table.py` (see
`tools/run_replay/README.md`).

## Maturity levels

Used in campaign summaries (`docs/dungeons.md` uses the replay levels):

| Level | Meaning |
|---|---|
| Untested | route data only |
| Smoke | ran >= 10 min, no crash or invariant alert |
| Partial | real route progress and at least one boss killed |
| Full route | route end reached, every boss and required objective done |
| Verified | full route at least twice with no failure that needed a fix |
| Blocked | a known blocker stops the route (named in the matrix) |
