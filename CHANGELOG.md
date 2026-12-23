# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions are `MAJOR.MINOR.PATCH-alpha`
while the module is in alpha.

## [Unreleased]

### Added

- The module's log files have a size limit. A full file is renamed to `NAME.1` and a new one is started (`LogMaxFileMB`, `LogKeepFiles`), and all files together never take more than `LogTotalMB` (default 512 MB, about 200 runs). Before you upgrade: if the log files together are over `LogTotalMB`, old ones are deleted when the server starts; move `DungeonLeadEvents.v2.jsonl` and `DungeonLeadSessions.csv` away first if you want to keep them.
- The event log can be turned off (`EventLog = 0`; on by default). The runs are the same without it, but bug reports and the replay tools need it.

### Changed

- The replay tools and `tools/summarize_runs.py` read a log over its renamed files, so a run that lies across two files is read whole.

## [0.21.0-alpha] - 2026-12-23

Before you upgrade: this version needs a newer AzerothCore (Playerbot branch) and a newer mod-playerbots, because the module now reads spell cooldowns through the core's spell history. The minimum is AzerothCore `03fe795879c9` and mod-playerbots `b239315262c4`; older revisions do not build (see "Requirements" in the README). Load `sql/playerbots_dungeon_route.sql` again, and load `sql/playerbots_dungeon_threat.sql` too (its columns changed; with the old table the module logs an error and runs without it). Then build again and restart the worldserver.

### Added

- Crowd control is planned with the pull. Before a pull of three or more enemies the tank picks which bot holds which enemy (sheep, shackle, sleep, banish and similar), marks it with a raid marker, and the party leaves held enemies alone and keeps area spells away from them (`CcOpen`, `CcHold`, `CcNeed`, `CcMarkers`; on in every dungeon). A group that needs no crowd control gets none.
- Enemies that join a fight that is already on get crowd control too (`CcExtras`, `CcExtrasApproach`, `CcExtrasRoots`; on).
- Interrupts: the module names one bot for each enemy cast that matters, such as a heal or a hold on a member (`Interrupts`, `KickList`; on in every dungeon).
- The kill order is skull, then cross, then square (`KillOrder`; on in every dungeon). Kill marks go up only when the party is ready to pull (`MarksWithPull`, default 1).
- A threat table for the creatures of the route dungeons: what each one casts, what crowd control works on it and which casts must be interrupted. The module uses it for the points above (`ThreatTable`; on; it comes from `sql/playerbots_dungeon_threat.sql`).
- The tank protects the healer: an enemy that attacks a healer is taunted off the healer (`HealerPeel`; on in every dungeon).
- Cleaner pulls. The damage dealers wait until the pulled enemies have reached the tank (`TankOpensPack` and `ArrivalHold`; on in every dungeon). The tank waits for its pull instead of charging (`TankWaitsForPull`; on in heroic dungeons and at pull spots that the route names). Enemies that no route row names are pulled from range by the tank's own attack (`OwnRangedPull`; on in heroic dungeons). The others stand a few yards behind the tank during a ranged pull (`FollowerSpacing` and `FollowerSpacingYards`; on in heroic dungeons).
- Before a pull the tank counts what would join the fight. It waits for a patrol to pass or steps back to pull from another spot (`PrePull`, `PrePullMaxUnits` and the other `PrePull...` settings; on in every dungeon).
- After a ranged pull the tank stays where it pulled from instead of charging in (`PullStand`; on in every dungeon). The leader stops before it walks into an enemy that stands beside its path and pulls that enemy first (`WayStop`; on in every dungeon).
- Off by default, for owners who want to experiment: melee damage dealers and the tank stay back from an enemy that stands beside an idle group (`MeleeStand`, `TankStand`), damage dealers hold back an attack that would pull an enemy off the tank (`ThreatHold`), a hunter traps an enemy (`CcTrap`), a rogue opens a pull with Sap (`CcSapOpen`), and crowd control for a fight that began without a pull plan (`CcInFight`).
- Pets of hunters and warlocks no longer start fights or break crowd control (`PetHold`; on in every dungeon).
- Enemies that run for help are finished before they reach it, and the bots no longer make enemies run in fear into the next group (`FleeGuard`, `FleeGuardArea`, `NoFear`; on).
- Bots no longer drown, and the party does not swim after you when you go into the water (`DrownGuard`; on).
- Some boss attacks are dodged: Ingvar's Smash and Dark Smash in Utgarde Keep, Anub'arak's Pound in Azjol-Nerub, and the Corrupted Nova Totem of Mennu in the Slave Pens (`ConeDodge`; on). The fight with Mograine and Whitemane in Scarlet Monastery Cathedral no longer gets stuck (`EncounterNudge`; on).
- More waiting where it helps. In heroic dungeons the party rests after a fight until it is healed (`HeroicRestHealthPct`, `HeroicRestSeconds`, `HeroicRestBleedSeconds`; on). The party waits for damage dealers that are low on mana, and a low damage dealer is told to drink (`DpsManaPct`; default 50). A healer who is a real player has a mana line of its own (`PlayerHealerManaPct`; default 50). A run with a real player starts with a short pause so the bots can buff (`StartBuffSeconds`; default 20 seconds).
- A druid tank goes back into bear form when it walks on (`TankFormOnWalk`; on).
- Party chat: `release` lets a dead bot that waits for a resurrection release now, and the wait words are also understood inside a short message such as "need mana" or "drinking now".
- Optional, off by default: a player on a listed account who queues alone in the dungeon finder for a dungeon with a route gets the other four seats from mod-playerbots' AddClass bots. While it waits it keeps random bots out of the finder for that dungeon (`QueueFill`, `QueueFillAccounts`; needs `QueueAutoStart` = 1).
- For test servers: a dungeon scan (`.dungeonlead scan`), rotating test parties, gear bands, a capability table, party fit checks, and route tools (`tools/route_near_mobs.py`, `tools/route_densify.py`, `tools/check_route_doors.py`).

### Changed

- The healer's mana line is 85 (`HealerManaPct`; it was 20): the party waits until the healer has more mana before it walks on or pulls.
- Routes: many routes now have a row for every group of enemies on the way, so groups are pulled one at a time; for example Wailing Caverns, Shadowfang Keep, Blackfathom Deeps, Stormwind Stockade, Scarlet Monastery, Razorfen Downs, Razorfen Kraul, Uldaman, Zul'Farrak, Gnomeregan and the Deadmines, and the heroic Hellfire Ramparts, Blood Furnace, Underbog and The Nexus.
- Routes: pulls from safe spots in several dungeons, such as Drak'Tharon Keep, Azjol-Nerub, The Nexus, Utgarde Keep, Shadowfang Keep, Razorfen Kraul, Underbog, Hellfire Ramparts, Blood Furnace, Mana-Tombs, Slave Pens and the Deadmines.
- Routes: Gnomeregan has a full route; Wailing Caverns ends at Verdan the Everliving; Azjol-Nerub reaches Anub'arak by the jump into the lake; Razorfen Kraul ends at Charlga Razorflank and leaves out the dead end with Roogug.
- Heroic dungeons have complete routes of their own (they were copies of an old boss list).

### Fixed

- The tank no longer walks back and forth between two dead ends, or gets stuck under a staircase.
- Fights no longer hang on an enemy that cannot reach its target (stairs, a floor above or below, a vehicle rider).
- Tanks: a druid stays in bear form for the whole fight; warriors and druids no longer charge out of the fight area or into the next group; a warrior with a bow, gun or crossbow pulls from range; a bear's ranged pull works.
- The party no longer runs past the tank to a boss nobody pulled, and the tank no longer walks to the next boss while the party rests.
- The party no longer waits minutes for an enemy that never comes, or stands still while the last enemy hits someone around a corner.
- Critters are no kill targets any more; enemy wards and totems are killed first; the party does not wait for an enemy that is only sheeped.
- A dead bot waits for a real player who can resurrect it before it releases; waiting for a player who fell behind no longer starts and stops.
- A heroic run ends with a clear message at the daily instance reset instead of freezing the party.
- A bot brought back to the leader is no longer put among enemies.
- Deadmines: the two Heavy Doors are opened, and the party no longer jumps off the ship. Shadowfang Keep: the right lever opens each cell door.
- "no, mana is fine" is no longer taken as a wait word.

### Known issues

- Runs are slower. Compared with the results table of 0.20.0-alpha (made with one test party), the median run takes longer in 11 of the 12 dungeons, for example Wailing Caverns 32 -> 52 minutes and Razorfen Kraul 48 -> 53 minutes. That is the price of the safer pulls: the party waits more at stand spots, holds and for patrols.
- Druid tanks are the weakest tanks: in the test runs of this release, every run that did not reach the end of its route was with the test party that has a druid tank (P3 in the results table).
- In one test run in the Deadmines the party waited for the healer's mana until the run gave up.

## [0.20.0-alpha] - 2026-12-07

### Added

- `docs/dungeons.md`: Hellfire Ramparts, Blood Furnace, Slave Pens, Underbog, Mana-Tombs and The Nexus are Verified; Utgarde Keep, Azjol-Nerub and Drak'Tharon Keep are listed as Experimental (a new level: tested, but bot-only parties reach the route end in fewer than 80 % of runs) with the reason.
- Telemetry only: a `first_hit` event, once per step with a stand spot, names the player of the group (or the owner of the pet) that first engaged the row's unit - its role, its distance to the unit and to the leader, whether the unit already held a raid icon of the group, and how far from the stand spot the leader stood at that moment. It comes from the core's engagement hook (once per creature engagement, not per hit) and answers who opens a stand row's fight away from the spot (Drak'Tharon Keep's Novos). Not progress of the session.
- Telemetry only: a `fight_opener` event, once per fight with `fight_started`, names the member that opened it - the member engaged with the fight's first unit, ranked by whether it attacks the unit - with its role, its distance to the unit and to the leader, how many members were engaged, whether the current step has a stand spot and whether the leader stands on it. It answers who opens a fight away from the leader (Drak'Tharon Keep's Novos was opened from 39-50 yards with nobody named). Not progress of the session.
- A route row (boss, required or event) can name the spot where the party holds its fight with `stand=<x>/<y>/<z>` in its note. The leader walks to the spot instead of to the unit, makes the pull from it, and the fight is anchored there, so the leash is measured from the spot. While the row's unit cannot be attacked (not selectable, not attackable or immune) the party waits at the spot, makes no pull at it and fights only what comes to it; a unit that stands out of reach of the spot is fought as before, and the lulls between the waves of that wait are not counted as the pack resetting. The pull from the spot is the ranged pull only, with no melee fallback (a refused order fails the try), and the hold at the spot is bounded: 4 minutes with no pull under way (no line of sight to the unit, the unit beyond `PullRange`) fail the objective. Rows without the token behave as before. Telemetry: the `stand_spot`, `stand_hold_start` and `stand_hold_timeout` events and the `combat_anchor_set` kind `stand`; `tools/validate_routes.py` checks the token.

- A route row (boss, required or event) can name creatures the party kills first with `first=<entry>[/<entry>...]` in its note. While one of them is alive and in the fight it ranks above the boss in the target plan, and the boss does not keep the skull against it; the second one takes the cross from a kept secondary, and none of them is chosen as a new crowd control target. A row without the token, or with one that is not a list of entries, behaves as before. `tools/validate_routes.py` checks the token. Example: the Chaotic Rifts of Anomalus in The Nexus, each of which spawns a Crazed Mana-Wraith about every ten seconds and were killed late because the boss kept the skull.
- Telemetry only: a `boss_fight_sample` event every 10 seconds for each route boss of a running fight (the boss's health, whom it attacks and in which role, and for each party member its distance to the boss and its angle from the boss's facing - front, side or back - and whether it lives), and a `boss_phase` event when a route boss changes creature entry, becomes unattackable or attackable again, or changes model during the fight (a phase change such as a boss that feigns death and returns transformed), at most 12 per boss and fight. The `party_roster` event carries each member's talent tab (`spec_tab`). None of them is progress of the session.
- At a boss row the party's damage dealers no longer start attacking the boss before the leading tank has engaged it. mod-playerbots' bots attack the skull-marked unit as soon as it is marked and in sight, so a member without threat on the boss often opened the fight and took its first heavy hit (Utgarde Keep's Ingvar, whose frontal Smash killed the rogue in the first seconds). While the boss row's pull is under way the pull controller holds the party's `dps assist` against the row's units until the boss attacks the leader or the leader has been in combat with it for 2 seconds; the wait is released at once for a boss that already attacks another member and ends 6 seconds after the pull order at the latest, so a fight never waits on it. Healing, buffs and fighting what attacks a member are not held. `AiPlayerbot.DungeonLead.TankOpensBoss` (default 1) switches it off; a `boss_open` event records each hold when it ends (not progress of the session).

### Changed

- The route digest of the run context includes each row's note, since note tokens (`encounter=`, `confirm=state`) change what a step does; a note change now shows as a route change when runs are compared (the digest of unchanged route data differs once from earlier builds).
- The Nexus (normal and heroic): the route uses the three Containment Spheres after the bosses that unlock them and before Keristrasza, who cannot be attacked until all three are used (update `0010_nexus_containment_spheres.sql`; restart the worldserver after applying it).
- Blood Furnace (normal and heroic): the route pulls the cell lever before Broggok, who is passive and immune until the cell waves it starts are cleared; the waves themselves stay unmodeled (update `0011_bf_broggok_lever.sql`; restart the worldserver after applying it).
- Utgarde Keep (normal and heroic): Dalronn the Controller is a boss row next to Skarvald, because the encounter is done only when both are dead (update `0012_uk_dalronn.sql`; restart the worldserver after applying it).
- Utgarde Keep (normal and heroic): the three Dragonflayer Forge Masters before Prince Keleseth are route steps, killed in order 1-2-3 (a later one evades until the one before it has been engaged), and path anchors split the long legs to Keleseth, Skarvald and Ingvar (update `0013_uk_forge_masters.sql`; restart the worldserver after applying it).
- Azjol-Nerub (normal): the corridor group and the three watcher groups before Krik'thir the Gatewatcher are route steps, pulled one at a time instead of together with the boss (pulling Krik'thir first calls the whole room), and path anchors split the leg from Krik'thir to Hadronox (update `0014_an_watcher_groups.sql`; restart the worldserver after applying it).
- Drak'Tharon Keep (normal): the ghoul den before Trollgore is pulled in two groups from the mouth of the corridor (a path anchor and two route steps, plus an optional step for the east group) instead of being walked into, and path anchors split the leg from King Dred to Tharon'ja (update `0015_dtk_ghoul_den.sql`; restart the worldserver after applying it).
- Mana-Tombs (normal): 22 more optional pack steps for the groups that stand on the way (after Pandemonius, on the approach to Tavarok, in the west corridor, in the antechamber and the two Mana Leech packs before Nexus-Prince Shaffar), so each is pulled with the readiness check instead of being met by walking into it (update `0016_mt_pack_rows.sql`; restart the worldserver after applying it).
- The Nexus (normal): the four Mage Hunter groups before Telestra and the Azure Enforcer group before Anomalus are optional route steps, and path anchors split the legs from Telestra to Anomalus and from Anomalus to Ormorok, where a single path query ends short (update `0017_nexus_pack_rows.sql`; restart the worldserver after applying it).
- Drak'Tharon Keep (normal and heroic): the party holds the Novos fight at a spot 27 yards south of him on the same floor, outside his Arcane Field, instead of walking up to him (`stand=-379/-765/28.5` in the row's note; update `0018_dtk_novos_stand.sql`, restart the worldserver after applying it). A module build without stand spots ignores the note.
- The Nexus (normal): the group of Mage Hunters on the Telestra platform above the lower ramp is an optional route step, a third path anchor at the top of the lower ramp keeps the path to the Azure Enforcer group on the navmesh, and Anomalus' row names his Chaotic Rifts to be killed first (`first=26918` in the row's note; update `0019_nexus_platform_rifts.sql`; restart the worldserver after applying it). A module build without kill-first units ignores the note.
- A `use` row whose note says `confirm=state` (the three Containment Spheres of The Nexus) counts as done only when the object it used has left its spawn state, an object that is out of its spawn state already counts as done, and the leader otherwise waits for the object to become selectable instead of using it in vain (the world ignores such a use silently); `tools/validate_routes.py` checks the token.

### Fixed

- A party bot that falls through the world (no ground and no navmesh under it) is put back; the existing correction only lifts a bot 2.5-8 yards below a floor it still sees. A bot (never a real player) that is off the ground for 8 seconds, has dropped 25 yards since it left the ground and is 40 yards below the last spot it stood on (150 yards in a fight) is moved next to the leader when the leader stands on the ground, else to that spot, else to the entrance; a bot in water, on a transport or a vehicle, in flight or in its own drop is left alone, and one that needs more than 3 rescues in 3 minutes is not moved again. A `fall_rescue` event and a `member_teleport` (context `fall_rescue`) record it.
- A recovery's clocks are restarted by a fight at most 3 times (`kMaxFightRestarts`): a wait that nothing else bounds (a dead or lost member, a straggler that is no bot) is no longer stretched for ever by the fights in between. The count ends with the recovery.
- Telemetry: the `fight_opener` event names the unit nearest the leader as the fight's first unit (it took the first of the attackers in the party's order), and its documentation lists `fight_id`.
- Fights without a kill no longer keep the leader's stuck watch quiet. The walk's stuck measurement was started over every time the party got back to walking, so a loop in which a member walked alone into a pack, died, was revived and waited for, again and again, never let the watch add up its `StuckSeconds` of walking and ended only at the run's timeout. The measurement now goes on across fights, waits and recoveries (the time away is left out) unless a creature died in between, so such a loop ends in `leader_unstuck` or the step's failure after `StuckSeconds` of walking in all - about a quarter of an hour in the measured loop. Example: a platform group above the leader's lower ramp in The Nexus.
- A recovery that is open when a fight begins no longer carries the fight's time into its clocks: the reason window, the episode cap and the step start over on the first pass after the fight (a `recovery_clock_restart` event says so), so a long fight cannot end the run with the recovery windows it used up. Example: a straggler wait that was still open when the Novos fight in Drak'Tharon Keep began ended the run a few seconds after the boss died, when the healer's low mana was seen as a new reason. The episode cap stays shared across a change of reason, which keeps it bounding a party that flaps between reasons. A run that ends because a recovery ran out is `player_missing` only when the reason concerns the session's player (the master, or a member that is no bot); a bot's reason (`party_fragmented`, `member_lost`, `member_dead`, `persistent_wait`) ends it with the new failure reason `recovery_timeout`.
- The party keeps away from a stand row's unit until the leader holds the spot. The target plan's skull and cross are no longer placed while the current step names a stand spot, the leader is not in a fight and has not reached the spot, and a mark the module left up is taken off; the marks follow on the first pass after the leader arrives (a `mark_hold` event says what was held back). Party bots attack whatever carries the skull, also out of a fight, so a unit marked while the leader was still walking was attacked by the members from where they stood. Example: Drak'Tharon Keep's Novos was marked 6-8 seconds before each of five fights, 65-70 yards from the leader, and every fight opened 31-66 yards from the spot.
- The leader's own pulls wait while the current step names a stand spot: it no longer opens the step's fight itself from wherever it stands when it sees a creature on the way (the row's unit included), so the fight is opened from the spot by the pull controller's pull. A creature that already attacks the party is still engaged. Example: Drak'Tharon Keep's Novos, who was opened from 6-10 yards, inside his Arcane Field, instead of from the spot. `pull_gate` names the new reason `stand_spot`.
- A creature in evade mode is no longer chosen as a pull target (the leader's own pull, the pull controller's target, the target plan's candidates), and one that goes into evade mode right after the party engaged it is left out of the leader's own pulls for 60 seconds, so the leader walks on with its route instead of pulling it again and again; the pull controller takes the pack's next member when its first choice evades. A creature that beats a member of the party is never affected. Example: Utgarde Keep's Dragonflayer Forge Masters, where the third evades on engage unless the second was engaged. A `unit_evaded` event records each such unit once per fight, and `pull_gate` names the new reasons `evading` and `evaded`.
- The stall watch counts the leader as moving only when it leaves a 5 yard spot (it was 2 yards from the position where the movement clock was last restarted, which a leader turning or circling in place kept resetting), so a leader that circles around a unit it cannot pull ends as `session_stalled` after the 5 minutes; `ms_since_move` in the event is the time since the leader last left that spot.
- A route row with several spawn points keeps the point the walk is on while it has a living creature, and moves to the nearest point with one only when it has none, instead of the destination changing between two live points on every tick.
- A validation party's damage dealers get a damage spec: a dps slot whose randomly chosen spec tanks or heals (a Protection warrior, a Holy priest, a Restoration shaman, a Feral druid that tanks) is switched to a damage spec of its class, and a bot that still tanks or heals, or has no talent points because the premade spec link of its class is not set, is not used, so a test party no longer has two tanks. `AiPlayerbot.DungeonLead.ValidationDpsSpec` (default 1) turns it off (0 = the randomizer's choice, as before).
- A pack row no longer pulls a boss that stands near it: before a pull, the target plan leaves a boss (a creature the module ranks as a boss, or the entry of a boss row of the route) out of the scan of any row that is not a boss row, unless the row is about that creature or it already fights the party, so the pull, the mark and the plan go to the pack's own members. Example: the watcher group before Krik'thir in Azjol-Nerub, who stands 18 yards away and was pulled instead. Boss rows and fights in progress are unchanged.

## [0.19.0-alpha] - 2026-12-06

### Added

- Telemetry only: `pickup_hold` / `pickup_hold_end` events for refused pickups, and `member_died` with the member's last health, the units that held it and the healers' casts.
- The session's player can ask the party to wait in party chat: `oom`, `mana` or `drinking` hold the walk and the next pull until their mana is back at 80% and they are not drinking (90 seconds of waiting at most, a running fight not counted), `ready` ends the wait; only that player's exact words are heard, never a bot's or another player's, a bot healer the party waits for says in party chat that it is drinking (once per wait, at most once a minute), the simulated player of a validation party plays it, `player_chat` events record it, and `AiPlayerbot.DungeonLead.PartyChat` (default 1) switches it off.
- A route boss that the instance's completed-encounter mask credits as done, with nothing of it alive, is remembered as killed, so a boss that died before the session is no longer walked to and waited for (`boss_state` and related events; a living boss is never skipped; route update `0009_boss_encounter_notes.sql`; `AiPlayerbot.DungeonLead.BossStateFromInstance`, default 1, switches it off).
- A session keeps mod-playerbots' `avoid aoe` combat strategy on for every party bot, so a bot that stands in a harmful ground effect (a persistent area aura, a damaging trap or trigger) steps out of it also in a party without a real player, which mod-playerbots leaves without it; `AiPlayerbot.DungeonLead.AvoidAoe` (default 1) switches it off, `Playerbots.AutoAvoidAoe = 0` is respected, the registration probe checks it, and the snapshot restore takes it off again when the bot did not have it.

### Changed

- The tank's pickup radius (`AiPlayerbot.DungeonLead.PickupRadius`) now defaults to 200 yards (was 40), so the tank follows a mob that beats a party member much farther from where the fight began; the range is now 10-250 (was 10-80). Lower the value to keep the tank nearer that spot.

### Fixed

- Loading the route SQL (the base file and every numbered update or rollback) no longer leaves the route table empty when it fails: the new rows are staged first and swapped in inside one transaction, only when all of them were staged, so an error such as a value too long for its column keeps the previous routes; `tools/check_route_sql.py` refuses a route SQL file without this form.
- A talk step whose NPC was seen and then is gone (Zul'Farrak's crew despawns 156 seconds after the pyramid's last wave) is looked for where the NPC was last seen instead of being walked to the step's spot first - the top of the pyramid, a hundred yards away - so the minute of waiting starts at once and the step fails sooner.
- The walk is no longer held, and a regroup recovery no longer started, for a bot that stands within half the soft range of the leader (20 yards) because the way along the navmesh to it is long or not found, or because a fight is running: such a bot is at the leader's side (a pillar between them, or standing on the leader), and the hold clock starts with the wait after the fight instead of during it.
- A pack the route may leave alone (an optional fight) that has wiped the party twice is no longer tried a third time: after the second wipe the party resumes the route without it (`objective_skipped` with `why=wiped`, the master is told as for any skipped objective), instead of wiping on the same camp again and running into the wipe limit (Razorfen Kraul's Earthcaller Halmgar camp ended a run this way). A first wipe changes nothing, and bosses and trash the route needs are never skipped by it.
- A fight held by an enemy that cannot reach its target but is hit now and then and healed back to full is now ended after the usual 45 seconds: only a new lowest health counts as damage for such a unit, so a hit that is healed away no longer starts its clock over for ever (Shadowfang Keep's Whitescalp after Rethilgore held a run for ten minutes this way).
- The leader no longer opens fights of its own at a talk NPC or across the map: while a talk step's NPC stands within 45 yards it pulls nothing by itself (Zul'Farrak's Weegli Blastfuse and Sergeant Bly leave 156 seconds after the last wave, and the leader used to spend that time pulling the area's stragglers one by one), and elsewhere it pulls on its own only what is within `PullRange` of it instead of walking up to a hundred yards to a creature on the far side of a cove (Deadmines, after Mr. Smite); a creature that already attacks the party is engaged wherever it stands, and `pull_gate` records what was held back.

## [0.18.0-alpha] - 2026-12-05

### Added

- `fight_started` records what the party brings into a fight (lowest health, the healer's mana, the lowest mana of the other mana users, time since the last wipe) and `fight_ended` of a fight with a route boss records each boss's health at the end and the lowest it had, so a wipe after a short rest can be told from a lost fight with a rested party; the run replay keeps both.
- `tools/results_table.py` writes the per-dungeon results table of `README.md` and `docs/dungeons.md` from the `summary.json` of a validation campaign (`--check` fails when the files are out of date), and the run replay summary records each campaign's parallelism; `README.md` is rewritten for server owners (with new `docs/install.md`, `docs/playing.md`, `docs/configuration.md` and `docs/testing.md`) and the bug report form accepts reports without log files.

### Changed

- Wailing Caverns: the route ends after Skum instead of walking back across the caverns to the Disciple of Naralex and waiting 45 seconds for an escort no step performs; the escort stays unmodeled, so the route is still reported as a partial model (update `0008_wc_naralex_escort_skip.sql`; restart the worldserver after applying it).
- While the session's player is dead within the leash the party holds where it stands: the leader no longer follows the corpse (which walked it on into the next pack, once up to a boss, while the player lay dead nearby), opens no pull and takes no route step, a fight that is running goes on, and the party says once in party chat why it waits. The hold ends when the player is up or with the 15 minutes of the absence wait, and does not apply to bot-only sessions, but does to a validation party with a simulated player; `player_hold` events record it.
- A dead party bot held for a resurrection is brought back sooner: once the fight is over, the leader tells the party's resurrecter to cast on it (every few seconds until it is back or released; not into a fight, over a cast, to a bot that is walking, out of reach or lacks the mana for the spell, and never for a real player), instead of waiting until the healer gets to it on its own; a `rez_order` event says what was ordered or why not, and `AiPlayerbot.DungeonLead.RezOrder` (default 1) switches it off.

### Fixed

- `stopdungeon` whispered to a bot that has no session no longer writes a stop event and a run row, no longer resets the bot and no longer hands the party lead to its player; nothing but `startdungeon` and the automatic starts creates a session any more (a bot that carried the leader strategy without a session used to get a session entry from its own AI tick, which the guard then ran as a started session).
- A leader bot that logs out ends its session at once (the run closes with `leader_disconnected`, the followers get their strategies back) instead of up to two seconds later; that includes a hand-started session whose player logs out cleanly, because mod-playerbots logs out the bots a player added himself with him. A member bot logging out does not end a session, nor does a player's dropped connection (the 15-minute wait covers it). A bot that comes back from a logout with the leader strategy the bot store kept and no session loses the strategies a session adds within five seconds, and the cleaned set is saved so they do not come back, instead of the bot acting on them.
- `startdungeon` and `stopdungeon` start and stop the session in the world thread (they used to run in the leader's own map update thread, while the session code assumes the world thread); the answer of the bot reaches the player a moment later, and an already running or refused start is still told in the same words; a request for a bot that is mid-teleport waits up to ten seconds for it, then the player is told.
- A recovery no longer ends the run (`recovery_failed`) while the party's only healer, dead, is walking back from a distant graveyard: it waits for the dead healer's run back within that run back's own bounds, as it already did for any other dead bot, and a dead bot that stays dead past all those bounds together is no longer waited for.
- A bot that dies twice alone on its walk back to the party is brought to the leader (`member_teleport` reason `rejoin_deaths`) instead of walked a third time through the same mobs, once neither it nor the party is in a fight; the count runs out 20 minutes after its last such death (so a later walk back within that time is a bring too), a single death changes nothing, a walk that gets through starts the count over, and a real player is never moved.
- A bot walking back after its death and fighting alone farther from the leader than the party's hard range no longer holds the party in combat (for up to 5 minutes from its first such fight): the party waits for it in a recovery instead of standing in the combat state with nothing to fight, and its mana, meals and health do not turn that wait into an aborting resource wait.
- The drowning guard puts a bot on ground that is really dry. The navigation mesh does not know the water inside a building or cave model, so the floor of such a pool passed for dry ground: a bot at the bottom of the pools of the Underbog and the Slave Pens was "rescued" to the spot where it was. Each spot is now checked against the water level of the map, and the shore is found also where no way along the mesh leads up to it.
- A fight held by one enemy the party cannot hurt no longer lasts ten minutes: a unit the core lets no hit through (it cannot reach its target) is left out of the combat rule after 45 seconds and the bots it holds are taken out of its fight, and one that can be hurt but loses no health is first made the target again; a unit the route needs goes through the objective failure policy, and `stuck_enemy` events record what the party and the unit were doing.
- Opening the Deadmines gunpowder chest no longer fails the step when the leader stops at the edge of the chest's reach: the leader is walked to where the world lets a player loot the chest (its interaction box, not a fixed distance that could stop it a yard outside), a refused attempt is tried again after three seconds, from within two and a half yards of the chest, up to three times, and the step is done when a party member already holds an item from the chest; only a chest nobody can take from, or three refused attempts, fail it.
- A talk step whose NPC is gone no longer waits for it for two event waits (20 minutes by default) before the run ends: when the door the talk opens is open (route data: Zul'Farrak's End Door after Weegli Blastfuse, Shadowfang Keep's courtyard door after the prisoners) the step is done at once, whether the NPC is dead or has walked off and despawned with its event; otherwise the leader waits a minute at the NPC's spot and the step fails through the usual retry rounds. Route update 0003 names the openers in the two door rows.
- The stall watch no longer takes what a waiting session writes over and over (the wait report, pack and pull state flips, holds, target plans, crowd control marks, the strategy repair) for progress, so a leader that stands while a pack or pull flaps between two states ends as `session_stalled` after five minutes instead of running on for ever; waits with their own bound (a door, a step's event, a bot's run back, a recovery) are still not cut. A visible consequence: a party that stands in "waiting" for a reason without a bound of its own (the party in combat as a member reports it, a party spread out, a healer out of reach) for five minutes, with no progress and no leader movement, now ends as `session_stalled` instead of waiting for ever.
- Razorfen Kraul: the route now leaves Roogug's plateau through a path anchor at the west corridor, passes the ramp's packs in walk order and a second anchor at the foot of the climb before Aggem Thorncurse, because a single path query from the plateau does not lead along the long detour between them (update `0004_rfk_roogug_aggem_path.sql`; restart the worldserver after applying it).
- Deadmines: the first three groups of the ship's deck are now route stops before Mr. Smite, so a wipe on the deck resumes after the last of them cleared (update `0005_dm_ship_deck_packs.sql`; restart the worldserver after applying it).
- Scarlet Monastery Cathedral: the nave's groups - the two door pairs, the west central group, the north and south lanes and the east end - are now route stops before the hidden room and Mograine (update `0006_sm_cathedral_nave_packs.sql`; restart the worldserver after applying it).
- Wailing Caverns: the notes of the Verdan hub and Verdan rows say that Verdan's platform is not linked to the hub on the navmesh (update `0007_wc_verdan_platform_note.sql`; restart the worldserver after applying it).
- A trash row whose own group is already dead on arrival is now cleared. It no longer sends the leader to pull the nearest living unit of its entry, which could be another group far off the track (Shadowfang Keep's worgs, servitors and moonwalkers, the Deadmines goblins). The group counts as dead when a corpse that spawned at the row, or a remembered kill there, shows it and no unit of the entry that spawned at the row is alive. Then a living unit of the entry counts for the row only if its spawn point or its position is within 30 yards of the row. Spawn points are the static spawn data, so a patrol that has walked off still belongs to its row. `pack_far_unit_ignored` records the group that was left alone. Boss rows and rows with no such evidence are unchanged.
- The tank no longer follows a mob that beats a party member to wherever it goes. It picks it up within `AiPlayerbot.DungeonLead.PickupRadius` (40 yards, never less than the leash) of the spot where the fight began, so a pack on a ship's deck no longer becomes three. A mob beating another member who stands within the leash radius of the tank is also picked up, up to the pickup radius plus the leash radius from the fight's start, so a healer next to the tank is still defended. A mob beating the tank itself is held to the pickup radius like any other. `leash_hold` now says whether the held target was beating a member (`why=pickup`) or not (`why=leash`).
- A mob running for help is no longer chased out of the combat leash radius, by the tank or as the party's first kill target. Ranged members finish it, or it comes back. The tank no longer follows it into the next area and pulls its groups.
- Every fight now gets its own combat anchor, and keeps it. A fight that began after the previous one ended used to keep the previous fight's anchor, which could be far from the leader, and the leash and pickup bounds then held the tank away from its own fight. A boss fight that does not grow out of a fight takes the boss's home as before. Leaving and re-entering combat inside one fight does not move the anchor.
- The target plan no longer sends the party after a mob far from the fight. A mob beating a member is a kill target only where the tank would pick it up: within the pickup radius of the anchor, or with its victim, another member, within the leash radius of the tank (up to the same cap).
- The leader no longer walks on into an enemy while a party bot is cut off from it: within the pull range plus 10 yards of an unengaged hostile creature on its own floor it holds when a bot is beyond the soft range and at least 20 yards higher or lower (or by a navmesh way twice the straight line), and a cut-off bot that is not coming is handed to the regroup recovery after 3 seconds (20 seconds at most, counted from the first hold whatever state the leader is in), which orders all cut-off bots to walk to the leader together over steep ground, each walk ending only when the bot is back on the leader's level and near it - the way up to Wailing Caverns' Verdan, which the followers' own path search does not take, so the tank no longer climbs away from the party and dies before the healer arrives; a bot that merely lags on the leader's level, and a real player, do not hold the walk, and a new `approach_hold` telemetry event records each hold.
- A ghost's walk from an outdoor graveyard to the dungeon's portal is no longer given up after 20 seconds for leading away from the portal (the way to a portal in a ravine or on a plateau first does, and the walks of Razorfen Kraul, Razorfen Downs and Wailing Caverns all ended in the fallback teleport): it counts as under way while it covers new ground and has a larger time limit, and when it fails anyway the ghost is revived beside the leader instead of at the entrance, where it walked the dungeon alone (a living bot found outside the dungeon is brought the same way, and both wait while the party is in a fight or a pull is under way).
- The route ends when its last mandatory step is done also while a member is dead or on its way back, a recovery runs or the party waits for readiness (only the leader's walk ended it, and that runs only in a ready party, so a death after the last boss could keep a run going until its outside time limit): at once when nothing else is left and nobody is dead or on the way back, three minutes after the last step otherwise, and optional steps still to walk are skipped once the party has been held from walking them for ten minutes; a `route_end_early` event records why, and no bot is moved by it.
- A bot brought to the leader is counted per bot and route step (three) and per bot and run (twelve) instead of three times per run, so a bot that fell behind at three earlier steps no longer ends the run at the fourth, and a run that ends by either limit says so with the new failure reason `straggler_limit` (the `recovery_failed` event carries the limit and the counts) instead of `player_missing`.

## [0.17.0-alpha] - 2026-12-03

### Added

- `AiPlayerbot.DungeonLead.QueueAutoStart` (off by default): a dungeon-finder group with a real player and a bot tank is led by the bot tank (session origin `queue`). When the route ends the leader hands the lead back; the bots leave the group a little after the dungeon finder reports the dungeon finished, so a route that ends short of the dungeon's end (a partly modeled dungeon) leaves the party in place and says what is not covered. A group in which a session has run - started by anyone, also one the player stopped - is not started again by the queue start in that dungeon instance; this is remembered per group and instance until the server restarts. The `queue_run_end` and `queue_breakup` telemetry events record how the run ended (route outcome and scope, the dungeon finder's state) and the bots' break-up.
- Test tool `AiPlayerbot.DungeonLead.ValidationQueue`: with a simulated player, a validation party joins the dungeon finder as one group instead of being sent in directly.
- Test tool `AiPlayerbot.DungeonLead.ValidationSimPlayer` (off by default): a validation party member plays a seeded simulated player that the module treats like a real player, and the `sim_player` telemetry event records its actions with the planned and the measured duration of each absence, and any teleport of it. `AiPlayerbot.DungeonLead.ValidationSimAbsenceScale` (default 100 = unchanged) stretches the absences up to 20 times, to exercise a player's absence of many minutes.
- Telemetry for the wait for a player: `player_absence_start` (why the player counts as missing: offline, dead, out of the group, on another map or beyond the leash) and `player_absence_end` (how long the player was away and the cause when it ended, ended by being back for a minute) in the run's v2 events, one pair per absence; `recovery_failed` and `session_stalled` carry the reason, the cause and the milliseconds away as fields (docs/telemetry-schema-v2.md).

### Changed

- Built and tested against AzerothCore `45aabaa60` (mod-playerbots fork, branch `Playerbot`) and mod-playerbots `86d1a19c7`; no source change was needed.

### Fixed

- A validation party is of one faction, the one whose free characters make more whole parties; with many parallel parties the pool used to mix factions, and the other faction's members attacked NPCs the run needs (Shadowfang Keep: the prisoner who opens the courtyard door).
- A session a player started waits up to 15 minutes for its player who is dead, offline or too far (not for one who left the group, online or not; one who only lost the connection is still a member and is waited for), instead of ending after the two recovery windows (two minutes by default, which ran on through the party's own wipe recovery while the player walked back from the graveyard). The 15 minutes count one absence, from the first check that misses the player, through fights, the party's own wipe recovery and bot recoveries in between; only the player being back for a minute (alive, in the group, within the leash, fights included) ends the absence, and the next one is a new wait. Being on another map or beyond the leash is measured from the leader and counts only while the leader is alive, in the world and in the dungeon: while the leader itself is dead, in the graveyard's map or on its way back after a wipe, it neither starts an absence of the player nor counts as the player being back, and an absence already open does not run meanwhile (a player who is dead, offline or out of the group counts regardless). A player online again but outside the group gets the full recovery windows from that moment. The stall watch waits for a player who is away or marked away for the same 15 minutes, not for ever: a session whose leader makes no progress ends as `session_stalled` 5 minutes after that bound.
- A fight that never ends - one surviving enemy the party cannot reach or hurt that keeps the combat flag up - now ends the session as `session_stalled` after 10 minutes without progress, instead of holding it until an outside time limit (or, for a session a player started or one from the dungeon queue, until the player stops it). Progress in a fight is a kill or the enemies' health falling to a new low, so a long fight that only moves health bars is not cut; the leader's movement and the events an enemy that keeps evading, fleeing or reappearing writes over and over (target plans, crowd control marks, joins, member deaths) are not progress. A session waiting for its absent or marked-away player is exempt for the same bounded 15 minutes as in any other state. The `session_stalled` event of a fight lists the party members in combat and the enemies that hold it (entry, name, distance, health, attackable, evading, unreachable, crowd controlled, target). The leader tells its player when a session stops for lack of progress.
- A talk step whose NPC is dead no longer waits for it in silence for two event waits (20 minutes by default) before the run ends. When the NPC is dead (its body is there, or the party killed it) and hostile to the party - a faction-exclusive NPC such as Shadowfang Keep's prisoner of the other faction, killed in passing - the step is skipped on the spot, as for a living one (`talk_not_ours`); when what the talk is for is already done the step is done; when the party's own NPC is dead for good the step fails at once through the objective retry rounds (`talk_target_dead`), and only a respawn due within the wait that is left is waited for. A wait for an NPC that is not known dead writes `talk_target_missing` when it starts.

## [0.16.1-alpha] - 2026-11-16

### Added

- `AiPlayerbot.DungeonLead.RunBackOnFoot` (default 1) switches the run back on foot off without a rebuild (a server restart applies it): with 0, a dead bot released outside the dungeon is put back at the entrance and a straggler is brought to the leader, as before 0.16.0-alpha; every such teleport still writes a `member_teleport` event (reason `teleport_return` or `escalation`).

## [0.16.0-alpha] - 2026-11-14

### Added

- Dead party bots come back like players: a party member who can resurrect brings a dead bot back where it fell (its release is held during the fight and for up to a minute after); otherwise the bot releases, walks as a ghost from the graveyard to the dungeon's portal, steps in and walks to the party, which waits. A bot falling behind gets a walk order to the leader, who waits for it, instead of the leader walking back. The walk searches its way on the navmesh including steep ground (a ghost also over lava), which the bots' own path search leaves out. A teleport is only the fallback when such a walk fails within its bound (no progress for 20 seconds - reason `no_path` when no way was found, `stuck` otherwise - or its time limit); every teleport of a party bot writes a `member_teleport` event with its reason, and a real player is never moved. A `run_back` telemetry event records each phase.
- When the navmesh ends on a ledge above the objective, the leader jumps down to the floor below instead of being moved back (only drops the party survives: onto ground below fall-damage height when a real player is in the party, into deep water, or further for a party of bots only, which takes no fall damage), and bot members on the ledge follow; a `drop` telemetry event records each jump and each refused one.
- A session whose leader makes no progress and writes no event for five minutes ends with the reason `session_stalled` and a snapshot of its state, instead of running until an outside time limit. A session that waits for its real player (dead, offline, out of the group, too far or on another map, or marked away) is never ended this way, however long the player is gone.
- A `walk_blocked` telemetry event reports a travelling leader that stands while its combat flag has no enemy behind it, with the creatures that hold the flag.
- A `cc_outcome` telemetry event records how each crowd control mark ended: the control effect and its caster, or why the party's crowd control casters did not cast.
- `AiPlayerbot.DungeonLead.ValidationRepeat` runs a validation campaign's dungeon list several times (0 = until stopped): when the queue runs empty the list is queued again, so slots that finish a run keep starting new ones instead of waiting for the campaign's longest runs.
- Run replay: run metrics for dead-target waits, teleports, crowd control, wipe-to-resume time, where the time went and backtracking, new health warnings, and `summary` / `compare-campaigns` commands that say whether a campaign is better, worse or the same as another.
- Run replay: member teleports per run (with the reason of each fallback teleport) and the run back of dead and straggling party bots (resurrected in place, walked to the portal, rejoined walking, fallbacks) in the run metrics and the campaign summary.

### Changed

- `AiPlayerbot.DungeonLead.ValidationParallel` accepts up to 50 parallel validation parties (was 10). The test bot pool needs 2 warriors, 1 priest, 1 mage and 1 rogue per party.
- A leader stuck on a route step is teleported back to its last good spot only when it stands away from the navmesh or with no floor under it; a leader on the navmesh whose objective is out of reach fails the objective at once, and the route's failure rules decide what follows (an optional waypoint is skipped).
- Wailing Caverns: a waypoint on the lower level leads from the Pythas approach towards Lord Pythas, where the direct path along the upper ledge leaves the navmesh (route updates 0001 and 0002).
- CI compiles only when sources, config, CMake files or the workflow change.

### Fixed

- A bot that mod-playerbots made the leader's master no longer stops the run with "waiting for you, master too far"; sessions nobody asked for (validation, canary) have no master to wait for.
- Crowd control marks are checked every session pass: a landed crowd control is seen, and the moon is no longer taken off while a party member is casting crowd control at the target.
- A leader walking where the map height lookup finds no ground (some tunnels) is no longer taken for stuck inside the rock and teleported back during a regroup.
- A route target that died away from its spot in an earlier fight (it ran for help, or joined a fight as an add) no longer keeps the leader waiting at the empty spot.
- An optional named mob that is not alive in the instance (a rare that did not spawn, or one that already died elsewhere) is passed at once instead of the leader walking to its spot and waiting there. It has its own outcome (`objective_absent`): not a failed objective, no failure round and not one of the route's skipped stops; the run replay shows it as passed.
- A boss with several possible spawn points (Lady Anacondra in Wailing Caverns) is looked for at the point where it is alive in the instance, or at each point in turn, instead of failing the run at the one point the route names.
- When the navmesh has no path onward, the leader no longer walks back to the route stop it just came from (it looped there, e.g. at Roogug in Razorfen Kraul); it searches forward instead.
- A leader held in combat by a creature far away (for example a boss behind a closed door) no longer stands still on its route: the walk, doors, pulls and event help follow the same combat rule as the session's decisions.
- A party member that a boss keeps on its threat list from the far end of the instance (after a wipe, the boss neither comes nor leaves combat) no longer keeps the party waiting "in combat": an attacker or target more than 60 yards away does not count as a fight, so after 20 seconds the party walks on and marks the next pack.
- A closed door near the end of the leader's walk is now seen before the leader walks through it, not only a door near the leader (the server does not stop bots at closed doors). After a wipe in Scarlet Monastery Cathedral the party could walk through the closed Secret Door into a room it could not open from inside.
- A run whose leader bot leaves the world (logs out, or stays out of the world) now ends with a `leader_disconnected` terminal event and the failure reason `leader_disconnected`, so its replay shows a run ended by the disconnect (unhealthy: `leader_disconnected`) instead of a cut record.
- Validation campaigns with more than 20 parallel parties no longer run out of test bots while most of the bot pool is idle.

## [0.15.0-alpha] - 2026-11-10

### Added

- A registration probe logs a few minutes after start whether the module's strategy, action and overrides work for every class.
- New runs record their run context (module, AzerothCore and mod-playerbots commits, route, config and mmap digests) in the telemetry.
- `AiPlayerbot.DungeonLead.ValidationAutostart` starts a validation campaign automatically after a server start.
- Position samples list the followers that lag far behind the leader.
- Telemetry events carry structured payloads for objectives, checkpoints, wipes, recoveries and interactions.
- The campaign heartbeat reports how long the session guard passes take.
- `tools/check_route_sql.py` checks that the route CSV and the SQL table agree.
- `tools/route_insert.py` writes a numbered route update together with its rollback.
- CI runs the kernel tests, the replay tests and the route validation on every change.

### Changed

- Builds against mod-playerbots after its config member rename (tested with AzerothCore `e7e2e288e` and mod-playerbots `405f8119`).
- Trash is pulled from range and the tank holds the fight at the spot it pulled from.
- A route that does not model the whole dungeon says so when it completes.
- A dungeon counts as Verified only after two full-route runs on the same run context.
- The route table ships as one complete SQL file; updates follow a numbered file-plus-rollback convention.
- Route notes are short neutral descriptions.

### Fixed

- A new pull waits for a healer that can actually reach and see the tank.
- The moon goes only to a mob that a bot in the party can crowd-control, and a kept moon is no longer dropped while the caster is busy.
- The route walk follows the path it checked instead of a straight line, also for short hops.
- A route step can no longer be walked forever without progress.
- A pull waiting for the party or for a patrol holds the tank in place instead of walking it into the pack.
- A mob that flees for help is stopped before it brings the next pack.
- Each strategy a session owns is repaired on its own, and never one the bot's class does not have.
- A queued leadership change can no longer outlive the request that made it.
- `startdungeon pause` stops the leader where it is.
- A finished run is not reopened by `startdungeon reset`.
- A key held only by a real player is asked for instead of being used through that player's character.
- `SkipOptional=1` skips optional trash only, never required trash, doors or events.
- A required door that is missing from its spot no longer counts as passed unless the instance saved it open.
- Use and talk steps count as done only once their effect is seen in the world.
- A boss killed during another step's fight is remembered, and clearing one trash pack no longer skips other packs of the same creature.
- Waits for eating, drinking or healing no longer run through a fight and abort the run afterwards.
- Recovery for a missing, dead or far-away real player and for endless waits is bounded in manual runs.
- Offline group members and an offline master stay visible to the readiness checks.
- A door is opened with the lever closest to it.
- After a wipe on a long route the party walks back along the path anchors and resumes after the last safe checkpoint.
- A session whose leader stays out of the world, loses its group or disconnects is closed out and its followers restored.
- Every run writes exactly one terminal result, also when the leadership handback is still pending.
- Telemetry lines that never reach their file are counted and reported.
- Bots outside a Dungeon Lead session keep mod-playerbots' normal "unknown dungeon" behaviour.

### Removed

- Internal planning and history documents; the design is summarised in `docs/architecture.md` and live results in `docs/dungeons.md`.

## [0.14.0-alpha] - 2026-10-06

Summary of 0.1.0 (2026-09-12) to 0.14.0-alpha.

### Added

- `startdungeon` / `stopdungeon` with `pause`, `continue`, `reset`, `status`, `test` and `debug`, and hand-authored routes for every 5-man dungeon of Classic, TBC and WotLK.
- A leader state machine with readiness checks, pull lifecycle, target plan, combat leash, bounded recovery, wipe checkpoints and boss anchors.
- Door, lever, key, `use` and `talk` handling for the dungeon events a route needs.
- Exact restore of every member's formation and strategies when a run stops.
- AutoBot Canary (off by default), deterministic test bots and `.dungeonlead validate` for unattended validation campaigns.
- Always-on telemetry (`DungeonLeadSessions.csv`, `DungeonLeadRuns.csv`, schema v2 events) and `tools/run_replay` for timelines, maps and verdicts.

### Changed

- Converted from a patch against mod-playerbots to a standalone AzerothCore module (0.10.0).
- Chat commands renamed from `startdung` / `stopdung` to `startdungeon` / `stopdungeon` (0.5.1).

### Fixed

- Crowd-control marks that never landed are released, also during combat.
- Leadership changes are confirmed in the game state instead of assumed.
- Bots of a running session can no longer be teleported out of the dungeon by other systems.
