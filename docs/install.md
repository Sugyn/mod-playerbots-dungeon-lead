# Install and upgrade in detail

The [README](../README.md#install-and-upgrade) has the short path. This page has the details: where
things are, how to build, how to log in to the database, how to place the config file, and what to do
with Docker or on Windows.

Everything here is about the standard AzerothCore layouts. Yours may differ; where a name below is an
example, the text says so.

## Words and places

| Word | Meaning |
|---|---|
| AzerothCore folder | the folder you cloned AzerothCore into; it contains `modules`, `src` and `docker-compose.yml` |
| worldserver | the server program that runs the game world (`worldserver` on Linux, `worldserver.exe` on Windows) |
| `modules` folder | `modules` in the AzerothCore folder; every module has its own folder in it |
| config folder | the folder with `worldserver.conf`. Standard Linux install: `env/dist/etc` in the AzerothCore folder. Windows: the folder `configs` next to `worldserver.exe`. Standard Docker setup: `env/dist/etc` next to `docker-compose.yml` on the host, mounted into the containers |
| module config files | `playerbots.conf` (mod-playerbots) and `mod-dungeon-lead.conf` (this module). They are in the folder `modules` inside the config folder. The build installs `.conf.dist` examples of them there. To create the folder: `mkdir -p env/dist/etc/modules` (Linux), `mkdir configs\modules` (Windows, in the folder with `worldserver.exe`) |
| data folder | the folder named by the setting `DataDir` in `worldserver.conf`. It holds the client data, among them the folders `maps`, `vmaps` and `mmaps`. The default `DataDir = "."` means the folder the worldserver is started from. In the standard Docker setup it is `/azerothcore/env/dist/data` inside the container |
| log folder | the folder named by the setting `LogsDir` in `worldserver.conf`; it holds `Server.log` and `Playerbots.log`. Empty means the folder the worldserver is started from. With the standard Docker setup it is `env/dist/logs` on the host. It must exist, or no log files are written |
| the module's own files | `DungeonLeadSessions.csv`, `DungeonLeadRuns.csv`, `DungeonLeadDebug.log` and `DungeonLeadEvents.v2.jsonl`. The module writes them in the folder the worldserver is started from, which is not necessarily the log folder: on a source install started from its `bin` folder that is `bin`; with the standard Docker setup it is `/azerothcore` inside the container |
| `acore_playerbots` | the extra database of mod-playerbots. The route table of this module lives in it |
| mmaps | "movement maps": files that tell the server where a character can walk. Bots need them to find their way |
| worldserver console | the window the worldserver runs in, see below |

### The worldserver console

The worldserver console is the window or terminal the worldserver runs in. It has a prompt where you
type commands without a dot, for example `server info` or `server debug`.

- **Windows:** the console window that `worldserver.exe` opens.
- **Linux:** the terminal the worldserver was started in. How your server was started (for example in
  a background service) decides where that is.
- **Docker, standard setup:** the `ac-worldserver` service has `stdin_open` and `tty` set, so you can
  attach: `docker compose attach ac-worldserver` (the prompt is `AC>`). Leave it with Ctrl-P then
  Ctrl-Q, Docker's usual detach keys. Do not press Ctrl-C: it can stop the server.
- **In the game:** where there is no console, a GM account (see [GM account](#gm-account)) types the same
  command with a leading dot, for example `.server info`.

## GM account

A GM account is an account with game master rights. It can use commands such as `.server debug`,
`.levelup` and `.tele`. Make one in the worldserver console (you cannot type these in the game without
a GM account): `account create NAME PASSWORD` creates the account, and `account set gmlevel NAME 3 -1`
gives it the highest level on all realms (use your own name and password). Extra words after the
password in `account create` are taken as an e-mail address.

## Build

Prefix and options below are examples; use what you used the first time. "Install prefix" is the
folder the server is installed into.

**Linux.** Stop the worldserver first. CMake finds new modules only when it runs, so run it again in
your build folder (it may have another name than `build`). `cmake ..` in an existing build folder
reuses the options stored in its `CMakeCache.txt`; the line `CMAKE_INSTALL_PREFIX` there is the install
folder. Check that it is the folder your worldserver runs from. A typical build, from the AzerothCore folder
(`SCRIPTS` and `MODULES` are options of AzerothCore's own build files, both `static` by default):

```
cd build
cmake .. -DCMAKE_INSTALL_PREFIX=../env/dist -DSCRIPTS=static -DMODULES=static
make -j4 install
cd ..
```

The last line returns you to the AzerothCore folder, where the SQL command of the install expects you.
If you built with AzerothCore's `acore.sh` dashboard, run `./acore.sh compiler build` instead.

**Windows.** Stop the worldserver first (a running `worldserver.exe` cannot be replaced). Open the CMake
program with the same source and build folders as the first time, press Configure and Generate, then
open the project in Visual Studio and build the `INSTALL` project, the same way you built AzerothCore.

The AzerothCore Installation Guide (https://www.azerothcore.org/wiki/installation) describes the build
for every system, and mod-playerbots' Installation Guide
(https://github.com/mod-playerbots/mod-playerbots/wiki/Installation-Guide) describes it for the
Playerbot branch.

## Docker (AzerothCore's own Docker setup)

This is for AzerothCore's standard `docker-compose.yml`. Your setup may use other names; then use the
same ideas with your names. The standard file has the containers `ac-database`, `ac-worldserver`,
`ac-authserver`, `ac-db-import` and `ac-client-data-init`; `docker ps` lists the names on your computer. Run every command in
the AzerothCore folder (the folder with `docker-compose.yml`).

1. **Module.** Put the module into the `modules` folder next to `docker-compose.yml`:

   ```
   git clone https://github.com/Sugyn/mod-playerbots-dungeon-lead.git modules/mod-dungeon-lead
   ```

   The standard Dockerfile copies the folder `modules` into the image, so the module is part of the
   next build.
2. **Rebuild the images** and restart:

   ```
   docker compose up -d --build
   ```

3. **Route table.** The database container is `ac-database`. Its root password is the value of
   `DOCKER_DB_ROOT_PASSWORD` in the file `.env` next to `docker-compose.yml` (AzerothCore's
   `conf/dist/env.docker` explains the file), or `password` if you never set it. Linux or macOS:

   ```
   docker exec -i ac-database mysql -uroot -ppassword acore_playerbots < modules/mod-dungeon-lead/sql/playerbots_dungeon_route.sql
   ```

   Windows, Command Prompt:

   ```
   docker exec -i ac-database mysql -uroot -ppassword acore_playerbots < modules\mod-dungeon-lead\sql\playerbots_dungeon_route.sql
   ```

   Replace `password` with your password. Then restart the worldserver: `docker restart ac-worldserver`.
4. **Settings.** Two ways; use the file first.
   - **The file.** The folder `env/dist/etc` of the host is mounted into the containers. On the first
     start of a rebuilt image, AzerothCore's entrypoint copies the default config files, including the
     module examples, into it without overwriting existing files. Look for
     `env/dist/etc/modules/mod-dungeon-lead.conf.dist`, copy it to `mod-dungeon-lead.conf` and edit
     it (see [the config file](#the-config-file)). If the file is not there, copy
     `modules/mod-dungeon-lead/conf/mod-dungeon-lead.conf.dist` to `env/dist/etc/modules/mod-dungeon-lead.conf`
     (create the folder `modules` if needed). Restart the worldserver. You know it was read when
     the start-up log, in the console or in `Server.log`, lists `mod-dungeon-lead.conf` under
     "Using modules configuration:".
   - **An environment variable.** AzerothCore reads every setting also from an environment variable.
     The name follows AzerothCore's rule (capitals, an underscore for every dot, for a capital after a
     lowercase letter and around digits). For `AiPlayerbot.DungeonLead.QueueAutoStart` it is
     `AC_AI_PLAYERBOT_DUNGEON_LEAD_QUEUE_AUTO_START`. In a file `docker-compose.override.yml` next to
     the compose file:

     ```
     services:
       ac-worldserver:
         environment:
           AC_AI_PLAYERBOT_DUNGEON_LEAD_QUEUE_AUTO_START: "1"
     ```

     Then run `docker compose up -d`. You know it was read when the log says "Found config value
     'AiPlayerbot.DungeonLead.QueueAutoStart' from environment variable ...".
5. **Data and mmaps.** In the standard setup the client data comes from the container
   `ac-client-data-init` into a volume that the worldserver sees as `/azerothcore/env/dist/data`. To
   look at the mmaps: `docker exec ac-worldserver ls /azerothcore/env/dist/data/mmaps` (see
   [Check the mmaps](#check-the-mmaps)). If they are missing, check that `ac-client-data-init` ran
   (`docker ps -a`); beyond that it is a question for AzerothCore's Docker guide
   (https://www.azerothcore.org/wiki/install-with-docker).
6. **Logs.** The log folder is `env/dist/logs` on the host, next to `docker-compose.yml`: `Playerbots.log`
   is there. `docker logs ac-worldserver` shows the start-up lines too. The module's own files
   (`DungeonLeadSessions.csv` and the others) are not in that folder: they are in the container's
   working folder `/azerothcore`. List them with `docker exec ac-worldserver ls /azerothcore` and copy
   one out with `docker cp ac-worldserver:/azerothcore/DungeonLeadSessions.csv .`. They are lost when
   the container is recreated (for example by `docker compose up -d --build`), so copy them first.
7. **Backup.**
   `docker compose exec -T ac-database mysqldump -uroot -ppassword acore_playerbots > acore_playerbots-backup.sql`

## Database login

The module's route table goes into the database `acore_playerbots`. To load it you need a database
user that may write there. You find the login in the file `playerbots.conf` of mod-playerbots (in the
folder `modules` of the config folder), in this line:

```
PlayerbotsDatabaseInfo = "HOST;3306;USER;PASSWORD;acore_playerbots"
```

The five parts, separated by `;`, are the host, the port, the user, the password and the database
name. In mod-playerbots' own default file the host is the local computer and the user and the password
are `acore`; yours may differ. With the standard Docker setup the user is `root` and the host
`ac-database`.

Use them with the `mysql` program:

```
mysql -h HOST -P PORT -u USER -p acore_playerbots < modules/mod-dungeon-lead/sql/playerbots_dungeon_route.sql
```

`-p` makes `mysql` ask for the password. You can leave out `-h` and `-P` when the database runs on the
same computer with the standard port. If the login is wrong, `mysql` answers
`ERROR 1045 (28000): Access denied for user ...`; check user and password. If it answers
`Unknown database 'acore_playerbots'`, the database does not exist yet. Start the worldserver once
with mod-playerbots: with its default settings it creates the database (and its own tables) at start.

The `mysql` program must be installed. On Linux it comes with the MySQL or MariaDB client package. On
Windows it is part of the MySQL installation, in its `bin` folder. Three ways to load the file there:

- **Command Prompt**, with the full path of the program if `mysql` is not found, for example
  `"C:\Program Files\MySQL\MySQL Server 8.4\bin\mysql.exe" -u USER -p acore_playerbots < modules\mod-dungeon-lead\sql\playerbots_dungeon_route.sql`
  (the folder name depends on your MySQL version). In PowerShell the sign `<` does not work.
- **The "MySQL Command Line Client"** from the Start menu is an interactive prompt: it asks for the
  password, and `<` does not work in it. Type these two lines, with the full path of your copy of the
  file and slashes `/`:

  ```
  USE acore_playerbots;
  source C:/path/to/modules/mod-dungeon-lead/sql/playerbots_dungeon_route.sql;
  ```

- **A graphical database tool** (for example HeidiSQL): open the file
  `sql/playerbots_dungeon_route.sql`, choose the database `acore_playerbots` and run it.

The file replaces the route table in one step. If loading stops with an error, the previous routes stay
in place (in the "MySQL Command Line Client" type `ROLLBACK;` after the error; in a graphical tool
check that `SELECT COUNT(*) FROM playerbots_dungeon_route;` is not 0). Report the complete error text,
including the line number, the version of the module and your MySQL or MariaDB version. The file
uses a temporary table, so the database user needs the `CREATE TEMPORARY TABLES` right; the usual
AzerothCore user with all rights on `acore_playerbots` has it. Without it, loading stops with an
access error and the previous routes stay.

## The threat table (recommended)

`sql/playerbots_dungeon_threat.sql` holds the threat table, in the same database and loaded the same way
as the route file, with the file name changed. The file drops both tables and creates them again, so the
columns are always those of the file. The module reads the tables once, when the server starts: restart the
worldserver after loading the file. `AiPlayerbot.DungeonLead.ThreatTable` (default 2, every dungeon) lets the
module act on them: which units get crowd control, the kill order and how dangerous an enemy cast is. A server without
the tables works as before, and so does a unit without a row; with
tables that have other columns than the module reads, it logs an error and runs without a threat table (with
tables that hold no rows it logs a warning). Loading the file again replaces both tables with the content of the
file: a row you corrected or added by a query is lost, so make it again after the load or, better, put the fact
into `data/threat_overrides` and regenerate the file. See [threat-table.md](threat-table.md).

## Check the mmaps

Bots find their way with mmaps. The tool that makes them is `mmaps_generator`, part of AzerothCore's
map tools; it makes the mmaps of all maps in one go. The tools are built with the CMake option
`-DTOOLS_BUILD=all` and are explained in the client data part of the AzerothCore Installation Guide
(https://www.azerothcore.org/wiki/installation).

To check, in the worldserver console type `server debug` (in the game, with a GM account:
`.server debug`). Among the lines you find `MMAPs status: Enabled` and
`mmaps directory located in <folder>. Total size: <number> bytes`. A line
`mmaps directory doesn't exist!` means the folder is missing.

Open that folder. For each map there is a file `NNN.mmap` and many files `NNNXXYY.mmtile`, where `NNN`
is the map number with three digits. Ragefire Chasm is map 389, so you should see `389.mmap` and files
whose names start with `389`. With Docker,
`docker exec ac-worldserver ls /azerothcore/env/dist/data/mmaps` lists the folder.

## The config file

Settings are optional. The module reads them from the files of the worldserver's config folder.

- **Where.** In the folder `modules` inside the config folder (see [Words and places](#words-and-places)).
- **Which file.** The module's example file is `conf/mod-dungeon-lead.conf.dist` in the module's
  folder. The build installs it into the folder `modules` of the config folder as
  `mod-dungeon-lead.conf.dist`. Copy it to the name `mod-dungeon-lead.conf` in the same folder. On
  Windows, switch on "File name extensions" in the Explorer View menu first; otherwise the copy can end
  up with a hidden `.txt` at the end. Then **edit the existing lines**. All settings are in the file
  already, with their defaults. Search for the line that starts with the setting name (not a line that
  starts with `#`, which is a comment) and change its value. Do not add a second line for a setting
  that has one: AzerothCore keeps the first one and logs "Duplicate key name" as an error. A second
  `[worldserver]` line is not needed.
- **Without the file.** The module then uses its defaults. The worldserver may log a line
  "Failed open file ... mod-dungeon-lead.conf" at start; that is harmless.
- **Other files.** A setting in `worldserver.conf` is read too, but the same setting in
  `mod-dungeon-lead.conf` wins, because module files are read after it. An environment variable (see
  Docker above) wins over both.
- **Restart.** The module reads its settings once, at start. Restart the worldserver after a change.
- **Check.** The start-up log lists the module config files it read under "Using modules
  configuration:". Look for `mod-dungeon-lead.conf` there.

## Download as a ZIP file

If you cannot use `git`, download the repository as a ZIP file from
https://github.com/Sugyn/mod-playerbots-dungeon-lead and unpack it. The folder you get has a name like
`mod-playerbots-dungeon-lead-main`. Rename it to **`mod-dungeon-lead`** and put it directly into the
`modules` folder. When you open it, you must see `README.md` and the folders `src`, `conf` and `sql`
right inside it (not another folder first). To upgrade, delete the folder `mod-dungeon-lead` and
unpack the new download in its place. A ZIP download has no revision history: `git log` does not
work in it, so read the version from `CHANGELOG.md` (the top entry with a date).

## Upgrade

1. Find out which version you run, before you change anything: the top entry with a date in
   `CHANGELOG.md` of your copy of the module. With git,
   `git -C modules/mod-dungeon-lead log -1 --oneline` shows the last change.
2. Stop the worldserver. To be safe, make a backup of the database (use the full path of `mysqldump.exe`
   on Windows if it is not found; for Docker see above):

   ```
   mysqldump -u USER -p acore_playerbots > acore_playerbots-backup.sql
   ```

   Windows, if `mysqldump` is not found, with the full path (the folder depends on your version):
   `"C:\Program Files\MySQL\MySQL Server 8.4\bin\mysqldump.exe" -u USER -p acore_playerbots > acore_playerbots-backup.sql`
   in Command Prompt.

3. Update the folder: `git -C modules/mod-dungeon-lead pull`, or delete it and unpack the ZIP again.
4. Read the entries of `CHANGELOG.md` that are newer than the version you wrote down. New and changed
   settings are listed there.
5. Build and install again (see Build or Docker above).
6. Reload the route table. The simplest and safe way is to load the base file again with the same
   command as for the install. It always holds the complete table, with every earlier change, and it
   replaces only the table `playerbots_dungeon_route`, in one step: if loading stops with an error,
   the previous routes stay. (Loading only the numbered files in
   `sql/updates` that you do not have yet is possible too, see its README, but needs bookkeeping.)
7. Start the worldserver. With Docker: `docker restart ac-worldserver`.
