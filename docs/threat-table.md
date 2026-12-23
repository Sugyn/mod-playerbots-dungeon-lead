# The threat table

One row for every creature template entry (normal and heroic) of the creatures on the routes' maps: what the
creature is, what crowd control works on it, what it casts, and how urgently the party should kill it. The
module loads it when the server starts and only reads it. With `AiPlayerbot.DungeonLead.ThreatTable` (default 2, every
dungeon) it decides the crowd control plan, the kill order and the danger of an enemy cast; see "What the module does with it".

Files:

| File | What |
|------|------|
| `data/threat_table.tsv` | the table, one row per entry; the reviewable source |
| `data/threat_packs.tsv` | pack and boss plans from the override files |
| `data/threat_overrides/*.tsv` | facts per dungeon that the database cannot tell (written by hand) |
| `sql/playerbots_dungeon_threat.sql` | both tables for the `acore_playerbots` database, same content as the TSV files |
| `tools/gen_threat_table.py`, `tools/threat/` | the generator |
| `src/DungeonLead/DungeonThreat.h` | the lookup (pure, tested in `tests/test_kernels.cpp`) |
| `src/DungeonLead/DungeonThreatMgr.*` | loads the two tables once, when the server starts |
| `data/threat_extra_entries.tsv` | entries that get a row though no spawn names them (script summons, swapped-in units), entries that stay without one on purpose, and entries that no route row may make a boss (`notboss`) |

## Why a SQL table

The route table is a SQL table in the same database, loaded once and read only afterwards. The threat table
takes the same way: it is data that changes with the game data and not with the code, it is looked up by
creature entry (a primary key), it is read at start and never in an AI tick, and a server owner can look at it
or correct a row with a query. A generated header would make every data change a rebuild and would put 2400
rows into every object file that includes it. The TSV stays the reviewable source, and a test checks that the
SQL file holds exactly the TSV rows.

A correction made by a query on the live tables is lost when `sql/playerbots_dungeon_threat.sql` is loaded
again: the file drops both tables and creates them anew, so an edited row and an added row are gone. A lasting
correction is a fact in `data/threat_overrides` and a regenerated file; a correction made only by query has to
be made again after every load of the file.

## Columns of `playerbots_dungeon_threat`

| Column | Meaning |
|--------|---------|
| `entry` | creature template entry (primary key); a heroic entry has its own row |
| `normal_entry` | the entry the spawn has in the world; AI, scripts and spell rows come from it |
| `difficulty` | 0 normal, 1 heroic |
| `modes` | bit mask of the instance modes the entry is used in |
| `name`, `level_min`, `level_max`, `rank`, `ctype`, `family` | as in the creature template |
| `unit_class`, `uses_mana`, `hp`, `mana`, `dps` | class, whether the unit has a mana bar, hit points, mana and the damage per second the template gives (damage times modifier over the attack time) |
| `hp_mod`, `dmg_mod` | health and damage modifier of the template |
| `imm_mech`, `imm_school`, `imm_dispel`, `imm_aura` | the immunities of the unit: mechanic bit mask (bit = mechanic id), school mask, dispel type mask, list of aura types |
| `flags_extra`, `flags` | template flags and the flag bits below |
| `prio` | priority class: 0 none, 1 healer, 2 controller, 3 healer hunter, 4 ranged caster, 5 melee |
| `weak` | 1 for a weak unit |
| `order_key` | 0 for a weak unit (dies first), else 10 times the class (10 to 50), 60 for none; lower dies first |
| `cc_mask` | crowd control kinds the party may use on it; 0 for a unit that is never held: a boss, a weak unit, a non combatant, a normal (non elite) creature, a totem, a dummy |
| `cc_mask_raw` | kinds that work on the unit by type and immunity, before those exclusions |
| `spells` | `id:letters` list; letters: H heals others, h heals self, C crowd control, D big damage, A area, S silence, M mana burn, K knockback, N summons, I interruptible |
| `spell_sources` | where the spells came from, comma separated: `sai` (SmartAI rows), `tpl` (template spell columns), `cpp` (script source) |
| `maps` | map ids the entry is used on |
| `spawns` | number of spawns on those maps |
| `ov_prio`, `ov_cc`, `ov_interrupt` | what the override files said for the entry (empty where nothing) |
| `kick` | the must-kick list of the unit: the spell ids of its own mode that are worth an interrupt order, comma separated; `none` when the unit has a `kick=none` fact (nothing of it is ordered); empty when the unit has no list |
| `notes` | generator notes (spells the client data does not know, scripts not found) |

Crowd control kind bits: 0 sap, 1 polymorph, 2 hex, 3 shackle, 4 banish, 5 hibernate, 6 roots, 7 fear,
8 trap, 9 seduce, 10 enslave, 11 repentance, 12 cyclone, 13 scare beast, 14 turn evil, 15 sap of the low ranks.
Sap has two bits because the ranks differ: the top rank works on humanoids, beasts, demons and dragonkin (bit 0),
the ranks below it on humanoids only (bit 15).

Flag bits: 0 heals others, 1 self heal, 2 crowd control on players, 3 big hit, 4 area damage, 5 silences,
6 mana burn, 7 interruptible dangerous cast, 8 knockback, 9 summons, 10 caster, 11 boss, 12 non combatant,
13 goes for the healer, 14 weak, 15 never crowd controlled, 16 crowd control worth spending, 17 ranged,
18 crowd control worth spending only if nothing better is left (a strong melee elite).

The second table, `playerbots_dungeon_threat_pack`, holds the plans: `kind` (`pack` or `boss`), `map_id`,
`entries`, `kill_order` (first dies first), `cc_plan` (`entry:kind` list), `interrupt` (spell ids), `min_units` (the plan
applies to a group of at least that many living units, 0 = any) and `holds` (the crowd control holds the group needs, 0 to 2,
-1 = the plan says nothing).
A pack plan names the entries of one group; a boss plan names the boss, the adds in the order they die and
the casts to stop.

## Where the data comes from

- The creature template (type, rank, class, modifiers, flags, immunities) and the creature immunity table, of
  the spawn mode's own template.
- The spells of an entry: the cast rows of its SmartAI script (also those of its timed action lists, and the
  rows of the heroic mode), the spell columns of the template (`creature_template_spell`, read only for a
  creature without SmartAI: a creature with SmartAI casts what its script says, the columns are the bar of a
  vehicle or a pet), and for an entry with a C++ script the spell
  constants and casts in the class of the script in the core sources, read statically. A summon spell adds
  the summoned entries as rows of their own, with the spells of the summoned unit.
- What a spell does is read from the client data files of the server, read only: `Spell.dbc`,
  `SpellCastTimes.dbc`, `SpellDuration.dbc`, `SpellDifficulty.dbc` and `SpellRange.dbc` in the `dbc` folder of the
  server's data directory. They give the effects, the auras, the cast time, the target creature types, the school,
  the range (a silence counts as control from range only when the spell reaches farther than melee) and
  whether a cast can be interrupted (a cast time and the interrupt flag, or a channel with the channel
  interrupt flag, and a silence prevention type). Heroic spell variants come from the difficulty table. A ground
  effect (Blizzard, Rain of Fire) counts as damage, and so does what a periodic trigger fires on every tick;
  an aura that triggers a spell when it procs is followed too (a shield that stuns the attacker), and so is
  an effect that triggers a spell with a value (Thunderbolt: the value is the size of the hit). Prayer of Mending
  (its charge auras) is read as a heal of the group. A curse that adds a flat amount to every hit its target takes
  (aura "damage taken": Mark of Shadow, Curse of Blood) is recorded as that amount.
- The facts in `data/threat_overrides`. The generator can also read the module's own run telemetry as an
  optional input (see below); the shipped table is built without it and holds no number of any run.

The generator needs a mysql client that can run SELECT statements on the world database, the DBC folder and
the core's script folder; `--cache` keeps every answer so that a later run needs no database.
Run `tools/gen_threat_table.py --help` for the options. It writes the TSV files and the SQL file together.
`--check` only parses the override files and compares their names with the data. `--verify` builds the three files in a
temporary folder and compares them byte for byte with the committed ones (exit status 1 on a difference); run it with the
same options as for a real run after a change of an override file, of the generator or of the world data. `--report` prints the rows
per class and dungeon. `--conflicts FILE` writes the places where an override fact and the database disagree.

## The rule of the priority class

The rule is in one place, the docstring and the constants of `tools/threat/classify.py`. In short:

1. Healer (1): the unit casts a heal that can hit an ally: a direct heal, a heal over time, a percent heal, an
   area aura on the group, a heal on the nearest creature of an entry. The spell's own targets decide, whoever
   a script aims it at, with one exception: a single target heal that the script casts on the unit itself is a
   self heal (`self_heal`, no class), and an area heal or an area aura stays a heal of the group even when it is
   cast on the unit itself.
2. Controller (2): a unit that silences or counterspells from range (a caster or not), or a caster that controls
   the party (fear, polymorph, charm, stun, sleep, confuse) or hits hard (one direct hit of at least 25 percent
   of a member's hit points, or a damage over time of 50 percent; a ground effect is damage but no big hit, the
   party can step out of it). An effect that works on the caster itself is no control of the party.
3. Healer hunter (3): the unit goes for the healer: a mana burn or mana drain spell, or a fact in an override
   file.
4. Ranged caster (4): an elite with a harmful spell that is not physical and has a cast time or is
   channelled (a ground effect needs no cast time). Weapon shots and other physical attacks do not count.
   Harmful means it does at least 2 percent of a member's hit points in one cast (all ticks, ground effects
   and triggered spells included), or it adds at least that much to every hit the party takes for the length
   of the curse, or it controls (crowd control, silence, mana burn); a slow or a cripple alone
   is not harmful.
5. Melee (5): a strong melee unit: an elite with a damage rate of at least 1.4 times the median of its peers
   (same difficulty, level within 2), or with crowd control or a big hit that is not cast from range.
6. A unit takes the first class it fits; the rest is 0. A unit that is not elite (rank normal, rare or trivial)
   is class 0 unless it heals, controls or hits hard as a caster, or goes for the healer.

Elite means rank 1, 2 or 3. Rank 5 (a trivial creature) counts like rank 0.

`cc_worth` marks the units the planner may spend a crowd control on: an elite of class 1, 2, 3 or 4 with at least
one hold that works on it. Healers are included; whether such a unit is killed first or held is the planner's choice.
A hold is a kind that keeps the unit out of the fight while it is in combat: polymorph, hex, shackle, banish,
hibernate, trap, seduce, enslave, repentance, cyclone. Sap (needs a target that is not in combat), roots (a caster
keeps casting), fear, scare beast and turn evil (the unit runs into the next pack) are no hold: a unit that has only
those has `cc_worth` 0, and its mask still lists them for reading. `cc_worth_low` is the second grade, a strong melee
elite with a hold, to be held only if nothing better is left. Bosses,
weak units, non combatants, normal creatures, totems and dummies are never held (`cc_never`); the kinds that
work on them stay in `cc_mask_raw` for reading.

A weak unit has the rank normal or elite, is no boss and has at most 35 percent of the median hit points of
the elite non boss peers. An entry and its heroic entry share one verdict (each is measured against the peers
of its own mode, and both take the mean of the two ratios). A unit that hits hard (a big hit, a mana burn,
crowd control on players, or a damage rate of at least 75 percent of the elite peers) is never weak, whatever
its hit points. A weak unit gets `order_key` 0: the party kills it first, whatever its class says. The crowd
control mask never contains a kind the unit is immune to (by mechanic, school, dispel type or aura type) or
that its creature type does not allow. The thresholds are chosen values, they are constants at the top of
`classify.py`.

### Scripts and dungeon modes

SmartAI rows carry difficulty flags: 0x02 means the row runs in the normal mode, 0x04 in the heroic mode, none
of them in both. A linked row and the rows of a timed action list run in the modes of the row that calls them. A
heroic row of the table reads the rows that run in the heroic mode, a normal row those of the normal mode.
Summons through `creature_summon_groups` are read like summon spells. Units that no spawn names but a script
brings in (and the units of the `creature_summon_groups` of a boss) are listed per map in
`data/threat_extra_entries.tsv`; the generator reports every telemetry entry that has no row, so a missing
entry shows.

## The telemetry input

The module's own event stream can be read line by line (never held in memory) with `--telemetry`, and the
aggregate can be kept with `--telemetry-summary`. It adds hints to the classification: a unit present in most
of the healer deaths (exposure, not cause), and a cast that was completed shortly before member deaths (an
upper bound, since a death can have another cause). Nothing of it is written to the table, and the shipped files
are generated without it. A hint that is worth keeping becomes a fact in an override file. See
[telemetry-schema-v2.md](telemetry-schema-v2.md) for the event.

## Override files

`data/threat_overrides/<dungeon>.tsv`, one per dungeon, tab separated:

```
map    <map id>   <dungeon name>
unit   <entry>    <name>   prio=0..5;cc=<kind>[,<kind>]|none;interrupt=<spell id>[,...];damage=<spell id>[,...];goes_for_healer=1;non_combat=1;weak=1;kick=<spell id>[,...]|none   <note>
pack   <entries>  <names>  kill=<entry>[,...];cc=<entry>:<kind>[,...];min=<units>;holds=0..2               <note>
boss   <entry>    <name>   interrupt=<spell id>[,...];adds_first=<entry>[,...];cc_adds=<entry>:<kind>[,...] <note>
```

Entries are normal entries; a heroic entry shares them. The name is compared with the database, so a wrong
entry is an error. `weak=1` gives a unit the weak verdict of its kind where its own spells would say otherwise (it
is refused for a boss, a non combatant and a creature of another rank); `non_combat=1` also takes the weak verdict
away. A unit that must die before the rest of its pack gets a `pack` line with `kill=` (the plan's list is
ordered before the class of the units): a unit line with `prio=` alone leaves a strong melee unit in class 5,
after the casters. Where a fact and the database disagree the database wins (a crowd control kind the unit
is immune to is dropped, a healer without a heal spell is not a healer, an interrupt of a spell the unit
does not cast is kept but marked), and each case is written as a conflict. An `interrupt` list may name the spell
id of either mode: a row keeps the ids it casts in its own mode.

`kick=` is the must-kick list of a unit: the casts worth an interrupt order, usually one spell per unit, chosen in this
order: a heal of others, then crowd control on the party (fear, polymorph, stun, charm, silence) and mana burn, then a big
area hit, then a big single hit, then a summon. A cast is on the list only when a kick can answer it (a cast time of at
least a second, a silence prevention type, a unit that is not immune to interrupt, silence and stun) and is not the cast of
a weak unit. The ids of either mode may be named (a heroic id that the client data does not link to its normal id is in
no row of the entry; it only has to be a spell). `kick=none` says that nothing of the unit is ordered (a unit immune to
every way of stopping a cast, or a caster whose casts are left to the class AI). A unit with no `kick` fact has no list. The
`interrupt=` list of a boss line is the boss's own kick list.

`min=` and `holds=` on a pack line describe the crowd control need of a group (the entries of a plan are a set: a count
is no part of it, so `min` keeps a plan from fitting a smaller group of the same units). `holds` is the number of holds the
group gets, 0 to 2; without it the length of the `cc=` list counts (at most 2). `holds=0` is a group that never hurts the
party however large it is. A group that no plan speaks for is judged by size alone, see "What the module does with it".

`damage=` names casts that hit harder in play than their numbers say. The spell is listed with the letter `D` (big
damage) in the row's `spells`, in the id of the row's own mode (an id of either mode may be named, as for
`interrupt`), so the interrupts judge it as damage and not as a minor cast that is left alone while only one interrupt
is ready. It changes no flag and no class of the unit, and `interrupt=` (dangerous) is the stronger fact. The kind of fact
to use it for: a cast that, over many recorded fights, was completed shortly before a member's death far more often than
the other casts were (the `before_death` count of the `enemy_casts` event per completed cast, read with the generator's
telemetry input, at least some dozens of completed casts); the danger class the rule gives a cast does not tell how often
it kills.

## Reading it in the module

`DungeonThreat::Table::Find(entry)` returns the row or null. Helpers: `CcAllowed(row, kind)` (the planned
crowd control), `CcWorks(row, kind)` (works at all), `ImmuneToMechanic(row, mechanic)`, `HasFlag`,
`SpellsWithLetter(row, 'I')` and `CcChoices(row)` (kinds by preference). `PlanTable::FindBoss(entry)` and
`FindPack(map, present)` return a plan, and `KillOrder(table, plan, present, heroic)` orders the entries of a group:
the plan's list first, then by `order_key` of the row of the dungeon mode (the heroic row in a heroic dungeon). All of it is pure and covered by `tests/test_kernels.cpp`.
`DungeonThreatMgr` reads the two tables once, when the server starts, after checking that both tables and all
columns it reads are there, and holds them read only. A table that is changed in the database is read after the
next restart. The tables are read into local copies and put in place only when the whole read is done, so a read
that stops halfway leaves nothing half loaded; a table with no rows is reported with a warning in the log and
every lookup then answers null.

## What the module does with it

The key `AiPlayerbot.DungeonLead.ThreatTable` (0 off, 1 heroic dungeons, 2 every dungeon) switches it. A unit is looked
up by its normal entry, in a heroic dungeon the heroic row; a unit without a row, a server without the tables and the
key at 0 leave the module's own rules in force, unit by unit.

- Crowd control (`CcOpen`): a unit with a row is held only when the row calls it worth a hold (`cc_worth`, or `cc_worth_low`
  as the second grade, or the pack plan names a hold for it), is not weak and not a boss, and only with a kind in its
  `cc_mask`. The order is the pack plan's hold list, then the priority class (healer, controller or hard hitting caster,
  unit that goes for the healer, ranged caster, strong melee); within a class the unit with the ranged flag first, then
  the stronger caster; units without a row come after the first grade and before the second. The kind a pack plan names
  is the member's first choice when it has it. Only the pulled unit and the skull are kept out of the hold (the cross may
  be held, the cross then moves on); when no unit of the pack is worth a hold by the table, the module's own rule decides
  again (the strong elites of the pack), still never a weak unit, a boss or a kind that does not work on the unit. The
  hold list of a boss plan (`cc_adds`) counts for the adds of that boss like a pack plan's.
- Kill order (`KillOrder`, target plan): weak units get the skull first, then the pack plan's kill list (the adds of a boss
  plan, which die before the boss) and the rows' `order_key`; two units of one class are told apart by their distance,
  never by a list place. A held unit is last. Units that run for help, totems and the units a route row names to kill
  first still come before. Before a pull only the units that stand near the row's lead (the row's own pack) are ranked by
  the table, and a pack plan has to fit that pack; the units of a neighbouring group come after them.
- Interrupts: the letters of the cast's spell in the row of the casting unit decide how dangerous the cast is (heals,
  crowd control on the party, silence and mana burn: dangerous; a big hit, an area, a knockback and a summon: damage; a
  listed spell with none of them is left to the runtime judgement). The table never lowers a cast that the runtime
  judgement of the spell's effects calls more dangerous. A spell in the unit's override interrupt list or in its boss plan's is
  dangerous. A spell the table does not list is judged by its effects as before. While an enemy healer (by its row) fights
  the party, a minor cast gets no backup, so that the second interrupt stays ready for the heal.
- The must-kick list (`AiPlayerbot.DungeonLead.KickList`, 0 off, 1 heroic dungeons, 2 every dungeon): with the key on, an
  interrupt order is made only for a cast whose spell id is in the casting unit's `kick` list or in its boss plan's
  interrupt list (the order is then a must-stop: the shorter minimum time left, the cancelled own cast of a member, the
  stun as the fallback). A unit with a list (`kick` ids, `kick=none`, or a boss plan list) gets no order for any other cast
  of its own, and the class AI's interrupts are left free for it. A unit with no list, and a unit without a row, falls back
  to the rule of danger 3 for the cast alone: dangerous (a heal, control of the party, silence, mana burn) and stoppable by
  an interrupt or a silence (a stun-only cast is no order), a cast time of at least a second (a half second cast is over
  before an answer lands), and the unit is not weak. The module's own judgement is unchanged where the key is 0.
- The crowd control need (`AiPlayerbot.DungeonLead.CcNeed`, same values): with the key on, a pull's crowd control plan holds
  only as many units as the group needs. The pack plan that fits the group (all its entries are present and at least
  `min_units` units live) says it with `holds`, or the length of its `cc_plan`; a group no plan speaks for gets two holds
  when it has five or more strong units (elite, not weak, not a boss), none when it has fewer (so none for three or four
  units without a named plan, and none for one or two); a group with a boss keeps the boss plan.
- The events `cc_open_plan`, `cc_open` and `interrupt` carry `src` (`table` or `rule`) and the priority class.

## Limits

- The spells of a C++ script are read from the source without running it: spells of a phase or of an add can
  end up on the boss row, and spells that are chosen by variables are missed.
- The class and weak thresholds are chosen values, checked by hand on rows, not tuned on fights.
- Immunities come from the creature immunity table and from the `ApplySpellImmune` calls of a C++ script. An
  immunity that a creature gets from an aura during the fight (a shield, a bubble) is not read, so a kind can be
  in `cc_mask` that works only part of the time.
- An override fact the data cannot confirm stays in the table as a fact; the generator lists what it could and
  could not check.
