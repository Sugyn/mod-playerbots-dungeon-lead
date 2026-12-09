# Testing tools

Everything on this page is for people who test the module or work on it. A normal server does not
need any of it, and its settings should stay at their defaults.

## What the module offers for testing

- **Validation campaign.** The server runs a list of dungeons one after another (or several at the
  same time) with fresh bot-only test parties and writes one result line per dungeon. Details,
  requirements and the maturity levels: [tools/live_validation](../tools/live_validation/README.md).
- **Simulated player.** A bot in a validation party can play a seeded, scripted "player": it
  follows, lags behind, stands still, goes away, dies, logs out and back in, leaves the group, or
  runs out of mana and says so in party chat (`oom`, later `ready`), as a client would send it.
  The module treats it like a real player. This lets a campaign test the party's wait for a player
  without a human.
- **Dungeon finder start.** With a simulated player, a validation party can join the dungeon finder
  as one group, so the run starts the way a queued player's run does.
- **AutoBot Canary.** Unattended starts of runs on bot-only groups that queue for an allowed dungeon.
- **Run replay.** Python tools that turn the module's telemetry into a timeline, a verdict and
  campaign summaries: [tools/run_replay](../tools/run_replay/README.md). The telemetry format is in
  [telemetry-schema-v2.md](telemetry-schema-v2.md).

## GM commands

These commands need a GM account (an account with game master rights). Type them in the game or in
the worldserver console.

| Command | Effect |
|---|---|
| `.dungeonlead validate <lfgId> [lfgId...]` | runs the listed dungeons with fresh bot-only test parties, one result line each |
| `.dungeonlead validate status` / `stop` | campaign status / stop and release the test bots |
| `.dungeonlead canarytest <lfgId> [groups]` | makes idle bots queue for a dungeon so the AutoBot Canary takes the groups over (needs `CanaryEnabled` and the dungeon in `CanaryAllowedLfgIds`) |

`<lfgId>` is the dungeon's number in the dungeon finder; the route table
(`data/dungeon_routes.md`) shows it for every dungeon.

A heroic dungeon's id (for example 188, Hellfire Ramparts heroic) runs on heroic in both ways a
validation party is formed. A party sent in directly (the default, `ValidationQueue` 0) is set to the
difficulty of its dungeon before it goes in, with the saves of every difficulty dropped first, and runs
the route of that id; a party that goes through the dungeon finder (`ValidationQueue` 1) gets it from
the finder. When the instance still comes up on another difficulty, the run is not started: it is
recorded as failed with the failure reason `difficulty_mismatch` instead of running the wrong mode. The
run's `start` and `party_roster` events carry the difficulty the instance runs on
([telemetry-schema-v2.md](telemetry-schema-v2.md)).

### Test parties

Without a party set every validation run sends in the same party: five bots of one faction, a
Protection warrior, a Holy priest and a warrior, a mage and a rogue for damage. With
`AiPlayerbot.DungeonLead.ValidationPartySet` a campaign takes turns over these parties, each of one
faction, at the level of the dungeon finder entry:

| Party | Tank | Healer | Damage | Lowest level |
|---|---|---|---|---|
| P1 | warrior (Protection) | priest (Holy) | warrior (Arms), mage, rogue | - |
| P2 | paladin (Protection) | shaman (Restoration) | hunter, warlock, warrior (Fury) | 16: Hand of Reckoning |
| P3 | druid (bear) | paladin (Holy) | druid (Balance), rogue, priest (Shadow) | 16: the lowest level of the campaigns; the bear is a bear to mod-playerbots (no Cat Form below 20, Thick Hide 3/3 at 20 and 21 by a talent link) |
| P4 | warrior (Protection) | druid (Restoration) | paladin (Retribution), shaman (Enhancement), warrior (Arms) | - |
| P5 | death knight (Blood) | shaman (Restoration) | hunter, mage, death knight (Unholy) | 55: death knights start there |

A slot of the set is a party number, or `a/b` for party b where it can be formed, else party a. The
party of a run is a function of the run: the slots that can be formed at the dungeon's level are taken
in turn by the run's pass number, shifted by the dungeon's place in the campaign's list. With
`ValidationRepeat` 16 and `"1 2 3 4"` every party has four runs of every dungeon, in whatever order the
runs end, and a run that is tried again once keeps its party. Where a party cannot be formed (P2 and P3
below level 16, say) the others share its turns, so a dungeon of level 15 has 8 runs each of P1 and
P4. `"1 2 3 4/5"` puts P5 in the place of P4 from level 55 (the turns of that dungeon are
then P1, P2, P3 and P5, four runs each).

Every seat names its premade spec (the class's `Playerbots.PremadeSpecLink` index); the bot is set to
it unless the randomizer rolled it, and fitted out for it (spell ranks, gear, enchants and gems, glyphs,
consumables). A hunter, mage, rogue or warlock keeps the randomizer's spec, so a hunter's pet and a
warlock's soul shards are the factory's. `ValidationDpsSpec` does not apply to a party of the set.
Every tank has a ranged pull tool, the one mod-playerbots' own pull uses for its class: a warrior a
ranged weapon with ammunition (Heroic Throw from level 80), a paladin Avenger's Shield or Hand of
Reckoning, a druid Faerie Fire (Feral), a death knight Death Grip (the test tool teaches it: no
trainer or quest of the server's data does); a tank without it is not used. A bear under level 18
has no Faerie Fire (Feral) yet and so no ranged pull: it needs Growl and is sent in with the attack
order, as a bear of that level would be. The five seats of a party are characters of the pool, all of
one faction: the faction that has more parties' worth of free characters of the party's classes. On
the Alliance side every shaman is a draenei, on the Horde side every paladin a blood elf, and a druid
is a night elf or a tauren, so P2, P3, P4 and P5 can be formed in either faction. When none of the
set's parties can be formed at a dungeon's level, the single party is sent in, and its records say
`legacy` as `party_id`.

The party is recorded as `P1`-`P5`: in the `scenario_id` of every event (`lfg<id>-lvl<level>-p2-bot5-lfg-target-level`),
in `party_id` of the `start` and `party_roster` events and of the campaign's `run_result` and
`run_requeued` records. `python3 -m tools.run_replay.cli summary` pools the runs per party.

A player can also whisper the tank bot `startdungeon test`. It works like `startdungeon` and reports
one result line when the run ends.

## Settings

Use the full name with the prefix `AiPlayerbot.DungeonLead.`; where the file goes is described in
[configuration.md](configuration.md#how-to-change-a-setting).

| Key | Default | Range | Meaning |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.CanaryEnabled` | 0 | 0 / 1 | AutoBot Canary: take over bot-only dungeon-finder groups of allowed dungeons |
| `AiPlayerbot.DungeonLead.CanaryAllowedLfgIds` | `""` | - | comma-separated LFG ids the canary may act on; empty = none |
| `AiPlayerbot.DungeonLead.CanaryMaxConcurrent` | 1 | - | most simultaneous canary and validation sessions (one budget for both) |
| `AiPlayerbot.DungeonLead.CanaryTimeoutMinutes` | 45 | - | a canary session that reaches no end is stopped after this long |
| `AiPlayerbot.DungeonLead.MaxPartiesPerRun` | 5 | - | most parties one test-bot-pool run call forms, to avoid a login and teleport burst |
| `AiPlayerbot.DungeonLead.ValidationParallel` | 3 | 1-50 | dungeons `.dungeonlead validate` runs at the same time, each with its own party of 5 bots (also capped by `CanaryMaxConcurrent`) |
| `AiPlayerbot.DungeonLead.ValidationRepeat` | 1 | 0-1000 | passes over a validation campaign's dungeon list; 0 = until stopped |
| `AiPlayerbot.DungeonLead.ValidationAutostart` | `""` | - | LFG ids of a validation campaign started 2 minutes after the server starts; empty = off |
| `AiPlayerbot.DungeonLead.ValidationQueue` | 0 | 0 / 1 | validation parties go through the dungeon finder as one group (needs `QueueAutoStart` 1 and `ValidationSimPlayer` 1 or 2) |
| `AiPlayerbot.DungeonLead.ValidationDpsSpec` | 1 | 0 / 1 | 1 = a validation party's damage dealers get a damage spec (a warrior is Arms or Fury, never Protection; a priest is Shadow, a paladin Retribution, a shaman not Restoration, a druid not Restoration, and a Feral druid that tanks by its form or by Thick Hide gets the cat) and a bot whose spec stays a tank's or healer's, or that ends up with no talent points because the premade spec link for its class is not set, is not used; 0 = the randomizer's choice, as before |
| `AiPlayerbot.DungeonLead.ValidationPartySet` | `""` | - | the parties a validation campaign rotates over, e.g. `"1 2 3 4/5"` (see below); empty = the one party every campaign had |
| `AiPlayerbot.DungeonLead.ValidationSimPlayer` | 0 | 0-2 | 1 / 2 = a validation party's first dps / healer plays a simulated player that the module treats like a real one |
| `AiPlayerbot.DungeonLead.ValidationSimPlayerSeed` | 0 | 0-2147483647 | seed of the simulated player's script; 0 = from the clock |
| `AiPlayerbot.DungeonLead.ValidationSimAbsenceScale` | 100 | 100-2000 | the simulated player's absences last this percent of the script's own; 100 = unchanged |

## Tests of the module's own code

From the repository root:

```
bash tools/run_tests.sh
python3 tools/validate_routes.py
python3 tools/check_route_sql.py
python3 tools/check_repo_hygiene.py
```

[CONTRIBUTING.md](../CONTRIBUTING.md) explains what a pull request needs.
