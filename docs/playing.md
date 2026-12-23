# Playing with Dungeon Lead

The [README](../README.md#how-you-play-with-it) has the short version. This page has the details.

## Starting from the dungeon finder

The dungeon finder is the game's tool for joining a group for a dungeon. With
`AiPlayerbot.DungeonLead.QueueAutoStart` at `1`, a group from the dungeon finder with a real player in it
starts the module's run on its own. This start is off by default (`0`): the module has been played with a
real player in a game client, in several dungeons, with runs that were started by hand, but a start from
the dungeon finder with a real player in a game client has not been tried yet.

To turn this start on, set `QueueAutoStart` to `1` and restart the worldserver
([how to set it](install.md#the-config-file)). You can always start by hand.

1. Set `QueueAutoStart` to `1` (the default is `0`).
2. Join the dungeon finder as a player. mod-playerbots fills your group with bots. (Whether it does
   this depends on mod-playerbots; its setting `Playerbots.RandomBotJoinLfg`, default `1`, lets its
   random bots join the dungeon finder.) If you queue alone, the module can fill the other four seats
   itself: see [Queueing alone](#queueing-alone).
3. The group is teleported into the dungeon. When the bot tank is in the dungeon with you and no fight
   is on, the bot tank takes the lead and starts the route by itself.
4. If you are the tank yourself, you lead and the module does nothing. If the dungeon has no route, the
   party gets one short message and plays the usual way.
5. A group that has already had a run in this dungeon is not started again by the queue start, also not
   when you stopped that run yourself. In plain words: after a run in this group, the queue start does
   nothing more in this dungeon until you leave the group, or it breaks up, and you queue again (a new
   dungeon instance counts as a new run).

It is the same kind of run as one started by hand: the party waits for you when you fall behind or are
away, and you can whisper `startdungeon status` and `stopdungeon` to the tank bot in the same way.

### Queueing alone

This is optional and off by default. A player on a listed account who queues alone for a dungeon that
has a route gets the other four seats from bots. The owner turns it on with `QueueFill` and lists the
account in `QueueFillAccounts` (see [configuration](configuration.md)). It needs `QueueAutoStart` = `1`.

The bots are the characters of mod-playerbots' AddClass accounts. They log in at your level and join the
dungeon finder with the roles you lack. While your queue waits, the fill keeps random bots out of the
finder for that dungeon. Your own queue is never changed. If you leave the queue, the bots leave it too.

## What you see during a run

**Who does what.** The tank leads, pulls and holds the enemies. The healer heals. The other bots
follow the tank and fight. You can ride along or fight.

**Marks.** A raid mark is a small symbol above an enemy's head. The tank marks itself with a star.
Before each fight it puts a skull on the main target and a cross on the second target. When the party
has a third kill target, it gets a square. The party kills in that order: skull, cross, square.

**Crowd control.** This means putting an enemy out of the fight for a while, for example by sleep or by
turning it into a sheep. Before a pull of three or more enemies, the tank picks which bot holds which
enemy and marks the enemy with a symbol for that kind of hold (for example the moon for sheep and
shackle). The others leave marked enemies alone, and keep area spells away from them. Spells can fail,
so not every hold lands. Enemies that join a fight that is already on get crowd control too.

**Interrupts.** For each enemy cast that matters, such as a heal, the module names one bot to
interrupt it, and a second bot as backup.

**Protecting the healer.** If an enemy attacks the healer, the tank taunts it off the healer.

**Other things the bots do.** Hunters' and warlocks' pets do not start fights or break crowd control.
Enemies that run for help are finished before they reach it, and bots do not make enemies run in
fear. Bots do not drown, and the party does not swim after you when you go into the water. Party
members step out of some boss attacks, for example Ingvar's Smash in Utgarde Keep.

**The party waits.** Between fights the tank waits until you are close enough, the healer is alive,
close and has mana, nobody is dead, eating or drinking, and the party is together. A damage dealer that
uses mana and is low on it is waited for too, and a bot is told to drink. In heroic dungeons the party
also rests after a fight until it is healed. A run with a real player in it starts with a short pause,
so the bots can buff. Then the party moves on. A party without a healer is not held up by a healer's
mana.

**Out of mana?** Type `oom` in party chat and the party holds until you are back; see
[Asking the party to wait](#asking-the-party-to-wait).

**After a wipe.** A wipe is counted when the leading tank bot dies. The run is not given up at once. By
default, dead bots are resurrected by a party member or walk back from the graveyard (an owner can
switch this off). The party gathers, and the run goes on from the last group that was cleared. If you
died, you run back yourself, because the module never moves a real player; the party waits for you for
a long time (up to 15 minutes). The run is given up when the number of wipes passes the limit: with the
default of three, at the fourth wipe. It is also given up if the recovery from a wipe takes too long.

**Stops.** The module walks a route: a list of stops. *Required* stops are the bosses and the steps
the way on depends on, such as doors and events. *Optional* stops are extra groups of enemies and side
bosses. An optional stop that does not work out is skipped, and the tank says so. A required stop is
tried again for a set number of rounds; if it still fails, the run ends as partial.

**Doors and events.** Closed doors are opened the way a player does it: by hand, with a key that a bot
carries, or with a lever; otherwise the tank waits for the door to open. Some dungeon events are done
too, such as talking to a character or using an object. Some keys only a real player can use. The tank
tells you then, and waits.

## Asking the party to wait

Type one of these words in **party chat** (`/p`), alone or in a short message of up to six words
(`oom`, `need mana`, `drinking now`, `no mana`, `healer has no mana`). Any case is fine. Other
languages work for some words too, for example the Czech `jsem oom`. A question (`ready?`, `am I
ready?`), a denial (`not ready`, `no oom`) and a message that starts with `!`, `/`, `.` or `#` are not
an order.

| You type | What happens |
|---|---|
| `oom`, `mana` or `drinking` | The tank holds the walk and the next pull. It goes on when your mana is back at 80% and you are not eating or drinking, or after 90 seconds, whichever comes first (it says so when the time is up and you are on your feet). A class without mana waits only until you are standing. If your mana is back already, the word changes nothing. |
| `ready` | The wait ends at once. |
| `release` | A dead bot that is held for a resurrection (it waits for you or another resurrecter to bring it back) releases now. |

- Only you are heard: the player the run belongs to. A bot, or another player in the group, saying
  the same words changes nothing. Raid chat, whispers and `/say` are not heard either.
- A fight that is already running is not affected, and the time of a fight does not count toward the
  90 seconds. The tank says once that it waits for you, at most once a minute.
- The hold of the word lasts 90 seconds at most. A player who still sits with a drink after that is
  waited for as before: the party waits for anyone who is eating or drinking, without a word. The
  word is for the moments before you sit down, and for getting your mana back without a drink.
- When the party waits for a bot healer that is drinking, the healer says so once in party chat
  ("Drinking - back in a moment"), at most once a minute.
- mod-playerbots reads `ready` as a ready check, so each bot also whispers its own readiness to you;
  that is harmless. `go` is not a release word: it is a mod-playerbots command that sends every bot
  walking to the nearest NPC or player, so do not type it during a run.
- `AiPlayerbot.DungeonLead.PartyChat = 0` turns all of this off ([configuration](configuration.md)).

## How a run ends

**Start rule.** A run can be started by the party leader (whispering a bot `startdungeon`), or by the
bot that already leads the group.

**The route reached its end.** The tank says it in chat:

- "Dungeon lead: route complete": it reached the end of the route. If optional stops were skipped on
  the way, the message lists them.
- "Dungeon lead: route PARTIAL (... stop(s) skipped ...)": it reached the end of the route, but a
  required stop was skipped. A dungeon whose route leaves out parts adds " - modeled route only, N
  part(s) of this dungeon not modeled".
- "Dungeon lead: route BLOCKED (no mandatory objective on this route)": the route has no required
  stop to check.

What happens next depends on how the run was started:

- **Started by hand.** The tank keeps the lead and the party stays as it is until you whisper
  `stopdungeon`.
- **Started from the dungeon finder.** The tank hands the lead back to you and the party is told how it
  ended, by a bot of the party in party chat:
  - **The dungeon finder shows the dungeon as finished.** The bots say thank you and leave your group
    30 seconds later, so you have time to loot. Your own characters stay.
  - **The route is finished, but the dungeon finder does not show the dungeon as finished.** The party
    stays together and says so. The bots leave only once the dungeon finder reports the dungeon
    finished.
  - **The route ended short of the dungeon's end** (the route is PARTIAL, or only a part of the dungeon
    is modeled). The party stays together; for a partly modeled dungeon it says how many parts are not
    modeled. The bots leave only once the dungeon finder reports the dungeon finished.

**The run stopped before the end of the route.** Then the lead is handed back and the bots stay in the
group, for runs started by hand and from the dungeon finder alike. The tank says why:

- "Dungeon lead: can't get past ... - stopping here": a boss or a required stop did not work out, even
  after retries.
- "Dungeon lead: no progress for a while, stopping - the lead is yours": the party made no progress
  for too long.
- "Dungeon lead: this fight is not getting anywhere, stopping - the lead is yours": a fight that does
  not end (for example an enemy that cannot be reached).
- "Dungeon lead: can't recover (...), stopping": the party could not recover; the reason is in the
  brackets. The run is also given up when the wipe limit is passed or the recovery from a wipe takes
  too long.
- "Dungeon lead: could not take the party lead - not starting", and "Dungeon lead: OFF (not in a 5-man
  dungeon anymore)": the run did not start, or ended because the party left the dungeon.
- "Dungeon lead: the server reset this instance, so the run ends here": a heroic dungeon is reset
  once a day by the server (`Instance.ResetTimeHour` in `worldserver.conf`), and the server takes every
  player who is in it out of the dungeon, you included. A run that is still going then is over; the
  module lets the server do it and does not hold the party in the dungeon. Normal dungeons have no daily
  reset. Start the run again in a new instance. (The same ending, said differently, if something else
  keeps moving the party out of the dungeon: "...keeps moving the party out of the dungeon, so the run
  ends here".)

To stop a run yourself, whisper `stopdungeon` to the tank, or leave the dungeon.

## Starting with the wrong bot

If you whisper `startdungeon` to a bot that is not a tank, it answers "startdungeon: I'm not a tank,
but fine - leading anyway" and then starts the run (it says "Dungeon lead: ON ..."). That run now
exists, and that bot holds the lead. A second `startdungeon` to another bot of the group is normally
answered "startdungeon: only the current party leader can start this", because the first bot is now the
leader. The answer "startdungeon: a dungeon lead session is already running in this group" appears if
you whisper the same bot again, or before the lead has moved. To change the leader, whisper
`stopdungeon` to the bot that started, wait for "Dungeon lead: OFF", and then whisper `startdungeon`
to the tank.

## Which bot is the tank

A tank is a Protection warrior or paladin, a Blood death knight or a bear druid. mod-playerbots picks
a spec for the bots you add; which spec an `addclass` warrior gets depends on mod-playerbots and its
settings, not on this module. Ask the bot. To see and set a bot's spec, whisper it:

- `talents`: it answers "My current talent spec is: ..." and a short help.
- `talents spec list`: it lists the spec names for its class, for example `prot pve` for a warrior or
  paladin (they come from the `PremadeSpecName` lines of `playerbots.conf`).
- `talents spec prot pve`: it picks that spec ("Picking prot pve"), or answers "Spec ... not found".

Whether the module counts the bot as a tank is shown by its answer to `startdungeon`: a tank starts
without the "I'm not a tank" line. More commands:
[Playerbot Commands](https://github.com/mod-playerbots/mod-playerbots/wiki/Playerbot-Commands).

## Getting the party to the right level

The test parties were at the level range of the dungeon finder entry. In
[data/lfg_dungeons.tsv](../data/lfg_dungeons.tsv) the entry for Ragefire Chasm is level 15 to 21, and
for Deadmines level 15 to 25 (the columns `minL` and `maxL`). With a GM account you can raise a
character with the command `.levelup N` (it adds N levels to your character, or to the character you
have selected), and teleport with `.tele NAME`, where `NAME` is a place from the server's teleport list:
`.tele RagefireChasm` and `.tele TheDeadmines` take you to the two dungeons.

A bot's level is shown in the party frame (the number on its portrait). mod-playerbots describes the
bots added with `.playerbots bot addclass` as "leveled and geared"; whether their level follows yours
depends on mod-playerbots, so look at it before you go in.
