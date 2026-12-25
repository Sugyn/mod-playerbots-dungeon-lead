# Dungeon Lead for mod-playerbots

## What it is

Dungeon Lead is a module for [AzerothCore](https://github.com/azerothcore/azerothcore-wotlk) (a free
server for World of Warcraft 3.3.5a) and for
[mod-playerbots](https://github.com/mod-playerbots/mod-playerbots) (a module that adds computer
players, called bots). With it, a bot tank leads a five-player dungeon by itself. It walks from boss
to boss along a route (a list of stops for each dungeon). It pulls one group of enemies at a time. It
waits for the healer and for you. You do not have to give any orders.

**What you see in the game:**

- The tank bot runs ahead and pulls enemies one group at a time.
- Enemies get raid markers (small symbols above their heads): skull on the main target, cross on
  the second, square on the third. Other symbols, such as the moon, mark an enemy that a bot puts out
  of the fight for a while (put to sleep, turned into a sheep and so on). That is called crowd control.
- The party stops and waits when you fall behind, when the healer or a damage dealer needs mana, or
  when someone is dead.
- The bots tell you what they do in party chat, with messages that start with "Dungeon lead:".

The module decides where the party goes, what it attacks, who puts which enemy out of the fight and who
interrupts which enemy cast. How each bot fights and heals is still done by mod-playerbots. By default,
dead bots come back the way players do: a party member resurrects them, or they walk from the graveyard
back to the party (a teleport is only the fallback). An owner can switch this off with
`AiPlayerbot.DungeonLead.RunBackOnFoot` ([docs/configuration.md](docs/configuration.md)).

The module is in **alpha**: behaviour, chat commands and settings can still change between releases.
The module has been played with a real player in the party in a game client, in several dungeons, with
runs that were started by hand. A start from the dungeon finder with a real player in a game client has
not been tried yet (see [Known limits](#known-limits)).

## Quick start

You need these four things first. Dungeon Lead does not install them.

1. **AzerothCore, Playerbot branch:** the
   [mod-playerbots fork of AzerothCore](https://github.com/mod-playerbots/azerothcore-wotlk), branch
   `Playerbot`. The normal AzerothCore does not work. Minimum revision: see [Requirements](#requirements).
2. **mod-playerbots, working:** you can already add bots to your party and they follow you. Its
   [Installation Guide](https://github.com/mod-playerbots/mod-playerbots/wiki/Installation-Guide)
   covers Linux, Windows and Docker.
3. **mmaps:** "movement maps", files that tell the server where a character can walk; without them bots
   cannot find their way. AzerothCore's `mmaps_generator` tool makes them for all maps (build it with
   `-DTOOLS_BUILD=all`); the AzerothCore [Installation Guide](https://www.azerothcore.org/wiki/installation)
   explains it, in its part about client data. They go into the folder `mmaps` in your data folder
   (`DataDir` in `worldserver.conf`; [where](docs/install.md#words-and-places)).
4. **The database `acore_playerbots`:** the extra database of mod-playerbots, which creates it when the
   worldserver starts. The module keeps its list of dungeon routes in a table inside it.

### Requirements

| Component | Minimum and tested revision | Also builds with |
|---|---|---|
| AzerothCore ([mod-playerbots fork](https://github.com/mod-playerbots/azerothcore-wotlk), branch `Playerbot`) | `03fe795879c9` | `020e207d73eb` |
| mod-playerbots | `b239315262c4` | `43b4ac648533` |

Older revisions do not build. The module reads spell cooldowns through the core's spell history, and
older cores do not have it. The module also builds with the revisions in the last column, but the
test runs were made on the tested revisions only. Revisions newer than the last column are untested
and may stop the module from building.

To read your own revisions: the worldserver prints `AzerothCore rev. <revision>` at start (`server info`
in the [console](#where-to-type-commands) shows it again). For mod-playerbots run
`git -C modules/mod-playerbots log -1 --format=%h`. A ZIP download has no revision to read.

To go to the tested revisions, run these in your AzerothCore folder, then [build again](#install)
(step 2). This needs git checkouts, not ZIP downloads.

```
git checkout 03fe795879c9b076116d7fcbc19499dfc871a48c
git -C modules/mod-playerbots checkout b239315262c40ddb968ed6f14878aded345e908a
```

### The shortest way to a first run

Starting by hand, with a whisper to the tank bot, is the way that has been played with a real player in
a game client. The start from the dungeon finder has not been tried that way yet. **Start with the hand
start.** The shortest way to the first run, in order: [install the module](#install) (steps 1 to 5),
[check the log](#how-to-check-that-the-module-is-loaded) for the three lines that show it is loaded,
then [make a first party](#your-first-party) and [start by hand](#start-by-hand).

## How you play with it

### Your first party

A good first party is you plus four bots: a tank, a healer and two damage dealers. Add each with the
mod-playerbots chat command `.playerbots bot addclass CLASS`, typed in the game chat, for example
`.playerbots bot addclass warrior`, then `priest`, `mage` and `rogue` (`CLASS` can also be `paladin`,
`hunter`, `shaman`, `warlock`, `druid` or `dk`). The bots join your party. (A "no permission" answer
means `Playerbots.AddClassCommand` is `0` in `playerbots.conf`; `.playerbots bot add NAME` logs in one
of your own characters instead.) More: [Playerbot Commands](https://github.com/mod-playerbots/mod-playerbots/wiki/Playerbot-Commands).

The tank should be a tank class in a tank spec: a Protection warrior or paladin, a Blood death knight
or a bear druid. Whisper a bot `talents` to see its spec, `talents spec list` for the spec names and
`talents spec prot pve` to give a warrior or paladin the Protection spec.

The test for the role is the bot's answer to `startdungeon` (below). A bot that is not a tank says
"I'm not a tank, but fine - leading anyway" and starts the run anyway. Whisper it `stopdungeon` before
you try another bot ([details](docs/playing.md#which-bot-is-the-tank)). A party without a healer still
works.

A good first dungeon is Ragefire Chasm (Horde) or Deadmines (Alliance): both have the level "Verified"
in [docs/dungeons.md](docs/dungeons.md). The dungeon finder lists them for levels 15 to 21 and 15 to
25. The test parties were of that level, so check your bots' levels in the party frame.

Walk in with the party and wait until all bots are inside. A GM account (an account with game master
rights, [how to make one](docs/install.md#gm-account)) can raise levels and teleport
(`.tele RagefireChasm`, `.tele TheDeadmines`); see
[docs/playing.md](docs/playing.md#getting-the-party-to-the-right-level).

### Start by hand

1. Be in a five-player dungeon with the bots in your party. You must be the party leader.
2. Send the tank bot a private message (a whisper): type `/w TankName startdungeon` in the game chat.
   `TankName` is the bot's name exactly as the party frame shows it. The bot you whisper leads the run,
   so choose the tank.
3. The bot answers "Dungeon lead: ON - taking the lead, the others will follow me" and starts the route.

All commands are whispered to the bot that leads:

| Command | Effect |
|---|---|
| `startdungeon` | the bot takes the group lead, the others follow it, it marks itself with a star and starts the route |
| `startdungeon pause` / `continue` | the bot holds in place / walks on again |
| `startdungeon reset` | the route starts again from the first stop (not possible once the run has ended) |
| `startdungeon status` | the bot tells you the route, the step and how the run is going (and the number of the run, "run #..."); changes nothing |
| `startdungeon debug` | turns detailed notes on or off ([Debugging](#debugging-and-reporting-a-bug)) |
| `stopdungeon` | the run ends and everyone gets their old leader, formation and behaviour back |

Only the party leader can start a run (or the bot itself, if it already leads the party). A run can
only start inside a five-player dungeon. If you leave the dungeon, the run stops.

### Start from the dungeon finder

The dungeon finder is the game's tool for joining a group for a dungeon. This start is **off by
default**, because it has **not been tried yet with a real player in a game client**. To use it, set
`AiPlayerbot.DungeonLead.QueueAutoStart` to `1` and restart ([Configuration](#configuration)).

Join the dungeon finder as a player. mod-playerbots fills the group with bots. When the bot tank is in
the dungeon with you, it takes the lead and starts the route by itself. If a real player is the tank,
that player leads instead. At the end the lead goes back to you. The bots leave once the dungeon finder
reports the dungeon finished ([details](docs/playing.md#starting-from-the-dungeon-finder)).

With `QueueAutoStart` at `0` (the default) you start by hand.

If you queue alone, mod-playerbots' own settings decide whether you get bots. This module can fill the
other four seats itself: see `QueueFill` in [docs/configuration.md](docs/configuration.md). It is off by
default.

### What you see during a run

The tank puts a star on itself. It puts a skull, a cross and a square on enemies, in the order the party
kills them. Other symbols mark an enemy that a bot holds with crowd control.

The party waits when you fall behind, when the healer or a damage dealer needs mana, or when someone is
dead. A wipe is counted when the leading tank dies. Dead bots come back and the run goes on from the
last group that was cleared. If you died, you run back yourself and the party waits.

Out of mana? Type `oom` in party chat and the party holds until you are ready or type `ready`
([details](docs/playing.md#asking-the-party-to-wait)). By default the run is given up when the wipes
pass three (at the fourth). The tank says how it ends, in party chat:

- "Dungeon lead: route complete": it reached the end of the route.
- "Dungeon lead: route PARTIAL (... stop(s) skipped ...)": it reached the end, but a required stop was
  skipped.
- "Dungeon lead: can't get past ... - stopping here": a boss or a required stop did not work out.
- "Dungeon lead: no progress for a while, stopping - the lead is yours": no progress for too long.

When a run stops without reaching the end of the route, the tank gives the lead back and the bots
stay in the group. After a hand-started run reaches the end, the tank keeps the lead until you whisper
`stopdungeon`. All end messages: [docs/playing.md](docs/playing.md#how-a-run-ends). To stop a run
yourself, whisper `stopdungeon` to the tank, or leave the dungeon.

## What the bots do for you

- **Walk the route**, boss by boss. Stops that the way on depends on (bosses, doors, events) are never
  skipped quietly. Optional extra groups of enemies are skipped when they do not work out, and the tank
  says so.
- **Pull one group at a time**, from a safe spot or from a distance where possible. The others wait
  until the enemies have reached the tank. Before a pull the tank counts what would join the fight, and
  waits for a patrol or steps back.
- **Plan crowd control.** Before a bigger pull the tank picks which bot puts which enemy out of the
  fight (sheep, shackle, sleep, banish and others) and marks it. The others leave marked enemies alone.
  A spell can still fail, so not every try lands.
- **Kill in order:** skull first, then cross, then square.
- **Interrupt** dangerous enemy casts, such as heals, by naming one bot for each cast.
- **Protect the healer.** The tank taunts an enemy that attacks the healer.
- **Keep fights tidy.** Pets do not start fights. Enemies that run for help are finished before they
  reach it. Bots do not make enemies run in fear.
- **Wait:** for you, for the healer's and the damage dealers' mana, and for the dead. In heroic
  dungeons the party also rests after a fight until it is healed. A run with you in it starts with a
  short pause so the bots can buff. After a wipe, dead bots are resurrected or walk back and the run
  goes on.
- **Step out of some boss attacks**, for example Ingvar's Smash in Utgarde Keep.
- **Keep bots from drowning.** The party does not swim after you when you go into the water.
- **Open doors and run events:** by hand, with a key that a bot carries, or with a lever. Some keys only
  a real player can use; the tank tells you then.

## Install and upgrade

### Install

Run every command in your AzerothCore folder (the one that contains `modules`), unless it says
otherwise. Where the config, log and data folders are on your setup:
[docs/install.md](docs/install.md#words-and-places).

**1. Get the module.** You need git (on Windows, [git for Windows](https://git-scm.com/download/win);
the terminal is Command Prompt, PowerShell or Git Bash):

```
git clone https://github.com/Sugyn/mod-playerbots-dungeon-lead.git modules/mod-dungeon-lead
```

The folder inside `modules` must be named `mod-dungeon-lead`. No git? Download the ZIP and rename the
unpacked folder ([how](docs/install.md#download-as-a-zip-file)).

**2. Stop the worldserver and build the server again.** Stop it the way you normally do (Docker:
`docker compose stop ac-worldserver`; otherwise your service manager or `server shutdown 10` in the
console). CMake, the program that prepares the build, finds new modules only when it runs, so run it
again.

- **Docker owners:** only `docker compose up -d --build`. `docker ps` shows the container names (the
  standard ones are `ac-database` and `ac-worldserver`).
- **Linux:** in your build folder (it may have another name than `build`), `cmake ..` reuses the
  options stored in its `CMakeCache.txt`; check that `CMAKE_INSTALL_PREFIX` there is the folder your
  worldserver runs from. Example, with options of AzerothCore's own build files:
  ```
  cd build
  cmake .. -DCMAKE_INSTALL_PREFIX=../env/dist -DSCRIPTS=static -DMODULES=static
  make -j4 install
  cd ..
  ```
  With the `acore.sh` dashboard, `./acore.sh compiler build` does it.
- **Windows:** in the CMake program use the same source and build folders as the first time, press
  Configure and Generate, then build the `INSTALL` project in Visual Studio.

**3. Load the route table.** The route table is the list of dungeons with their bosses and positions.
It goes into the table `playerbots_dungeon_route` of the database `acore_playerbots`. The file creates
the table if it is missing, empties it and fills it again; it touches nothing else.

- **Docker.** The database container is `ac-database`. `password` below is only the default: replace it
  with the value of `DOCKER_DB_ROOT_PASSWORD` in the file `.env` next to `docker-compose.yml`.
  Linux or macOS terminal:
  ```
  docker exec -i ac-database mysql -uroot -ppassword acore_playerbots < modules/mod-dungeon-lead/sql/playerbots_dungeon_route.sql
  ```
  Windows Command Prompt (not PowerShell):
  ```
  docker exec -i ac-database mysql -uroot -ppassword acore_playerbots < modules\mod-dungeon-lead\sql\playerbots_dungeon_route.sql
  ```
- **Linux:**
  ```
  mysql -u USER -p acore_playerbots < modules/mod-dungeon-lead/sql/playerbots_dungeon_route.sql
  ```
- **Windows,** Command Prompt (not PowerShell):
  ```
  mysql -u USER -p acore_playerbots < modules\mod-dungeon-lead\sql\playerbots_dungeon_route.sql
  ```
  If `mysql` is not found, use its full path, for example
  `"C:\Program Files\MySQL\MySQL Server 8.4\bin\mysql.exe"`. The "MySQL Command Line Client" is an
  interactive prompt where `<` does not work; type `USE acore_playerbots;` and then
  `source C:/path/to/modules/mod-dungeon-lead/sql/playerbots_dungeon_route.sql;` (full path, slashes
  `/`). Or open the `.sql` file in a graphical database tool, choose `acore_playerbots`, run it.

Linux and Windows: `USER` and the password are those of your database, in the line
`PlayerbotsDatabaseInfo` of `playerbots.conf`: `"host;port;user;password;database"`. For a database on
another computer add `-h HOST -P PORT`. A wrong login ends with `Access denied`. `mysql` must be
installed ([more](docs/install.md#database-login)).

**4. Load the threat table (recommended).** The threat table says, for each creature of the route
dungeons, what it casts, what crowd control works on it and which casts must be interrupted. The module
uses it by default (`AiPlayerbot.DungeonLead.ThreatTable`); without it the module falls back to its own
simpler rules. Load it the same way as the route table, with the file `playerbots_dungeon_threat.sql`
in place of `playerbots_dungeon_route.sql`. For example, on Linux:

```
mysql -u USER -p acore_playerbots < modules/mod-dungeon-lead/sql/playerbots_dungeon_threat.sql
```

For Docker and Windows, take the commands of step 3 and change the file name. The file creates its two
tables again each time, so it is safe to load it again.
More: [docs/threat-table.md](docs/threat-table.md).

**5. Start the worldserver again.** The tables are read at start. Docker:
`docker restart ac-worldserver`. Then [check the log](#how-to-check-that-the-module-is-loaded).

### Upgrade

1. Note the top dated entry of `CHANGELOG.md` in the module's folder before you change anything: it is
   your old version. Stop the worldserver (install step 2) and back up the database with
   `mysqldump -u USER -p acore_playerbots > acore_playerbots-backup.sql`. Docker and Windows forms:
   [docs/install.md](docs/install.md#docker-azerothcores-own-docker-setup) (step 7) and
   [here](docs/install.md#upgrade).
2. Update the module: `git -C modules/mod-dungeon-lead pull`, or delete the folder and unpack the new
   ZIP in its place.
3. Read the entries of [CHANGELOG.md](CHANGELOG.md) newer than your old version. Settings and commands
   can change in alpha; new settings are listed there. Version 0.21.0-alpha needs a newer AzerothCore
   and mod-playerbots than earlier versions: check [Requirements](#requirements) first.
4. Build again (install step 2). Load the route table again (step 3) and the threat table again
   (step 4): the files always hold the complete tables, so this is the safe upgrade. The columns of the
   threat table changed in 0.21.0-alpha. With an old table the module writes an error to the log and
   runs without it. Then start the worldserver (Docker: `docker restart ac-worldserver`).

## Configuration

You do not have to configure anything. These settings are the ones owners change most. This module
keeps the prefix `AiPlayerbot.DungeonLead.` on purpose, in the file as well: type it exactly.

- `AiPlayerbot.DungeonLead.QueueAutoStart` (default `0`, `0` or `1`): `1` lets a dungeon-finder group
  with a real player start the module's run on its own. `0` turns this off; you can still start by hand.
- `AiPlayerbot.DungeonLead.QueueFill` (default `0`, `0` or `1`): `1` turns on the solo fill (see below).
  It needs `QueueAutoStart` = `1` and the account in `QueueFillAccounts`.
- `AiPlayerbot.DungeonLead.Leash` (default `60`, 10 to 300): yards you may fall behind before the party
  waits.
- `AiPlayerbot.DungeonLead.HealerManaPct` (default `85`, 0 to 100): below this healer mana percentage,
  the party waits.
- `AiPlayerbot.DungeonLead.DpsManaPct` (default `50`, 0 to 100): the same for a damage dealer that uses
  mana; the bot is told to drink. `0` turns this wait off.
- `AiPlayerbot.DungeonLead.PlayerHealerManaPct` (default `50`, 0 to 100): the same as the healer line
  for a healer who is a real player; the party waits while he is below it or sits with a drink.
- `AiPlayerbot.DungeonLead.StartBuffSeconds` (default `20`, 0 to 120): seconds of waiting at the start
  of a run with a real player, so the bots can buff. `0` = no pause.
- `AiPlayerbot.DungeonLead.HeroicRestSeconds` (default `20`, 0 to 120): the longest rest after a fight
  in a heroic dungeon while someone is hurt. `0` = no rest.
- `AiPlayerbot.DungeonLead.SkipOptional` (default `0`, `0` or `1`): `1` skips optional groups of enemies
  (never bosses, required groups, doors or events), so runs are shorter.
- `AiPlayerbot.DungeonLead.MaxWipesPerRun` (default `3`, 0 to 20): the run is given up when its wipes
  exceed this; `0` means no limit.
- `AiPlayerbot.DungeonLead.DebugDefault` (default `0`, `0` or `1`): `1` writes the detailed notes for
  bug reports from the start of every run.

**Solo fill (`QueueFill`).** If you queue alone for a dungeon that has a route, you can get the other
four seats from bots. Turn on `QueueFill`, put your account id in `QueueFillAccounts` (for example
`101`), set `QueueAutoStart` to `1` and restart. The bots are the characters of mod-playerbots'
AddClass accounts (the accounts that have `account_type` 2 in the table `playerbots_account_type`). They
join the dungeon finder with the roles you lack. While your queue waits, the fill keeps random bots out
of the finder for that dungeon. It is off by default.

**How to set them.** Use a file named `mod-dungeon-lead.conf` in the folder `modules` inside the
config folder ([where](docs/install.md#words-and-places)). The build puts an example,
`mod-dungeon-lead.conf.dist`, there; copy it to that name, or copy
`modules/mod-dungeon-lead/conf/mod-dungeon-lead.conf.dist` (on Windows, first switch on "File name
extensions" in the Explorer View menu). Then **edit the existing lines**: every setting is in the file
already, with its default. Search for the line that starts with the setting name (not one that starts
with `#`) and change its value, for example `AiPlayerbot.DungeonLead.QueueAutoStart = 1`. Do not add a
second header or a second line for a setting. Restart the worldserver; its start-up log then lists
`mod-dungeon-lead.conf` under "Using modules configuration:". A value outside its range is written to
`Playerbots.log` and replaced by an allowed value. A setting that is a switch (`0` or `1`) is read as
on or off.

Docker, if the file is not read: look in `env/dist/etc/modules` on the host, copy the `.dist` file
there if it is missing and restart `ac-worldserver`; or use the environment variable
`AC_AI_PLAYERBOT_DUNGEON_LEAD_QUEUE_AUTO_START=1` ([how](docs/install.md#docker-azerothcores-own-docker-setup)).
All settings for server owners: [docs/configuration.md](docs/configuration.md). Settings for test
servers: [docs/testing.md](docs/testing.md).

## Troubleshooting

### Where to type commands

The worldserver console is the window the worldserver runs in. With the standard Docker setup, use
`docker compose attach ac-worldserver` and leave it with Ctrl-P then Ctrl-Q (not Ctrl-C, which can
stop the server). Type commands without a dot, for example `server info`. Where there is no console
(for example a server started as a service), a GM account (an account with game master rights,
[how to make one](docs/install.md#gm-account)) types them in the game with a dot: `.server info`.

### How to check that the module is loaded

As soon as the server is running, three lines show up in the worldserver console and in
`Playerbots.log` in the log folder ([where](docs/install.md#words-and-places)). To search for them, in
the log folder, on Linux: `grep -E "DungeonLead|dungeon route steps" Playerbots.log`; on Windows, in
Command Prompt: `findstr /C:"DungeonLead" /C:"dungeon route steps" Playerbots.log`. If
`Playerbots.log` is not there, search all files of the folder: `grep -r DungeonLead .`, or
`findstr /S /C:"DungeonLead" *.log`. With the standard Docker setup the log folder is `env/dist/logs` on
the host, next to `docker-compose.yml`; `docker logs ac-worldserver` shows the lines too. The lines:

```
[DungeonLead] module loaded, world tick reached - registering...
Loaded <number> dungeon route steps for <number> LFD entries (...)
[DungeonLead] registered into base + 10 per-class contexts, 'dungeon lead commands' added to default non-combat strategies
```

The first number is the number of route stops the module knows, the second the number of dungeons
(dungeon-finder entries); neither may be zero. You do not need to understand the rest of the lines.
About three minutes later a line `[DungeonLead] registration probe: ... class(es) ok, ... failed`
follows.

### The bots do not move, or run into walls

They cannot find a path without mmaps. In the console type `server debug`. Look for the lines
`MMAPs status: Enabled` and `mmaps directory located in <folder>`, and open that folder. For each map
it holds a file `NNN.mmap` and many files `NNNXXYY.mmtile`, where `NNN` is the map number. Ragefire
Chasm is map 389, so you should see files whose names start with `389`. With Docker, look into the
folder in the container: `docker exec ac-worldserver ls /azerothcore/env/dist/data/mmaps`. If the
folder is missing or empty: make the mmaps with the map tools (Quick start); with Docker, check that
the `ac-client-data-init` container ran (`docker ps -a`), and otherwise ask AzerothCore's
[Docker guide](https://www.azerothcore.org/wiki/install-with-docker).

### The module does nothing at all

- The line `module loaded` is missing: the module is not in the build. Check the folder name
  `modules/mod-dungeon-lead`, then build and install again.
- `Loaded 0 dungeon route steps`: the route table is empty or in the wrong database. Load
  `sql/playerbots_dungeon_route.sql` into `acore_playerbots` and restart.
- A setting has no effect: the config file is not in the folder `modules` of the config folder, the name
  misses the prefix, the setting appears twice (the second is ignored, "Duplicate key name"), or the
  worldserver was not restarted.
- `startdungeon` gets no answer: the bot is not in your party, or the module is not loaded. The bot
  answers "I'm not in a group", "only works inside a 5-man dungeon" or "only the current party leader
  can start this" when one of these is the problem.

### The tank does not lead by itself after I queue

- `AiPlayerbot.DungeonLead.QueueAutoStart` is `0`, which is the default. Set it to `1` and restart.
- A real player in the group is the tank (then that player leads), or the group has no bot tank.
  Filling the queue with bots is done by mod-playerbots.
- You are alone in the queue and the group has no bots. Turn on `QueueFill` and list your account in
  `QueueFillAccounts` (see [Configuration](#configuration)), or fill the group yourself.
- The dungeon has no route: the party gets "no route for this dungeon - the party plays it the usual
  way". [docs/dungeons.md](docs/dungeons.md) shows which dungeons have a route.
- A fight is on, or the bot tank is not in the dungeon yet: the module waits and starts afterwards.
- This group already had a run in this dungeon, also one that you stopped. Start by hand with
  `startdungeon`, or leave the group and queue again.

## Dungeon status

The table comes from test runs with parties of bots only, no human in the group. A tool makes it from
the run results ([docs/dungeons.md](docs/dungeons.md) lists every dungeon and what is known about it).
A result below 100% means that some runs ended early.

What the tests show, in short: 187 of the 192 runs below reached the end of the route. All five
others were with the druid tank party (P3): four ended after the party wiped too often, one ended in
Deadmines because the party waited too long to recover after a fight. In earlier tests, the changes
of this module made only a small difference to the results. Crowd control lands mostly in the party
with a mage and a rogue (P1); the other parties have fewer ways to crowd control a target.

<!-- results:begin -->
<!-- Generated by tools/results_table.py from campaign summaries; do not edit by hand. -->

Bot-only test parties: five bots of one faction at the level of the dungeon finder entry of the
dungeon, from a set of parties that take turns over the runs of a dungeon (P1 warrior and priest
with warrior, mage and rogue; P2 paladin and shaman with hunter, warlock and warrior; P3 druid and
paladin with druid, rogue and priest; P4 warrior and druid with paladin, shaman and warrior).
Recorded on AzerothCore `03fe79587`, mod-playerbots `b23931526` and Dungeon Lead 0.21.0-alpha. Up to
40 parties ran at the same time.

| Dungeon | Runs started | Full route | Full / started | Minutes (median) | Wipes / run | Deaths / run | Crowd control landed |
|---|---|---|---|---|---|---|---|
| Deadmines | 16 | 15 | 94% | 42.7 | 0.31 | 1.56 | 15% |
| Ragefire Chasm | 16 | 16 | 100% | 24.1 | 0.31 | 1.81 | 19% |
| Razorfen Downs | 16 | 16 | 100% | 33.6 | 0.00 | 0.25 | 19% |
| Razorfen Kraul | 16 | 14 | 88% | 53.0 | 1.25 | 4.31 | 15% |
| Scarlet Monastery - Armory | 16 | 16 | 100% | 17.2 | 0.00 | 0.19 | 17% |
| Scarlet Monastery - Cathedral | 16 | 14 | 88% | 20.5 | 1.12 | 4.44 | 9% |
| Scarlet Monastery - Graveyard | 16 | 16 | 100% | 15.2 | 0.00 | 0.00 | 7% |
| Scarlet Monastery - Library | 16 | 16 | 100% | 16.5 | 0.06 | 0.94 | 16% |
| Shadowfang Keep | 16 | 16 | 100% | 40.0 | 0.25 | 0.75 | 40% |
| Stormwind Stockade | 16 | 16 | 100% | 18.1 | 0.44 | 1.69 | 12% |
| Wailing Caverns | 16 | 16 | 100% | 52.4 | 0.12 | 0.19 | 30% |
| Zul'Farrak | 16 | 16 | 100% | 46.3 | 0.00 | 0.12 | 8% |

Runs started counts every run, also one whose result is unknown. Full route: the party reached the
end of the route with every boss and required step done (for a dungeon whose route leaves out parts,
only the modeled route). Minutes, wipes and deaths are over the runs with a known result. Crowd
control landed: the share of the targets marked for crowd control that were crowd controlled.
<!-- results:end -->

Every five-player dungeon of Classic, TBC and WotLK (normal and heroic) has a route, except The Black
Morass, Old Hillsbrad, The Culling of Stratholme, Violet Hold, Trial of the Champion and Halls of
Reflection; in The Oculus the route ends after the first boss. Only some dungeons have been run.

### Known limits

- The module has been played with a real player in the party in a game client, in several dungeons,
  with runs that were started by hand. A start from the dungeon finder with a real player in a game
  client has not been tried yet. It was tested with a simulated player in parties of bots.
- Whether a queued player gets bots at all depends on mod-playerbots' own dungeon-finder behaviour,
  which this module neither controls nor changes (except the optional `QueueFill`).
- The results table comes from bot-only parties, not from runs with a real player.
- Elevators, escorts and vehicle sections are not run; such dungeons end their route early. A full
  clear takes a while (see the table).

## Debugging and reporting a bug

A run that stops early says why in party chat ("can't get past ...", "no progress for a while ...");
`startdungeon status` shows its state. If it looks like a bug, file a report with the
[bug report form](https://github.com/Sugyn/mod-playerbots-dungeon-lead/issues/new/choose)
([.github/ISSUE_TEMPLATE/bug_report.yml](.github/ISSUE_TEMPLATE/bug_report.yml)); you need a GitHub
account. Reports without the notes below cannot be acted on. Questions go to
[Discussions](https://github.com/Sugyn/mod-playerbots-dungeon-lead/discussions).

1. **Turn on the detailed notes.** Whisper `startdungeon debug` to the tank during the run; it answers
   "Dungeon lead debug activated, file is being saved to DungeonLeadDebug.log". (The bot's answer
   adds "(same folder as Playerbots.log)"; that is not always true, see step 2.) Or set `AiPlayerbot.DungeonLead.DebugDefault` to `1` and restart, which also works
   for runs started from the dungeon finder. Then repeat the problem.
2. **Find the files.** The module writes them in the folder the worldserver was started from, which can
   differ from the log folder that holds `Playerbots.log`: on a source install started from its `bin`
   folder, that folder; with the standard Docker setup, `/azerothcore` inside the container (list it
   with `docker exec ac-worldserver ls /azerothcore`, copy a file out with
   `docker cp ac-worldserver:/azerothcore/DungeonLeadSessions.csv .`; they are lost when the container is
   recreated). The files: `DungeonLeadSessions.csv` (a row for every event of every run, each run with
   its own `run_id`), `DungeonLeadRuns.csv` (a row per finished run), `DungeonLeadDebug.log` (the
   detailed notes) and `DungeonLeadEvents.v2.jsonl` (every event as structured data,
   [format](docs/telemetry-schema-v2.md)). A full file is renamed: the rows before those of
   `DungeonLeadSessions.csv` are in `DungeonLeadSessions.csv.1`, the older ones in `.2` and so on.
3. **Find the rows of your run.** Open `DungeonLeadSessions.csv` in a spreadsheet program (the first
   row names the columns). Your run is the one with the newest `timestamp`; its number is also in the
   bot's answer to `startdungeon status` ("run #..."). Keep the rows whose `run_id` is that number, and
   use `timestamp` to find the moment of the problem. A run writes hundreds of rows: paste the last
   100 rows before the problem into the form, and attach the whole filtered file if you can.
4. **Fill in the form:** what happened, the dungeon, the rows above, the part of `DungeonLeadDebug.log`
   around the problem, the Dungeon Lead version (the top dated entry of `CHANGELOG.md`), and the
   AzerothCore and mod-playerbots revisions you run ([how to read them](#requirements)).

**If the module did not load, did not answer, or the dungeon finder start did nothing,** no files were
written. File the report anyway: write "no files" in the fields for the rows and the notes, and paste
the lines that contain `DungeonLead` from `Playerbots.log` into the field for them (search commands:
[above](#how-to-check-that-the-module-is-loaded)).

## More documentation

[Playing](docs/playing.md), [install](docs/install.md), [every setting](docs/configuration.md),
[every dungeon](docs/dungeons.md), [inside the module](docs/architecture.md), [test tools](docs/testing.md),
[log file reports](tools/run_replay/README.md), [CONTRIBUTING.md](CONTRIBUTING.md).

## License

GPL-2.0-or-later, like mod-playerbots, of which this is a derivative work. See [LICENSE](LICENSE).
