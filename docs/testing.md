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
- **Dungeon scan.** A test bot stands at every spot of a dungeon's route and along the way between
  them and writes down what the game says there: what stops a player (a closed door the navigation mesh
  does not know), door states, creatures and their patrols, what wakes for a bot of that level, sight
  lines. A tool fails the dungeon when a player is stopped with no door row before it. See
  [scan.md](scan.md).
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
| `.dungeonlead scan <lfgId> [lfgId...]` | scans the dungeons one after another with one test bot (needs `ScanEnabled`; [scan.md](scan.md)) |
| `.dungeonlead scan status` / `stop` | scan status / stop it and release the bot |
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
runs end, and a run that is tried again (twice at most) keeps its party. Where a party cannot be formed (P2 and P3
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
The settings for a normal server are in [configuration.md](configuration.md). The rows for the party fit settings
and the capability table are explained in the two sections after this table.

| Key | Default | Range | Meaning |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.CanaryEnabled` | 0 | 0-1 | AutoBot Canary: take over bot-only dungeon-finder groups of allowed dungeons |
| `AiPlayerbot.DungeonLead.CanaryAllowedLfgIds` | `""` | - | comma-separated LFG ids the canary may act on; empty = none |
| `AiPlayerbot.DungeonLead.CanaryMaxConcurrent` | 1 | - | most simultaneous canary and validation sessions (one budget for both) |
| `AiPlayerbot.DungeonLead.CanaryTimeoutMinutes` | 45 | - | a canary session that reaches no end is stopped after this long |
| `AiPlayerbot.DungeonLead.MaxPartiesPerRun` | 5 | - | most parties one test-bot-pool run call forms, to avoid a login and teleport burst |
| `AiPlayerbot.DungeonLead.ValidationParallel` | 3 | 1-50 | dungeons `.dungeonlead validate` runs at the same time, each with its own party of 5 bots (also capped by `CanaryMaxConcurrent`) |
| `AiPlayerbot.DungeonLead.ValidationRepeat` | 1 | 0-1000 | passes over a validation campaign's dungeon list; 0 = until stopped |
| `AiPlayerbot.DungeonLead.ValidationAutostart` | `""` | - | LFG ids of a validation campaign started 2 minutes after the server starts; empty = off |
| `AiPlayerbot.DungeonLead.ValidationQueue` | 0 | 0-1 | validation parties go through the dungeon finder as one group (needs `QueueAutoStart` 1 and `ValidationSimPlayer` 1 or 2) |
| `AiPlayerbot.DungeonLead.ValidationDpsSpec` | 1 | 0-1 | 1 = a validation party's damage dealers get a damage spec (a warrior is Arms or Fury, never Protection; a priest is Shadow, a paladin Retribution, a shaman not Restoration, a druid not Restoration, and a Feral druid that tanks by its form or by Thick Hide gets the cat) and a bot whose spec stays a tank's or healer's, or that ends up with no talent points because the premade spec link for its class is not set, is not used; 0 = the randomizer's choice |
| `AiPlayerbot.DungeonLead.ValidationPartySet` | `""` | - | the parties a validation campaign rotates over, e.g. `"1 2 3 4/5"` (see [Test parties](#test-parties)); empty = the one party every campaign had |
| `AiPlayerbot.DungeonLead.ValidationLevelTiers` | `""` | - | the levels a campaign sends its parties in at: levels, or `min`, `mid`, `max` of the dungeon's finder range, or `min+2` for two levels above the lowest (`"15,20,25"`, `"17,20,25"` or `"min,mid,max"` for Deadmines, 15-25). A level outside the range is no tier. A run's tier follows from its pass number and its dungeon's place in the list, so every party of the set meets every tier equally often; it is in the `start` event (`tier`), in `run_result` and in `scenario_id` (the level). Empty = the finder's target level |
| `AiPlayerbot.DungeonLead.ValidationGearBands` | 0 | 0-1 | 1 = the test bots wear the outfit of their class and role from the band file at their level (the randomizer still does spells, talents and skills; no enchants, no gems) |
| `AiPlayerbot.DungeonLead.ValidationGearBandFile` | `""` | - | the band file, `data/gear_bands.tsv` of the module, read once with the configuration |
| `AiPlayerbot.DungeonLead.ValidationPartyMix` | 0 | 0-100 | percent of the runs whose party is a generated composition instead of the party of `ValidationPartySet` |
| `AiPlayerbot.DungeonLead.ValidationPartyMixSeed` | 0 | 0-2147483647 | seed of the generated compositions |
| `AiPlayerbot.DungeonLead.ValidationFitCheck` | 0 | 0-1 | 1 = check every member at the start of a run (needs the band file); a member that does not fit ends the run as `setup_mismatch` |
| `AiPlayerbot.DungeonLead.ValidationFitTier` | 0 | 0-80 | the level a session outside a campaign (a real player's character) is judged against; a party that does not fit is logged and its fit kept in the run's context, but the run starts; 0 = no check for it |
| `AiPlayerbot.DungeonLead.CapabilityTableFile` | `""` | - | the capability table, `data/capabilities.tsv` of the module, read once with the configuration (see [Capability table](#capability-table)) |
| `AiPlayerbot.DungeonLead.CapabilityNeedsFile` | `""` | - | the route needs, `data/route_needs.tsv` of the module, read once with the configuration |
| `AiPlayerbot.DungeonLead.ValidationSpellbookCheck` | 0 | 0-2 | 1 = compare every bot's spellbook with the capability table at the start of a validation run; a difference ends the run as `setup_mismatch`, reason `spellbook`. 2 = log only: the dump and the difference are written, no run ends |
| `AiPlayerbot.DungeonLead.CapabilityPlan` | 0 | 0-1 | 1 = resolve the needs of the dungeon's route against the party's spellbooks at the start and log what has no tool (`no_tool`) with its fallback |
| `AiPlayerbot.DungeonLead.ValidationSimPlayer` | 0 | 0-2 | 1 / 2 = a validation party's first dps / healer plays a simulated player that the module treats like a real one |
| `AiPlayerbot.DungeonLead.ValidationSimPlayerSeed` | 0 | 0-2147483647 | seed of the simulated player's script; 0 = from the clock |
| `AiPlayerbot.DungeonLead.ValidationSimAbsenceScale` | 100 | 100-2000 | the simulated player's absences last this percent of the script's own; 100 = unchanged |
| `AiPlayerbot.DungeonLead.ScanEnabled` | 0 | 0-1 | allows the dungeon scan ([scan.md](scan.md)) |
| `AiPlayerbot.DungeonLead.ScanAutostart` | `""` | - | LFG ids scanned 150 seconds after the server starts; empty = off |
| `AiPlayerbot.DungeonLead.ScanStepYards` | 25 | 5-80 | yards between two stops of the scan bot along a leg |
| `AiPlayerbot.DungeonLead.ScanDwellSeconds` | 10 | 0-120 | how long the bot stands at a route row while moving creatures are sampled; 0 = no sampling |
| `AiPlayerbot.DungeonLead.ScanSampleSeconds` | 2 | 1-10 | time between two samples of a dwell |
| `AiPlayerbot.DungeonLead.ScanSampleRadius` | 100 | 20-300 | moving creatures within this many yards of the bot are sampled |
| `AiPlayerbot.DungeonLead.ScanTickBudgetMs` | 3 | 1-20 | milliseconds of work one world update may spend on the scan |
| `AiPlayerbot.DungeonLead.ScanTimeoutMinutes` | 30 | 5-240 | a scan that takes longer is ended |
| `AiPlayerbot.DungeonLead.ScanProbeFile` | `""` | - | file of sight lines the scan tests (see [scan.md](scan.md)) |

## Party fit of validation runs

A validation run is only a run of its dungeon and level if every member fits it: its level, and the gear a party of
that level could really have. These settings (all off by default, so a normal server is unchanged) send a campaign's
runs in at level tiers, equip the test bots from a gear band file, generate random compositions, and check the fit at
the start of each run.

The fields these settings add to the records (`tier` and `fit` of the `start` event, `level` and `tier` of `run_result`,
`level_tiers`, `party_mix`, `party_mix_seed`, `gear_bands` and `fit_check` of `campaign_started`) are written only while
a party fit setting is on (the `start` event's: only for a run held to a tier); with all of them off the records are
what they always were.

The test characters of the pool keep what a run made them: with level tiers they stand at the last tier's level, and
with `ValidationGearBands` in the gear of it, until a run prepares them again. The band file must have a band for each
tier a campaign uses (`tools/gen_gear_bands.py --levels`; the committed file has 15, 20 and 25, and `data/gear_bands_t17.tsv` has 17, 20 and 25: the tiers 20 and 25 of both are the same rows). A tier or level the file
has no band for is not checked: an error is logged when the campaign starts, and the runs at that level go in
unchecked, so that the lack of the file does not end every run.

### The gear band file

`data/gear_bands.tsv` is written by `tools/gen_gear_bands.py` from the world database (`--mysql`, `--dbc-dir`, see the
tool's header). Its rows are, per class, role (tank, healer, melee, caster, hunter), tier level and slot, the
candidate items best first: item, item level, required level, quality, where it comes from (`quest`, `craft`,
`loot` and which quest, recipe or creature) and a stat score for the role; `pick` marks the outfit. The tiers of a
dungeon are the lowest level its finder admits, the middle and the highest (`--dungeons`, from `data/lfg_dungeons.tsv`).

The rule, also in the file's header:

- **Sources.** Only what a player can get: a quest reward or choice (the quest has a giver both factions can use, and
  is not a daily, weekly, seasonal, trade skill or reputation quest, nor one for another class); a craft (a spell
  that creates the item, taught by a trade skill trainer or a recipe, in blacksmithing, leatherworking, tailoring or
  engineering, at a skill rank of at most ten a level and at most what the trainers teach at that level); loot (a
  creature of a normal dungeon the finder opens at the tier level, a chest of one, or a creature of the open world
  that a character of the level can kill, with a drop chance of at least 1 %, references and groups followed). Never
  a vendor-only item, a PvP or reputation item, an heirloom, an epic, an event item, a faction item, an item with
  random stats or one that needs a trade skill to wear.
- **Level and quality.** Required level at most the tier level. Quality green (2) and blue (3) only.
- **Item level window `[tier - 8, tier + 6]`.** The best drops of the dungeons the finder opens at a tier have an item
  level of at most the tier + 5 (a boss of the dungeon itself), and the quest rewards that a character of the level can
  take are mostly within +6, with a thin tail above; going lower than 8 below the tier adds nothing to the outfit that
  the window does not already have (they are items of far lower levels). The window is the band's `ilvlLo` and
  `ilvlHi`, in the `#tier` lines.
- **Armor and weapons of the class.** The armor types the class wears at the tier level (no mail before 40 for a hunter or a
  shaman, no plate before 40 for a warrior or a paladin; body armor of the best type counts a quarter more), the weapons
  of its skills. A tank has a one-hand weapon and a shield (a bear a two-hand weapon), a warrior also a ranged weapon
  (the pull tool); a healer or caster one hand with an off hand frill, or a staff; a melee fighter two hands (a rogue
  two one-hand weapons, never the same item for both); a hunter a ranged weapon.
- **Score.** The weighted sum of the stats the role uses (tank: stamina, defense, dodge, parry, block, strength;
  healer: healing, intellect, spirit, mana per five; caster: spell power, intellect, hit, crit; melee: strength or
  agility, attack power, hit, crit, expertise; hunter: agility, attack power), the "Equip:" bonuses of the older items
  read from their spells, armor and weapon damage per second at the weight of the role. An item that gives the role
  nothing is not a candidate.
- **The outfit.** The best score per slot among the green items; a blue item takes the place where it beats the green
  by 15 % or more, in at most 4 slots, or fills a slot that has no green; a one-hand weapon with an off hand or a
  two-hand weapon, whichever scores more where the role allows both; crafted items from at most two trade skills (the
  one that brings least is given up first); an item that can be dropped or got from a quest is not counted as a craft.

Slots for which nothing in these sources fits (necks, trinkets, often head, shoulders and a second ring at the
low tiers; a relic) stay empty; the tier's `minItems` is the fewest slots any outfit of the tier has.

### The fit check

At the start of each run (`ValidationFitCheck`), for every member on the map the check reads its level and its
equipment and compares them with the run's tier (`DungeonLeadKernel::FitReasons`):

| Reason | Meaning |
|---|---|
| `level` | the member's level is not the tier |
| `req_level` | an item needs a higher level than the member has |
| `epic` | an epic or better item |
| `blue` | more blue items than the band allows |
| `quality` | fewer than half of the items are green or blue |
| `item_level` | the average item level (shirt and tabard left out, a two-hand weapon counted twice) is outside the band |
| `items` | fewer slots filled than the band's least |
| `off_band` | with `ValidationGearBands`, an item that no row of the tier's band names |
| `no_band` | the file has no band for the tier |

The run's `start` event carries `tier` and `fit` (per member: level, `item_level_avg`, `max_req_level`, `items`,
`items_by_quality`, `off_band`, `fits`, `why`). A member that does not fit ends the run before it starts: the event
`setup_mismatch` (tier, `why`, the same `fit`), outcome `failed`, failure domain `infrastructure`, failure reason
`setup_mismatch`. The run replay tools give such a run the result `EXCLUDED` and leave it out of every figure, like an
instance reset; a campaign that has not started the party tries the run again with fresh bots, up to twice. A group sent in by the queue start is recorded once and not tried again.

### Generated compositions

With `ValidationPartyMix` a run takes a seeded composition: one tank, one healer and three damage dealers, tank first.
The seats are the specs of the party set (their premade talent links are known to be set), each with the lowest
level it can fill the role at, from the facts mod-playerbots reads (`PlayerbotAI::IsTank`, `IsHeal`, `IsRanged`):

| Role | Seats (lowest level) |
|---|---|
| tank | Protection warrior (10), bear (10), Protection paladin (16), Blood death knight (55) |
| healer | Holy priest (10), Holy paladin (10), Restoration shaman (10), Restoration druid (10) |
| damage | Arms and Fury warrior, Retribution paladin, hunter, rogue, Shadow priest, Enhancement shaman, mage, warlock, Balance druid (10 each), Unholy death knight (55) |

At most two of a class, and no damage seat of one class and spec twice. The composition's id is `MX` and a hash of its
seats, so equal compositions pool together in the run replay tools (`party` `MIX` in the summary).
## Capability table

`data/capabilities.tsv` says what each class, talent tree and level can do, for the categories a dungeon plan asks
for: crowd control by creature type (humanoid, beast, undead, demon, elemental, dragonkin, giant, mechanical, any),
interrupt, silence, stun, fear, root and snare, ranged pull, taunt, dispel by type, area damage, heal and
resurrection. It is written by `tools/gen_capabilities.py` from the server's own data and never edited:

```
python3 tools/gen_capabilities.py --mysql "<mysql client command for the world database>" --dbc-dir <DBC folder> \
    --conf <playerbots.conf> --factory-src <PlayerbotFactory.cpp> [--learn-src <mod_learnspells.cpp>] [--cache <dir>] [--report]
```

The database is only read (SELECT). The DBC folder is the server's `dbc` folder; the configuration and the factory
source are those of the mod-playerbots the server runs.

| Column | Meaning |
|---|---|
| `class`, `spec` | the class and the talent tree (0, 1, 2 in the order of the class's trees); `*` = every tree |
| `category`, `subtype`, `tag` | the category; for crowd control the creature type and the kind (`polymorph`, `sap`, `hex`, `shackle`, `banish`, `hibernate`, `trap`, `roots`, ...); for a heal `direct`, `over_time`, `group` or `self`; for a dispel the dispel type and `friend` or `enemy` |
| `spell`, `rank`, `chain`, `name` | the spell, its rank in its chain (`spell_ranks`), the first spell of the chain, its name |
| `player` | the levels at which a real player of the tree can have the spell (`12-80,63-80`; `-` = never) |
| `pool` | the levels at which every test pool bot of the tree has it, whatever premade spec of the tree it rolled |
| `pool_any` | the levels at which some pool bot of the tree has it: in some variant of the tree's premade specs, by either way a spec is applied, or through the level-up module (see [Test parties](#test-parties)) |
| `player_source`, `pool_source` | where the spell comes from: `trainer:<trainer>@<required level>`, `talent:<tree>.<row>.<column>`, `quest:<id>@<minimum level>`, `skill:<line>`, `factory`, `module`; a `+learn_spells` after it, or `learn_spells` alone, says that the level-up module gives the spell at a level where no variant does |
| `needs` | what the spell needs besides itself: `form:` (a shapeshift form), `reagent:`, `totem:`, `ranged_weapon`, `ammo`, `melee_weapon`, `shield`, `via:` (the effect is in a spell it triggers, a trap it lays or a totem it puts down) |

How it is built:

- A spell is a candidate when a class trainer teaches it, a talent of the class gives it, a quest of the class rewards it,
  a skill line of the class or a weapon skill grants it, or the bot factory or the test tool hands it out. Its categories
  are read from its effects, auras and mechanics, and from the spells it triggers (two levels), the trap it lays and the
  totem it puts down; never from its name. Passive spells and pet spells are left out.
- `player` follows the trainers' rule (`Trainer::GetDefaultSpellState`): the required level, the spells it requires (the
  previous rank, `ReqAbility`, `spell_required`) and, for a spell a trainer teaches by another spell, that spell. A talent
  comes at the first level its row allows (a talent of row `n` needs `5n` points in its tree, and the first point comes at
  level 10); a quest spell at the quest's minimum level.
- `pool` is what `PlayerbotFactory::Randomize` makes of a bot: the spells it hands out by class and level, the skills it
  sets (and so the weapon spells), the trainers (it runs through them before the talents and again after them), the talents of the premade link of each spec the
  randomizer or the test tool can pick, as `InitTalentsByTemplate` spends the points of the level (the link of the
  nearest lower level, then the points that are left), and the special spells of the configuration. The pool has no quest
  spells (`Playerbots.PreQuests = 0`): Cure Poison of a druid is a player's spell and no pool bot's.
- A bot's talents come from one of two loops of the factory: the template loop of the randomizer (`InitTalentsByTemplate`)
  or the spec loop of a seat's re-spec (`InitTalentsBySpecNo`, which the test tool uses for a seat with a fixed spec). The
  two spend the points of a level differently at the margins, so the generator runs both: `pool` holds what both give,
  `pool_any` what either does. (With the premade specs of the server's configuration the two agree at every level from
  10 to 80, so the pool columns do not differ; the rule is there for a configuration where they do.)
- A spell that is in every variant of the tree's premade specs, by both loops, is in `pool`, one that is in some in `pool_any`.
- A server module that teaches a class its spells on level-up (read from its source with `--learn-src`) acts when the
  factory raises a bot's level: on every level up it learns each spell of the class's family whose base level is one of
  the levels passed, unless the spell is on its ignore list, uses focus, is disabled, has no plain skill line ability or
  is a talent's first rank, and only when the previous rank of the spell is known; it adds a few spells at fixed levels.
  What a bot has from it depends on the level it was raised from, so it is only ever in `pool_any` (Cure Poison of a
  druid, a rank a level before its trainer teaches it), never in `pool`. This is a model of the module's rules, not
  a promise that every such spell is on a bot. Without `--learn-src` the table is the trainers' and talents' alone.
- A spell a script completes that the DBC does not (Death Grip: its effect only casts the spell that pulls, roots and
  taunts) is named in the classifier (`SCRIPT_TRIGGERS`); Death Grip is a taunt from level 55.

Edge cases, all from the data and checked by the tests: Freezing Trap is a hunter spell from level 20, Banish a warlock
spell from 28, Hand of Reckoning a paladin spell from 16, and bear Faerie Fire (Feral) a druid spell from 18.

### Spellbook check

With `ValidationSpellbookCheck` the start of a validation run (any run of a campaign, and a test start) compares the
spellbook of every bot in the group with the table: per spell chain, the highest rank every pool bot of the bot's class,
tree and level has (`pool`) must be known (`missing` when it is not), and no rank above the highest rank any pool bot has
(`pool_any`) may be (`extra`), nor a spell of another tree that the tree's variants do not take. A rank above the pool's
that a real player of the tree can have at the level (`player`: a quest reward such as a druid's Cure Poison) is
`extra_known`: it is listed and never a difference, because a bot may have got it by a quest. So is a rank above the
pool's that only the level-up module gives (see above): `pool_any` allows it, and it is listed as `extra_known`, not
as a difference. The baseline of the check is mode 2: the module's effect depends on the levels a bot went through, so a
fresh set of bots should be read with mode 2 before 1 ends runs. The bot's tree is the one
`AiFactory::GetPlayerSpecTab` reads (a Feral druid is tree 1 as a bear or a cat). Pet spells and the spells of professions
and races are not in the table and are not read. What the bot has for each category (the highest known rank of each chain)
goes into the `start` event as `fit.members[].spellbook` together with `missing`, `extra` and `extra_known`.

With 1 a bot with `missing` or `extra` spells is a member that does not fit: the reason `spellbook` joins the other
reasons of the fit check (`FitReasons`), the run ends as `setup_mismatch` and is left out of the figures. With 2 (log only)
nothing ends: the dump is written and one log line per differing bot says so, for the time the model is verified on fresh
bots. The key works without `ValidationFitCheck` and the band file; with both, the reasons of both are in `why`. With the
key off the `start` event is what it was.

### Plan check

`data/route_needs.tsv` states what each step of a route asks of the party, as categories: `taunt` (a creature of rank 1
or above, or a boss), `cc` of a creature type (two or more creatures of that type that the threat table lets the party
hold), `interrupt` (a spell the threat table marks as worth an interrupt), `ranged_pull` (a caster, or three or more
creatures), `dispel` of a type (a harmful aura that creature spells put on a friend), and for the whole route `heal` and
`resurrection`. `tools/gen_route_needs.py` writes it from the route, the creatures around each step and the threat table;
`severity` is `must` or `want`, `fallback` what the plan does with no tool.

With `CapabilityPlan` the start of a session for a dungeon finder entry resolves every need of its route: the first member
whose class, tree and level the table gives a spell that serves the need (the tank for taunts and pulls, the healer for
heals) and that it has in its spellbook; the newest spell that is not a root (for control) or a taunt (for a pull), and
for a taunt not one that needs a melee weapon and a stance of its own (Taunt before Mocking Blow), the highest rank.
The plan is resolved from the spellbook alone: it does not look at the member's gear, reagents or form. A pick whose
row needs a ranged weapon, ammunition, a reagent or a shield (Distracting Shot, for one) is
marked `needs_unchecked` in the `picks` of the `capability_plan` event: the member has the spell, and may not be able to
cast it now. A form, a stance, a melee weapon or a totem is not marked: the bot shifts, equips or puts them down itself. A need nobody can serve is `no_tool`. The plan then goes on with the fallback of the need: `kill_order`
(the unit that matters dies first), `line_of_sight` (pull around a corner, fight out of the caster's sight),
`tank_positioning` (the tank holds the group where it stands), `none`. These are what the module does without the tool
anyway, so the check only makes them visible: one `capability_plan` event (needs, resolved, `no_tool`, `picks`) and one
`no_tool` event per category and type (severity, fallback, steps).

## Tests of the module's own code

From the repository root:

```
bash tools/run_tests.sh
python3 tools/validate_routes.py
python3 tools/check_route_sql.py
python3 tools/check_route_doors.py
python3 tools/check_repo_hygiene.py
```

`tools/run_tests.sh` also runs the checks of the capability table without a server (`tests/test_capabilities.py` and
`TestCapability` in `tests/test_kernels.cpp`): the table's shape and its edge cases (no Freezing Trap before 20, no Banish
before 28, bear Faerie Fire (Feral) from 18, Taunt before Mocking Blow, Death Grip from 55, what the level-up module gives
only in `pool_any`), the generator's rules on synthetic spells and talents, the spellbook
difference (with `extra_known`), and the Deadmines route against the parties P1-P4 at levels 15, 20 and 25 and against generated compositions:
every need resolves to a spell of the table or is an explicit `no_tool` with its fallback, and the taunt and the heal always
resolve. The Python tool (`python3 -m tools.capabilities.plan --lfg 6 --matrix`) prints that matrix and writes
`tests/fixtures/capability_plan.tsv`, which the C++ test must reproduce line by line. After a change of the table or of the
route needs, regenerate both files (`tools/gen_capabilities.py`, `tools/gen_route_needs.py`, the plan tool with `--out`).

[CONTRIBUTING.md](../CONTRIBUTING.md) explains what a pull request needs.
