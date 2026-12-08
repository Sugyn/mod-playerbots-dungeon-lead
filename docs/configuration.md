# Configuration

Every setting of Dungeon Lead is optional. If you change nothing, the module uses the defaults
below. The [README](../README.md#configuration) lists the few settings most owners change; this page
lists all of them.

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

A value outside its range is written to `Playerbots.log` and replaced by an allowed value (a value that
is not a number takes the default; `PartyHardRange` and `CcAbsoluteTimeoutSeconds` have their own rule,
shown in their rows). A setting that is not in your file keeps its default.

## All settings

Time settings are in seconds, distances in yards. A "real player" is a human player, as opposed to a
bot.

| Key | Default | Range | Meaning |
|---|---|---|---|
| `AiPlayerbot.DungeonLead.HealerManaPct` | 20 | 0-100 | below this healer mana %, the leader holds instead of walking on or pulling |
| `AiPlayerbot.DungeonLead.Leash` | 60 | 10-300 | yards the real player may fall behind before the leader waits |
| `AiPlayerbot.DungeonLead.ArriveDistance` | 8 | 1-30 | yards from a route step that count as arrived |
| `AiPlayerbot.DungeonLead.PartySoftRange` | 40 | 10-150 | a party member farther than this from the leader holds the next pull |
| `AiPlayerbot.DungeonLead.PartyHardRange` | 60 | 20-300 | a party member farther than this also stops the leader from walking on; must be above `PartySoftRange`, otherwise it becomes `PartySoftRange` + 10 (the real player is held to `Leash` instead) |
| `AiPlayerbot.DungeonLead.PostCombatMinSeconds` | 3 | 0-30 | shortest pause after a fight before the leader checks the party and moves on |
| `AiPlayerbot.DungeonLead.PostCombatMinHealthPct` | 50 | 0-100 | out of combat the leader waits while anyone in the party is below this health %; 0 = do not wait |
| `AiPlayerbot.DungeonLead.PullRange` | 30 | 5-60 | yards from the pull target at which the leader starts a pull; also how far from the leader a creature it pulls on its own (not one already attacking the party) may stand |
| `AiPlayerbot.DungeonLead.RangedPull` | 1 | 0 / 1 | pull trash from range with mod-playerbots' ranged pull and hold the fight at that spot; 0 = run in; bosses are always pulled by attacking |
| `AiPlayerbot.DungeonLead.PullInitiateTimeoutSeconds` | 10 | 1-30 | how long after the attack order the tank must be in combat before the pull counts as failed |
| `AiPlayerbot.DungeonLead.PullEstablishTimeoutSeconds` | 8 | 1-60 | how long the tank may be fighting before the pack has to be engaged on it |
| `AiPlayerbot.DungeonLead.PullMaxAttempts` | 2 | 1-5 | pulls tried on one pack before it is skipped and reported (a skipped boss makes the run partial) |
| `AiPlayerbot.DungeonLead.CombatLeashRadius` | 30 | 10-80 | during a fight the tank does not chase a target farther than this from where the fight began |
| `AiPlayerbot.DungeonLead.PickupRadius` | 200 | 10-250 | the tank leaves the spot where the fight began to pick up a mob that is beating a party member, but not to a mob farther than this from that spot (never less than the leash radius in force); a mob beating another member who stands within the leash radius of the tank is picked up up to this radius plus the leash radius out |
| `AiPlayerbot.DungeonLead.BossLeashRadius` | 25 | 10-80 | the same, anchored at the boss's own spot |
| `AiPlayerbot.DungeonLead.MarkCc` | 1 | 0 / 1 | place the moon on a crowd-control target |
| `AiPlayerbot.DungeonLead.CcTimeoutSeconds` | 10 | 1-120 | grace before a moon-marked target that nobody crowd-controls is released into normal targeting |
| `AiPlayerbot.DungeonLead.CcAbsoluteTimeoutSeconds` | 45 | 1-600 | ceiling on the grace above, whether or not the target entered combat; not below `CcTimeoutSeconds`, otherwise it becomes `CcTimeoutSeconds` |
| `AiPlayerbot.DungeonLead.SkipOptional` | 0 | 0 / 1 | 1 = skip optional trash pulls (never bosses, required trash, doors or events) |
| `AiPlayerbot.DungeonLead.ObjectiveRetryRounds` | 2 | 1-5 | rounds of attempts a boss or required objective gets before the run ends partial |
| `AiPlayerbot.DungeonLead.DoorWaitSeconds` | 120 | 10-900 | how long the leader waits for a closed door to open before the step counts as failed |
| `AiPlayerbot.DungeonLead.EventWaitSeconds` | 600 | 60-1800 | how long a `use` or `talk` step waits for its event before it counts as failed |
| `AiPlayerbot.DungeonLead.StuckSeconds` | 45 | 5-600 | seconds of walking without progress toward a step before it counts as failed (fights, waits and recoveries in between are not walking, and a kill restarts the count; fights without a kill do not) |
| `AiPlayerbot.DungeonLead.StepWalkLimitSeconds` | 600 | 60-3600 | consecutive walking time one step may take before it counts as failed |
| `AiPlayerbot.DungeonLead.RecoveryTimeoutSeconds` | 60 | 10-600 | how long the leader tries to fix a party problem itself before it escalates |
| `AiPlayerbot.DungeonLead.RecoveryEscalationSeconds` | 60 | 10-600 | how long the escalation (a bot member brought to the leader, never a real player) gets before the run is stopped as failed; a session a player started waits up to 15 minutes for its player instead |
| `AiPlayerbot.DungeonLead.WipeRecoverySeconds` | 300 | 30-3600 | the longest the recovery from a wipe may take before the run is given up |
| `AiPlayerbot.DungeonLead.MaxWipesPerRun` | 3 | 0-20 | the run is given up when its wipes (the leading tank dying) exceed this number, so at the fourth with 3; 0 = unlimited |
| `AiPlayerbot.DungeonLead.RunBackOnFoot` | 1 | 0 / 1 | dead and straggling party bots come back on foot; 0 = put back by teleport as before (read at server start) |
| `AiPlayerbot.DungeonLead.RezOrder` | 1 | 0 / 1 | out of combat the leader orders the party's resurrecter to cast on a held dead bot; 0 = the healer decides alone (read at server start) |
| `AiPlayerbot.DungeonLead.PartyChat` | 1 | 0 / 1 | the party listens to the player of the run in party chat: `oom`, `mana` or `drinking` hold the next walk and pull until the player's mana is back and they are not drinking (90 seconds at most), `ready` ends the wait; a bot healer that the party waits for says in party chat that it is drinking; 0 = off (read at server start) |
| `AiPlayerbot.DungeonLead.AvoidAoe` | 1 | 0 / 1 | the session keeps mod-playerbots' `avoid aoe` combat strategy on for every party bot (it is otherwise on only for bots with a real player as master); not added when `Playerbots.AutoAvoidAoe` is 0; restored when the session ends (read at server start) |
| `AiPlayerbot.DungeonLead.TankOpensBoss` | 1 | 0 / 1 | at a boss row the party's damage dealers and healer do not attack the boss before the leading tank has engaged it (it is the boss's victim, or in combat with it for 2 seconds), and never wait longer than 6 seconds after the pull order; 0 = they attack as soon as the boss is marked, as before (read at server start) |
| `AiPlayerbot.DungeonLead.TankOpensPack` | 1 | 0-2 | the same wait for a trash pack row (a row that is no boss row, with creatures of its own): the party's damage dealers and healer do not attack its creatures before the leading tank has engaged them, with the same releases and the 6 second bound after the pull order; 0 = never, 1 = heroic dungeons only (normal dungeons are left as they were), 2 = every dungeon; a creature the leader meets on the way with no row is not held (read at server start) |
| `AiPlayerbot.DungeonLead.TankWaitsForPull` | 1 | 0-2 | at a row the pull controller works, the leading tank does not attack the row's creatures by itself (mod-playerbots' tank attack starts the moment the skull is placed) until the controller has ordered the pull or a fight has begun, so the ranged pull is made; a creature that attacks the party is engaged at once and a running fight is untouched; a row without a stand spot is released after 8 seconds with the party ready and the creature in range, after about 30 seconds of waiting for the party, when the order is refused, and when the pull fails (an order that started no fight), and the old behaviour returns for that pull; the wait is also lifted while a member of the party fights something (not at a row with a stand spot), and no pull is ordered then; the pull is ended early when a creature attacks another member or the tank has been in combat about 4 seconds with the target still out of melee reach (never at a row with a stand spot); the damage dealers and the healer wait at every row the tank waits at; a row with a stand spot is held while it is worked (it has no melee fallback); a boss row without a stand spot is not held; 0 = never, 1 = heroic dungeons and any row with a stand spot (a normal dungeon without one is left as it was), 2 = every dungeon (read at server start) |
| `AiPlayerbot.DungeonLead.OwnRangedPull` | 1 | 0-2 | trash that no route row names, opened by the leading tank's own attack (the grind strategy's "attack anything", for the nearest creature in range), is pulled with mod-playerbots' ranged pull (a shot or spell from where the tank stands, the pack comes to it) instead of a melee charge into the pack; when the pull cannot be made (no ranged weapon or pull spell, no line of sight, the order refused) or the same creature was pulled that way a minute ago, the tank attacks as before at once - no wait, no retry loop; the readiness, range, evade, talk NPC and stand spot gates are untouched; the damage dealers and the healer wait for up to 5 seconds, until a creature of the pack has a victim (and melee damage dealers in a heroic dungeon do not run in); 0 = never, 1 = heroic dungeons (a normal dungeon is left as it was), 2 = every dungeon (read at server start) |
| `AiPlayerbot.DungeonLead.HeroicRestHealthPct` | 85 | 0-100 | in a heroic dungeon the pause after a fight lasts while a member of the party is below this health %, for `HeroicRestSeconds` at most (the healer heals a member below `Playerbots.AlmostFullHealth`, 85 by default, so a higher value only waits for natural regeneration); normal dungeons wait for `PostCombatMinHealthPct` as before; 0 = no rest (read at server start) |
| `AiPlayerbot.DungeonLead.HeroicRestSeconds` | 20 | 0-120 | the longest that rest is held, counted from the end of the fight; a party that is not back up to the health by then walks on (a pause, not a recovery: it cannot end the run), and no new pull starts during it; a value not above `PostCombatMinSeconds` has no effect; 0 = no rest (read at server start) |
| `AiPlayerbot.DungeonLead.BossStateFromInstance` | 1 | 0 / 1 | a route boss the instance credits as done (completed-encounter mask), with nothing of it alive, counts as killed, so the party does not walk to a boss that died before the session; a boss credited but alive again is fought; 0 = only the session's own kills and creature presence decide (read at server start) |
| `AiPlayerbot.DungeonLead.LeadershipAcquireTimeoutSeconds` | 5 | 1-60 | how long a session waits to see the tank as group leader before it asks again |
| `AiPlayerbot.DungeonLead.LeadershipReturnTimeoutSeconds` | 5 | 1-60 | the same when handing the lead back at the end |
| `AiPlayerbot.DungeonLead.LeadershipMaxAttempts` | 3 | 1-10 | lead requests per transfer before giving up (a start is aborted, a hand-back is logged as failed) |
| `AiPlayerbot.DungeonLead.QueueAutoStart` | 0 | 0 / 1 | 1 = the bot tank of a dungeon-finder group with a real player leads the run by itself (see [Start from the dungeon finder](../README.md#start-from-the-dungeon-finder)) |
| `AiPlayerbot.DungeonLead.DebugDefault` | 0 | 0 / 1 | 1 = `startdungeon debug` on from the start |

The settings for test servers and for developers (`Validation...`, `Canary...` and
`MaxPartiesPerRun`) are in [testing.md](testing.md).
