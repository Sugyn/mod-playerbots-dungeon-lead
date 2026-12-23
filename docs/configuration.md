# Configuration

Every setting of Dungeon Lead is optional. If you change nothing, the module uses the defaults
below. The [README](../README.md#configuration) lists the few settings most owners change; this page
lists all settings for server owners. Settings for test servers are on other pages:
`Validation...`, `Canary...`, `Capability...` and `MaxPartiesPerRun` in [testing.md](testing.md),
`Scan...` in [testing.md](testing.md) and [scan.md](scan.md).

## How to change a setting

1. Open the file `mod-dungeon-lead.conf` in the folder `modules` inside the config folder of your
   worldserver (Linux: `etc/modules` next to `worldserver.conf`, standard install `env/dist/etc/modules`;
   Windows: `configs\modules` next to `worldserver.exe`). If it is not there, copy the example file
   `mod-dungeon-lead.conf.dist` from that folder, or
   [conf/mod-dungeon-lead.conf.dist](../conf/mod-dungeon-lead.conf.dist) from the module's folder (it
   lists every setting with its description), to the name `mod-dungeon-lead.conf`. Edit the existing
   lines; do not add a second line for a setting. Details, and Docker:
   [install.md](install.md#the-config-file).
2. The file starts with the line `[worldserver]` (leave it). Each setting has a line with its full
   name, which always starts with `AiPlayerbot.DungeonLead.`. Change the value on that line, for
   example:

   ```
   AiPlayerbot.DungeonLead.Leash = 80
   ```

3. Restart the worldserver. The module reads its settings once, when the server starts.

A setting that is a switch (`0` = off, `1` = on) is read as on or off. A number is checked against
its range: a value outside the range is written to `Playerbots.log` and replaced by an allowed value,
and a value that is not a number takes the default. `PartyHardRange` and `CcAbsoluteTimeoutSeconds`
have their own rule, shown in their rows. A setting that is not in your file keeps its default.

## How to read the tables

Time settings are in seconds, distances in yards. A "real player" is a human player, as opposed to a
bot. A "group" is a group of enemies that the tank pulls together.

A row that ends with "(where)" takes a number that says where the rule applies: `0` = nowhere (off),
`1` = heroic dungeons only, `2` = every dungeon.

The rows are short on purpose. How the rules work inside the module is in
[architecture.md](architecture.md).

## Waiting for the party

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.HealerManaPct` | 85 | 0-100 | The party waits while the healer bot has less mana than this percent. |
| `AiPlayerbot.DungeonLead.PlayerHealerManaPct` | 50 | 0-100 | The same for a healer who is a real player. A player who sits eating or drinking is waited for until he stands up. 0 = the mana of a player healer is not waited for. |
| `AiPlayerbot.DungeonLead.DpsManaPct` | 50 | 0-100 | The party waits while a damage dealer that uses mana (a mage, a warlock, a hunter, a shadow priest) has less mana than this percent. A bot is told to drink, and is not waited for if it has not sat down after 30 seconds. A real player can end the wait by typing `ready` in party chat. A damage dealer in a fight is not waited for. 0 = off. |
| `AiPlayerbot.DungeonLead.Leash` | 60 | 10-300 | Yards you may fall behind before the leader waits for you. It then stands still until you are back within `PartySoftRange`, or have stood still for 10 seconds within this distance. |
| `AiPlayerbot.DungeonLead.PartySoftRange` | 40 | 10-150 | A bot farther than this from the leader holds the next pull. |
| `AiPlayerbot.DungeonLead.PartyHardRange` | 60 | 20-300 | A bot farther than this from the leader also stops the leader from walking on. It must be above `PartySoftRange`; if it is not, it becomes `PartySoftRange` + 10. A real player is held to `Leash` instead. |
| `AiPlayerbot.DungeonLead.PostCombatMinSeconds` | 3 | 0-30 | The shortest pause after a fight before the leader checks the party and moves on. |
| `AiPlayerbot.DungeonLead.PostCombatMinHealthPct` | 50 | 0-100 | After a fight the leader waits while anyone in the party has less health than this percent. 0 = do not wait. |
| `AiPlayerbot.DungeonLead.HeroicRestHealthPct` | 85 | 0-100 | In heroic dungeons the pause after a fight lasts while a member has less health than this percent, for `HeroicRestSeconds` at most. 0 = no rest. |
| `AiPlayerbot.DungeonLead.HeroicRestSeconds` | 20 | 0-120 | The longest that rest lasts. A party that is not healed by then walks on. 0 = no rest. |
| `AiPlayerbot.DungeonLead.HeroicRestBleedSeconds` | 60 | 0-180 | In heroic dungeons the rest lasts up to this long, counted from the end of the fight, while a member bleeds from a damage-over-time effect and a healer is near. 0 = no extension. |
| `AiPlayerbot.DungeonLead.StartBuffSeconds` | 20 | 0-120 | A run with a real player starts with a pause of up to this many seconds, so the bots can cast their buffs. It ends earlier when no bot has buffed for a few seconds, when you type `ready` in party chat (needs `PartyChat`), or when a fight starts. The same pause follows a wipe. 0 = no pause. |
| `AiPlayerbot.DungeonLead.PartyChat` | 1 | 0-1 | The party listens to the player of the run in party chat: `oom`, `mana` or `drinking` hold the party, `ready` ends the wait, `release` lets a waiting dead bot release. A bot healer that is drinking says so. 0 = off. |

## Walking the route, doors and events

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.ArriveDistance` | 8 | 1-30 | Yards from a route stop that count as arrived. |
| `AiPlayerbot.DungeonLead.StuckSeconds` | 45 | 5-600 | Seconds of walking without progress toward a stop before the stop counts as failed. Fights, waits and recoveries in between do not count as walking. |
| `AiPlayerbot.DungeonLead.StepWalkLimitSeconds` | 600 | 60-3600 | The most walking time one stop may take before it counts as failed. |
| `AiPlayerbot.DungeonLead.SkipOptional` | 0 | 0-1 | 1 = skip optional groups of enemies. Bosses, required groups, doors and events are never skipped. |
| `AiPlayerbot.DungeonLead.ObjectiveRetryRounds` | 2 | 1-5 | Rounds of attempts a boss or a required stop gets before the run ends as partial. |
| `AiPlayerbot.DungeonLead.DoorWaitSeconds` | 120 | 10-900 | How long the leader waits for a closed door to open before the stop counts as failed. |
| `AiPlayerbot.DungeonLead.EventWaitSeconds` | 600 | 60-1800 | How long a stop that uses an object or talks to a character waits for its event before it counts as failed. |
| `AiPlayerbot.DungeonLead.BossStateFromInstance` | 1 | 0-1 | A boss that the dungeon already counts as killed is not walked to. 0 = only the module's own record of kills decides. |
| `AiPlayerbot.DungeonLead.TankFormOnWalk` | 1 | 0-1 | A druid tank shifts back into bear form when it walks on. 0 = the class behaviour shifts it only in combat. |
| `AiPlayerbot.DungeonLead.DrownGuard` | 1 | 0-1 | Bots that stay under water too long are put on the nearest dry ground, and the party does not swim after a player who is in the water. A real player is never moved. 0 = off. |

## Pulls

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.PullRange` | 30 | 5-60 | Yards from the target at which the tank starts a pull. |
| `AiPlayerbot.DungeonLead.RangedPull` | 1 | 0-1 | The tank pulls groups from range and holds the fight at that spot. 0 = it runs in. Bosses are always pulled by attacking. |
| `AiPlayerbot.DungeonLead.PullInitiateTimeoutSeconds` | 10 | 1-30 | How long after the attack order the tank must be in combat before the pull counts as failed. |
| `AiPlayerbot.DungeonLead.PullEstablishTimeoutSeconds` | 8 | 1-60 | How long the tank may fight before the whole group has to be in the fight. |
| `AiPlayerbot.DungeonLead.PullMaxAttempts` | 2 | 1-5 | Pulls tried on one group before it is skipped. A skipped boss makes the run partial. |
| `AiPlayerbot.DungeonLead.TankOpensBoss` | 1 | 0-1 | At a boss the damage dealers and the healer do not attack before the tank has, but never wait more than 6 seconds. 0 = they attack at once. |
| `AiPlayerbot.DungeonLead.TankOpensPack` | 2 | 0-2 | The same wait at a group of enemies. (where) |
| `AiPlayerbot.DungeonLead.TankWaitsForPull` | 1 | 0-2 | The tank does not attack a group of the route by itself. It waits for the module's pull, so a ranged pull can be made. A pull that does not work is given up after a while. 1 = heroic dungeons and pull spots that the route names, 2 = every dungeon, 0 = off. |
| `AiPlayerbot.DungeonLead.OwnRangedPull` | 1 | 0-2 | Enemies that no route row names, which the tank attacks on its own, are pulled from range when the tank can, not by a charge into the group. (where) |
| `AiPlayerbot.DungeonLead.ArrivalHold` | 2 | 0-2 | The damage dealers keep waiting after the tank has been hit, until the pulled enemies stand next to the tank (6 seconds at most). (where) |
| `AiPlayerbot.DungeonLead.PrePull` | 2 | 0-2 | Before a pull the tank counts the group and what would join the fight (a patrol, or enemies that answer a call for help). If more than `PrePullMaxUnits` would fight, it waits for a patrol to pass or pulls from another spot. Every wait is limited. (where) |
| `AiPlayerbot.DungeonLead.PrePullMaxUnits` | 4 | 1-20 | A fight larger than this (the group plus what would join) makes `PrePull` act. |
| `AiPlayerbot.DungeonLead.PrePullAggroSlackYards` | 3 | 0-15 | Yards added to an enemy's notice range when `PrePull` counts who would join. |
| `AiPlayerbot.DungeonLead.PrePullBackMaxYards` | 20 | 5-40 | The longest walk to another spot to pull from. |
| `AiPlayerbot.DungeonLead.PrePullWaitMaxSeconds` | 20 | 1-20 | The longest wait for a patrol. |
| `AiPlayerbot.DungeonLead.PrePullBudgetSeconds` | 30 | 5-300 | The longest the whole `PrePull` decision for one group may take. |
| `AiPlayerbot.DungeonLead.WayStop` | 2 | 0-2 | The leader stops before it walks into an idle enemy that stands beside its path, and pulls that enemy first once the party is ready (30 seconds at most). (where) |
| `AiPlayerbot.DungeonLead.PullStand` | 2 | 0-2 | After a ranged pull the tank stays where it pulled from. It does not run or charge at its target until the target is within 4 yards or hits another member. It waits 8 seconds at most, or 20 seconds when the target stands beside an idle group. (where) |
| `AiPlayerbot.DungeonLead.MeleeStand` | 0 | 0-2 | A melee damage dealer stays with the party while its target is far from the tank and an idle enemy would notice a member there. 15 seconds at most. (where) Off by default. |
| `AiPlayerbot.DungeonLead.TankStand` | 0 | 0-2 | In a fight the tank does not walk to an enemy that stands where an idle enemy would notice it, as long as a ranged damage dealer can hit that enemy. 20 seconds at most for one enemy. (where) Off by default. |
| `AiPlayerbot.DungeonLead.ThreatHold` | 0 | 0-2 | A damage dealer leaves out an attack on an enemy that is on the tank when one more hit would make the enemy turn to the damage dealer. An enemy that is almost dead is finished. (where) Off by default. |
| `AiPlayerbot.DungeonLead.FollowerSpacing` | 1 | 0-2 | During a ranged pull every member but the tank stands a few yards farther from the group than the tank, so the group's first victim is the tank. (where) |
| `AiPlayerbot.DungeonLead.FollowerSpacingYards` | 8 | 2-20 | The distance of `FollowerSpacing`. |
| `AiPlayerbot.DungeonLead.MarksWithPull` | 1 | 0-2 | When the kill marks go up outside a fight. 0 = as soon as the enemy is near, 1 = not while the party rests or waits for a member, 2 = only when the pull begins. |

## Fights

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.CombatLeashRadius` | 30 | 10-80 | During a fight the tank does not chase a target farther than this from where the fight began. |
| `AiPlayerbot.DungeonLead.PickupRadius` | 200 | 10-250 | The tank leaves that spot to pick up an enemy that is beating a party member, but not an enemy farther away than this. |
| `AiPlayerbot.DungeonLead.BossLeashRadius` | 25 | 10-80 | The same as `CombatLeashRadius` for a boss fight, measured from the boss's own spot. |
| `AiPlayerbot.DungeonLead.AvoidAoe` | 1 | 0-1 | Every bot of a run keeps mod-playerbots' `avoid aoe` strategy on (otherwise only bots with a real player as master have it). It is not added when `Playerbots.AutoAvoidAoe` is 0. |
| `AiPlayerbot.DungeonLead.ConeDodge` | 1 | 0-1 | Party members step out of some boss attacks: Ingvar's Smash and Dark Smash in Utgarde Keep, Anub'arak's Pound in Azjol-Nerub, and the Corrupted Nova Totem of Mennu in the Slave Pens. 0 = off. |
| `AiPlayerbot.DungeonLead.EncounterNudge` | 1 | 0-1 | The fight with Mograine and Whitemane in Scarlet Monastery Cathedral is helped along when a step of its script never comes. 0 = off. |
| `AiPlayerbot.DungeonLead.HealerPeel` | 2 | 0-2 | The tank takes an enemy that attacks a healer (a bot or a real player) and taunts it off the healer. (where) |
| `AiPlayerbot.DungeonLead.PetHold` | 2 | 0-2 | A hunter's or warlock's pet does not start a fight and does not attack an enemy that is held by crowd control. (where) |
| `AiPlayerbot.DungeonLead.FleeGuard` | 1 | 0-1 | An enemy that runs for help at low health is finished where it runs, by ranged attacks and by roots and slows, and the tank does not follow it. This also puts the crowd control behaviour on the party's bots in every dungeon. 0 = off. |
| `AiPlayerbot.DungeonLead.FleeGuardArea` | 1 | 0-1 | With `FleeGuard`: root and slow spells that act around the caster (a mage's Frost Nova, a warrior's Piercing Howl) are used too, when they would not wake an idle enemy or break a held one. 0 = single-target spells only. |
| `AiPlayerbot.DungeonLead.NoFear` | 1 | 0-1 | The bots do not make an enemy run in fear, because a feared enemy runs into the next group. Fear spells of the class behaviour are not cast. 0 = off. |
| `AiPlayerbot.DungeonLead.KillOrder` | 2 | 0-2 | The party kills in the order skull, cross, square, then unmarked. (where) |
| `AiPlayerbot.DungeonLead.Interrupts` | 2 | 0-2 | The module names one bot for each enemy cast that matters (a heal, a hold on a member, a big hit) and the bot interrupts it. A second bot is the backup. (where) |
| `AiPlayerbot.DungeonLead.KickList` | 2 | 0-2 | Interrupts are spent only on the casts on the creature's must-interrupt list in the threat table. A creature without a list keeps the module's own rule. Needs `Interrupts` and `ThreatTable`. (where) |
| `AiPlayerbot.DungeonLead.ThreatTable` | 2 | 0-2 | The module uses the threat table (`sql/playerbots_dungeon_threat.sql`, [threat-table.md](threat-table.md)) to decide which enemies are worth crowd control, the kill order and how dangerous an enemy cast is. A creature without a row, or a server without the table, gets the module's own rules. (where) |

## Crowd control

Crowd control means putting an enemy out of the fight for a while, for example by sleep or by turning it into a sheep.

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.MarkCc` | 1 | 0-1 | The moon marks one enemy that a bot should crowd control. With `CcOpen` on, the module's plan puts up its own marks. |
| `AiPlayerbot.DungeonLead.CcOpen` | 2 | 0-2 | Crowd control is planned with the pull of a group of three or more enemies. The module picks which bot holds which enemy (sheep, shackle, sleep, banish, repentance, and hex for a shaman of level 80), marks it, and the bot casts. Two enemies are always left to be killed. (where) |
| `AiPlayerbot.DungeonLead.CcNeed` | 2 | 0-2 | The plan holds only as many enemies as the group needs, and none when it needs none. The threat table says how many. (where) |
| `AiPlayerbot.DungeonLead.CcHold` | 2 | 0-2 | Held enemies are not attacked while other enemies are left, and no area spell is cast near them. Works without `CcOpen`. (where) |
| `AiPlayerbot.DungeonLead.CcInFight` | 0 | 0-2 | A fight that no pull plan covers (the tank's own attack, for example) gets a crowd control plan when it has three or more enemies. Needs `CcOpen`. (where) Off by default. |
| `AiPlayerbot.DungeonLead.CcExtras` | 1 | 0-1 | Enemies that join a fight that is already on get crowd control too, in every dungeon. 0 = off. |
| `AiPlayerbot.DungeonLead.CcExtrasApproach` | 1 | 0-1 | With `CcExtras`: a caster that is too far away, or has no line of sight, walks into reach of its enemy first. 0 = it only waits. |
| `AiPlayerbot.DungeonLead.CcExtrasRoots` | 1 | 0-1 | With `CcExtras`: a druid's Entangling Roots may hold an enemy that joined a fight, if the enemy is no caster. 0 = no root orders. |
| `AiPlayerbot.DungeonLead.CcMarkers` | `""` | list | Which raid marker each kind of hold gets, as a list `kind=marker`. Kinds: polymorph, shackle, hibernate, banish, repentance, sap, trap, hex. Markers: star, circle, diamond, triangle, moon, square. Skull and cross are the kill order and cannot be used. Empty = the defaults: polymorph and shackle moon, hibernate circle, banish and repentance diamond, sap and hex star, trap triangle. |
| `AiPlayerbot.DungeonLead.CcPlayerBackupSeconds` | 5 | 0-30 | When a real player has a crowd control mark, a bot of the same class stands by and casts if nobody holds the enemy after this many seconds of the fight. |
| `AiPlayerbot.DungeonLead.CcSap` | 2 | 0-2 | With every crowd control plan the module judges whether a rogue's Sap could have held the enemy, and writes that into its records. Nothing is cast. (where) |
| `AiPlayerbot.DungeonLead.CcSapOpen` | 0 | 0-2 | A rogue opens a pull with Sap: it sneaks to the back of the enemy worth holding most and saps it, and the pull waits up to 12 seconds. (where) Off by default. |
| `AiPlayerbot.DungeonLead.CcTrap` | 0 | 0-2 | A hunter holds an enemy of a planned pull with a Freezing Trap. The pull waits up to 12 seconds for the trap. (where) Off by default. |
| `AiPlayerbot.DungeonLead.CcTimeoutSeconds` | 10 | 1-120 | How long an enemy with the moon, which nobody crowd controls, waits before it is a normal target again. |
| `AiPlayerbot.DungeonLead.CcAbsoluteTimeoutSeconds` | 45 | 1-600 | The ceiling for the wait above, even if the enemy never entered the fight. Not below `CcTimeoutSeconds`; if it is, it becomes `CcTimeoutSeconds`. |

## Recovery and the lead

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.WipeRecoverySeconds` | 300 | 30-3600 | The longest the recovery from a wipe may take before the run is given up. |
| `AiPlayerbot.DungeonLead.MaxWipesPerRun` | 3 | 0-20 | The run is given up when its wipes (the leading tank dying) exceed this number, so at the fourth wipe with 3. 0 = no limit. |
| `AiPlayerbot.DungeonLead.RecoveryTimeoutSeconds` | 60 | 10-600 | How long the leader tries to fix a party problem itself before it escalates. |
| `AiPlayerbot.DungeonLead.RecoveryEscalationSeconds` | 60 | 10-600 | How long the escalation (a bot member brought to the leader, never a real player) gets before the run is stopped as failed. A run that a player started waits up to 15 minutes for its player instead. |
| `AiPlayerbot.DungeonLead.RunBackOnFoot` | 1 | 0-1 | Dead and straggling bots walk back to the party. 0 = they are put back by teleport. |
| `AiPlayerbot.DungeonLead.RezOrder` | 1 | 0-1 | Out of combat the leader tells the party's resurrecter to resurrect a dead bot. 0 = the healer decides alone. |
| `AiPlayerbot.DungeonLead.LeadershipAcquireTimeoutSeconds` | 5 | 1-60 | How long a start waits to see the tank as group leader before it asks again. |
| `AiPlayerbot.DungeonLead.LeadershipReturnTimeoutSeconds` | 5 | 1-60 | The same when the lead is handed back at the end. |
| `AiPlayerbot.DungeonLead.LeadershipMaxAttempts` | 3 | 1-10 | Lead requests per hand-over before giving up. A start is stopped, a hand-back is logged as failed. |

## Dungeon finder

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.QueueAutoStart` | 0 | 0-1 | Off by default (not tried yet with a real player in a game client). 1 = a dungeon-finder group with a real player in it starts the module's run on its own: the bot tank leads (see [Start from the dungeon finder](../README.md#start-from-the-dungeon-finder)). 0 = only a start by hand. |
| `AiPlayerbot.DungeonLead.QueueFill` | 0 | 0-1 | Off by default. A player on a listed account (`QueueFillAccounts`) who queues alone for one dungeon that has a route gets the other four seats from mod-playerbots' AddClass bots, which are the characters of the accounts with `account_type` 2 in the table `playerbots_account_type`. The bots join the finder with the missing roles at the player's level. While it waits, the fill keeps random bots out of the finder for that dungeon. The player's own queue is never changed. Needs `QueueAutoStart` = 1. |
| `AiPlayerbot.DungeonLead.QueueFillAccounts` | `""` | list | Comma-separated account ids the fill is made for, for example `101,102`. Empty = nobody. |

## Debug and telemetry

| Key | Default | Range | What it does |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.DebugDefault` | 0 | 0-1 | 1 = the detailed notes for bug reports are on from the start of every run (as after `startdungeon debug`). |
| `AiPlayerbot.DungeonLead.EnemyCastTelemetry` | 1 | 0-1 | Records what the enemies of a fight cast, counted per fight. Only data for reports; it changes no behaviour. 0 = off. |
| `AiPlayerbot.DungeonLead.EventLog` | 1 | 0-1 | 1 = every event of a run goes to `DungeonLeadEvents.v2.jsonl` and `DungeonLeadSessions.csv`, about 2 MB per run; a bug report and the replay tools need them. 0 = neither file is written; the runs themselves are the same. |
| `AiPlayerbot.DungeonLead.LogMaxFileMB` | 64 | 1-4096 | A data file of the module that reaches this size is renamed to `NAME.1` (an older `NAME.1` to `NAME.2` and so on) and a new one is started. Never more than a sixth of `LogTotalMB`. |
| `AiPlayerbot.DungeonLead.LogKeepFiles` | 5 | 0-99 | How many renamed files are kept per name. 0 = a full file is deleted and started again. |
| `AiPlayerbot.DungeonLead.LogTotalMB` | 512 | 5-65536 | The hard limit for all data files of the module together, scan files included; the oldest are deleted first. 512 MB hold about 200 runs. Files from before an update that are over the limit are deleted when the server starts: move them away first if you want to keep them. |
