# Architecture

Dungeon Lead is an AzerothCore module that sits on top of mod-playerbots. A tank bot takes the
group lead in a 5-man dungeon and decides the party's objective: wait, walk, pull, fight, recover,
finish. Spell selection, rotations, threat and healing stay with mod-playerbots' class AI.

## Integration without patching mod-playerbots

mod-playerbots has no extension seam for new strategies, actions and triggers. The module reaches
the shared registries anyway, without editing a single mod-playerbots file:

- **Registry access** (`DungeonLeadAccess.h`): the base `AiObjectContext` registries are private
  static members; an explicit template instantiation may name a private member, which yields their
  addresses in well-defined C++. The per-class contexts (`WarriorAiObjectContext`, ...) have their
  own public registries and are reached directly. Every bot is built from its class context, so the
  module registers into all of them.
- **Overrides** (`DungeonLeadOverrides.h`): two stock entries are replaced by subclasses registered
  under the same key after mod-playerbots' own registration - the `formation` value learns
  `leader`, and the `unknown dungeon` trigger stays quiet while a bot leads a session.
- **Strategies on every bot**: `dungeon lead commands` is appended to mod-playerbots' default
  non-combat strategy strings at the first world tick, so every bot hears `startdungeon`.
- **Own config and commands**: `DungeonLeadConfig` reads `AiPlayerbot.DungeonLead.*` through
  `sConfigMgr`; GM commands live under the module's own `.dungeonlead` root.
- **Hooks**: a world script drives the session guard, telemetry flush, canary and test bot pool;
  a player script vetoes teleports of session bots; a map script drops per-instance kill memory
  when an instance is destroyed.

A registration probe checks, a few minutes after start, that one online bot of each class creates
the module's strategy and action and resolves both overrides; the result is logged per class.

## Session lifecycle

```text
startdungeon -> Starting -> (active states) -> Stopping -> gone
                  |  leadership requested        |  strategies restored,
                  |  until the group leader      |  until leadership is
                  |  is observed to be the tank  |  observed back
```

- Queueing a leader change is not leadership: `Starting` ends only when the group's leader is
  observed to be the tank. Requests are retried a bounded number of times; each transfer has a
  generation, and a queued request of an old generation is rejected when it finally runs.
- Before anything changes, every member's formation and strategy set is snapshotted; `Stop()`
  restores them exactly, by GUID, also for members that have left or a leader that disconnected.
- Besides follow, crowd control and the leader strategy, a session keeps mod-playerbots' `avoid aoe` combat
  strategy on for every bot (`AiPlayerbot.DungeonLead.AvoidAoe`): mod-playerbots adds it only to a bot whose
  master is a real player, so a party without one - a validation party - had none. Nothing of the module's
  own movement (the leash and the combat anchor only decide whether a target is chased, `follow` waits only
  while the player lies dead) moves a bot into the ground effect it left. It is not added when
  `Playerbots.AutoAvoidAoe` is 0, and the snapshot restore takes it off again when the bot did not have it.
  `avoid aoe` covers ground effects only, not a cone a boss casts; that is the `dungeon lead dodge` strategy
  (see Boss cast cones), put on and taken off by the same snapshot.
- A guard pass every ~2 s (world thread) re-asserts the session's strategies on every bot, because
  a group change makes mod-playerbots reset bot AI asynchronously. Only components that actually
  differ are changed.
- Exactly one terminal result is written per run (`DungeonLeadRuns.csv`), whatever ends it.
- An entry in the session table is a session: `StartSession` creates it (`Begin()`) and nothing else
  does. Reading the state of a bot that has no session answers an empty, discarded state and logs the
  miss, so a bot that has no session writes no event and no run row, and `stopdungeon` for it does
  nothing.
- A leader's logout ends its session at once: the player hook notes it (any thread), the next world
  update closes the run out (`leader_disconnected`) and puts the followers back by GUID. The logout of
  a member bot ends nothing (a lost member is the party's recovery), nor does a dropped connection of
  the session's player (waited for, as described below). A player's clean logout also logs out the bots
  that player added himself, so a hand-started session whose leader is one of them ends with it. mod-playerbots keeps a bot's strategies in its bot store, so
  a bot can log in again with the leader strategy and no session (the store takes the whole current
  set whenever a strategy is changed in chat); a sweep every few seconds (world thread) takes off what
  a session adds - the leader strategy, `dungeon lead pull`, `mark rti`, the run back - and saves the cleaned set,
  and the strategy does nothing meanwhile. What a session switched off cannot be told from what the
  owner had off, so that stays as it is.
- A teleport out of the dungeon that something else orders for a living bot of a session is cancelled
  once (`DungeonLead::AllowTeleport`), with two exceptions that are let through and end the session
  (`DungeonLead::EndForcedExit`, from the guard pass and the stop action; the facts and decisions are
  `DungeonLeadKernel::DecideSessionTeleport` and `DecideForcedExit`). One is the core's daily reset of
  heroic instances: `InstanceSaveMgr::Update` drops every player's bind and the save of the instance and
  sends each unbound player out (`InstanceMap::Reset`, `Player::RepopAtGraveyard`); a map that is alive
  without its save is a map the core reset - it keeps the save of a live map for as long as the map
  exists. A cancelled teleport would not save the run: the map is then marked for unloading, and
  `MapInstanced::Update` orders every player still in it to its homebind in every update (and does not
  update the map, unless it has events pending) until it is empty, so the party would stand frozen. The run ends as failed,
  `infrastructure`, `instance_reset` (event `instance_reset`), and the run replay tools leave it out of
  their figures (result `EXCLUDED`); a real player's party hears one line in party chat. Normal
  dungeons have no global reset (their map difficulty has no reset period), so only heroic runs reach
  this. The other exception is any teleport that comes five times in a row, each within two seconds of
  the one before, after being cancelled: whoever orders it does not stop, so it is let through
  (`teleport_repeated`, an unhealthy end that is not excluded). The reset could be survived only by
  marking every member's bind extended before it, which the core allows for permanently bound raid
  saves only (`HandleSetSavedInstanceExtend`) and which would keep a player's lockout a day longer, so
  the module does not do it.

## Components

| Component | Responsibility |
|---|---|
| `DungeonLeadBrain` | the session state machine; `TransitionTo()` is the only writer of the state |
| `DungeonPartyState` | one observation of the party per tick: alive, map, distance, mana, sitting, sight |
| `DungeonRouteMgr` | route table, steps, kinds, entrances, per-instance boss kill memory |
| `DungeonPack` | which live units form the enemy group a route step is about |
| `DungeonPullController` | approach, wait for party and patrols, mark, initiate, establish |
| `DungeonTargetManager` | stable target plan: skull (primary), cross (secondary), moon (crowd control) |
| `DungeonRecoveryController` | bounded recovery: act, escalate, abort |
| `DungeonInteractionController` | closed doors, levers and keys in the way |
| `DungeonValidationCampaign` | `.dungeonlead validate`: runs a list of dungeons with test parties |
| `DungeonTestBotPool` | deterministic tank/healer/dps test bots from the AddClass accounts |
| AutoBot Canary | optional: takes over bot-only LFG groups for telemetry (off by default) |

A run with a real player starts with a short hold in `WaitingReady` (`AiPlayerbot.DungeonLead.StartBuffSeconds`, the reason
`buff_up`; also after a wipe recovery): once the party is ready for the walk the leader stands and the bots cast their party
buffs. It ends on quiet (5 s at least, no friendly buff cast by a member for 4 s: a cast of a beneficial spell, or a change in
the beneficial auras party members put on one another), at its bound, on the player's `ready`, or when a fight or a pull takes
the party; the walk goes on with the reason `buff_up_done`. Bot-only sessions (test runs, validation campaigns, the canary) have
no hold. The decision is `StepBuffUp` in the kernels.

States of an active session: `WaitingReady`, `Travelling`, `PrePull`, `Pulling`, `Combat`,
`PostCombat`, `BossPrep`, `BossCombat`, `Recovery`, `WipeRecovery`, `Completing`. Every transition
is logged with its reason.

### Decisions are pure functions

Every decision lives in `src/DungeonLead/DungeonLeadKernels.h` as a dependency-free function of
plain facts (readiness, pull step, recovery step, leadership step, pack resolution, door handling,
target plan, wipe checkpoint). The components gather facts from the game and apply the result.
`tests/test_kernels.cpp` exercises the kernels with g++ and no worldserver.

### Readiness and pulls

The leader walks on only when the party is ready: master and healer alive and in reach, nobody
dead, eating, drinking or below the health threshold after a fight, the party within the soft and
hard ranges. A new pull additionally needs a healer in sight of the tank. Walking is held near an enemy
too, for a party bot that is cut off from the leader: within the pull range plus 10 yards of an enemy
that has not engaged (on the leader's floor, within 25 yards of its height), a bot beyond the soft
range and on another level (20 yards or more), or with a navmesh way twice the straight line (for a bot at least half the soft range away: nearer, a pillar
or a wall is no cut-off), holds
the leader - some ways, a steep two-point climb, only the leader's spline takes, and a pack aggros by
proximity, so the leader must not arrive at it alone. A bot that merely lags in sight on the leader's
level does not hold it, nor does a real player (the leash is theirs). The hold has its own clock, from
the first hold in any state but a fight: the regroup recovery takes it after 3 seconds when a cut-off bot is not
coming closer, and after 20 seconds at most. The recovery orders every cut-off bot to walk to the
leader at once (its walk searches steep ground), and such a walk ends only when the bot is back on
the leader's level (half the split height) and within half the soft range (and, for a bot without sight
of the leader, by a short way), not at the soft range, so it is bounded by the walk's own limit and its fallback teleport. A hold that has just
ended is not started again for 2 seconds.

The leader's own pulls are gated separately (`pull_gate`). They come from `dungeon lead pull`, which does what mod-playerbots'
`grind` does but is not typed as a damage dealer's strategy: with `grind` the leading tank counted as a damage dealer, and the
dungeon strategies gave it the damage dealers' targets. Its "attack anything" walks the leader
to a hostile creature it sees, chosen by its distance to the nearest member of the party, so it can stand a hundred yards
from the leader. Such a pull is taken only when the target is within the pull range of the leader (`PullRange` bounds these
pulls as well as the route's own), and not while the step is a talk step whose NPC stands within 45 yards of the leader:
the party waits for the NPC there, and an event that runs on the instance's clock (Zul'Farrak's crew leaves 156 seconds
after its last wave) must not lose that time to the stragglers of the area. While the current step names a stand spot
(see "Stand spot") the leader pulls nothing by itself at all, at the spot or on the way to it (`why` `stand_spot`): the step's
fight is opened by the pull controller from the spot. A creature that already beats the leader or a
player of its group is no pull and is never held back. A creature in evade mode is no target for a pull either (the leader's own pull,
the pull controller's target and the target plan's candidates all skip it while it evades), and one that went into evade mode right
after the party engaged it - the core's evade hook notes it, the guard pass writes `unit_evaded` once per unit and fight - is left
out of the leader's own pulls for 60 seconds, so the leader walks on with its route instead of pulling it again and again (Utgarde
Keep's Dragonflayer Forge Masters evade on engage unless the one before them was engaged: the party meets the third first). The
pull controller takes the pack's next live member when its first choice evades and waits while all of them do; a step whose pack
keeps evading ends through the existing limits - the pull attempts and the pack resets, the step's walking limit - not through a
rule of its own. The route's own packs are pulled by the pull controller.

At a boss row the tank opens the fight (`AiPlayerbot.DungeonLead.TankOpensBoss`). mod-playerbots' damage dealers and healers
attack the skull-marked unit as soon as it is marked and in sight (the `dps assist` action of their non-combat engine), and the
leader marks a boss that is within 60 yards before it pulls it, so a member without threat on the boss could open the fight with
the tank still on its way. While a boss row's pull is under way (approaching, waiting for the party, marking, the order, the
establishing) the pull controller publishes the row's units as held for every other member of the party, and a held member's
`dps assist` does not attack them: the follower's multiplier (the one of the `dungeon lead run back` strategy, which every
follower has in its non-combat engine) sets the action aside. The hold ends when the leader has engaged the unit - it attacks the
leader, or the leader is in combat with it for 2 seconds - or when the unit already beats another member, at the latest 6 seconds
after the pull order, and at once for a unit that has a victim; it also ends with the pull (failed, made, or the session leaving
the step), and a hold the controller does not refresh for 5 seconds is no hold. A `boss_open` event records each hold when it
ends. The class AI of the held members does everything else as before (heals, buffs, follows, fights what attacks them); only
the attack on the row's own units waits. `TankOpensBoss = 0` leaves the party as it was.

The same hold covers the pull of a trash pack row, the rows that are no boss rows (`AiPlayerbot.DungeonLead.TankOpensPack`: 0 = never,
1 = in heroic dungeons, 2 = in every dungeon, the default). A heroic pack of elites kills a damage dealer or healer that opened
the fight, and so drew the pack, within seconds; the tank takes the same hits for much longer. Only a row's own creatures are
held (the pull target, the pack's lead and its members), through the same published hold, the same releases and the same 6 second
bound after the pull order: a creature the leader meets on the way and that no row names is not, nor is a creature that already
has a victim. With 1 the hold of a pack row is off in a normal dungeon. A boss row follows
`TankOpensBoss` alone, whatever `TankOpensPack` says. The `boss_open` event names the kind of row (`row`: `boss` or `pack`).

The marks themselves wait as well (`AiPlayerbot.DungeonLead.MarksWithPull`, `MarksWait`). After a fight the target plan names the
next row's unit at once, while the party rests or a dead member is brought back; no pull is under way then, so no hold covers the
unit, and a damage dealer attacked it because it carried the skull. With 1 (the default) the skull and the cross stay off, and come
off, while the party rests and while there is no pull; with 2 until the pull is in `marking`. From `marking` on they are never held,
since the pull order follows the skull. The plan is made all the same, and the marks of a running fight are not concerned.

The leading tank has a wait of its own (`AiPlayerbot.DungeonLead.TankWaitsForPull`). mod-playerbots counts the skull-marked
creature among a bot's attackers, so the tank's `tank assist` (a tank class's non-combat engine) is triggered the moment the
controller places the skull, and the leader attacked the marked creature in melee at once, before the party was ready and before
the controller's order: the ranged pull ("pull rti target") was made only when the leader happened not to have started. The
leader's multiplier (`dungeon lead`) therefore sets aside the leader's own opening actions - `tank assist`, `dps assist`,
`dps aoe`, `attack anything`, `attack rti target`, `attack least hp target`, `aggressive target` - when the target is a creature
of the row the controller works. The controller publishes the row's units each pass (the same units as the party's hold, one entry
per leader); the leader's AI asks at the moment it would attack, and a creature that already attacks the party is engaged, a
running fight (the leader in combat) is not touched, and an entry not refreshed for 5 s is no hold. The controller's own orders
do not pass through the engine, so the pull itself is never held. The hold ends when the controller has ordered the pull (from
then mod-playerbots' own `PullMultiplier` keeps every other action off the tank: no charge, intercept or tank assist, until the pull
target is in melee reach, casts a spell, dies, or 15 s have passed - against casters the pull therefore ends at the first cast
and the tank runs in from there - and `return to pull position` brings the tank back when the pack has pulled it away), when the
order is refused, when a fight has begun (the leader's, the pack's, or any living member's: the skull always counts as an
attacker, so the creature the tank assist chooses can be the held one while a patrol beats the healer - the leader's AI asks
for a member in combat with a victim or an attacker at the moment it would attack, and the controller gives no pull order while
a member fights, its stale combat flag not counted; the hold is back when that fight is over. Meanwhile the skull and the
cross of the module come off, as on the way to a stand spot, since the skull counts as an attacker and the tank's assist would
charge the row. At a row with a stand spot nothing of this releases the held units: the tank must not charge the den for a
fight elsewhere, and the row keeps its no-melee rule), and, for a row with no stand
spot, for good (the old behaviour returns for the rest of that pull) after 8 s with the party ready and the creature in range
and no order, after about 30 s of waiting for the party at the pack (a healer out of reach, for one), and on
any change of the pull to Failed - an accepted order that started no fight (no ammunition, a spell that cannot be cast, sight
lost), a marking that timed out, an approach in range without sight - so the retry is not held again. The release is
recorded for the row the step is on only: when the last failed try moves the route on (the step is skipped), the rest of
that pass is left out, so the next row is not marked as released. A row with a stand spot
has no melee fallback and keeps its own bound (the walk's 4 minutes), so it is held for as long as the controller works it, in
any mode but 0, its retry included. The party's own hold (above) covers every row where the leader is held: with
`TankWaitsForPull` 1 a stand row of a normal dungeon, with 2 any pack row, besides the rows `TankOpensBoss` and `TankOpensPack`
name. The hold of a row ends with the row: a step change ends it with its record, and its count of set-aside attacks starts at
zero for the next. A boss row with no stand spot is pulled by an attack order and is not held by this; but while the party
rests (the brain waits, has just ended a fight or recovers) the leader's opening actions are set aside for any creature that is
not after the party, a boss included, in every dungeon unless the setting is 0 (`pull_gate`, `party_rests`). With
`RangedPull` off nothing but a stand row is held. The members stay held until a creature of the pack has a victim (or 6 s after
the order), not until the pull ends.

The pull of mod-playerbots keeps every other action off the tank until it ends, and against archers, which stay where they
are, that was up to 15 s of a tank standing idle. After a ranged order of the controller's where the leader is held (not at a
stand row), the module ends the pull itself - `DoSpecificAction("pull end")`: `PullEndAction` clears the strategy's target and
pull time, so `PullMultiplier` no longer holds the tank's other actions, and it only reads the pull strategy and the bot's own
state - when a creature attacks a member other than the leader (the tank has its taunt) or when the leader has been in combat
for about 4 s and the pull target is still not in melee reach (`DecidePullEnd`). The 2 s pass watches it; the order is let go
once the pull is over by itself or after 20 s. At a stand row neither rule applies: ending the pull hands the tank to its own
attack, which would walk it from the spot into the den the spot keeps the party out of, so the pull keeps its 15 s there
(the pack comes to the tank, or the pull ends by itself when the target casts or is in reach). The `pull_end_early` event
records why. The `leader_hold` event records each hold when it ends, and `pull_stay` records
whether the leader stood where it was when the pull was ordered.

Trash that no row names is opened by the leader's own attack ("attack anything"), a melee charge into the pack. The module
replaces that action's registry entry with a subclass (`DungeonLeadAttackAnythingAction`, `DungeonLeadOverrides.h`, as for
"formation" and "unknown dungeon"; the registration probe checks it): for the session's leader, where
`AiPlayerbot.DungeonLead.OwnRangedPull` covers the dungeon (0 off, 1 heroic maps and the default, 2 everywhere; at 0 and 1 a
normal run is the base's), it orders mod-playerbots' ranged pull for the creature the action chose
(`DoSpecificAction("pull my target", Event("attack anything", guid))`, a source `PullMyTargetAction` takes the creature from) and
the action is done; otherwise the base attack runs at once. The multiplier's gates (readiness, range, evade, talk NPC, stand step)
are those of the action as before: the subclass runs after them. The ranged pull is not made, and the base attack follows at
once, for a creature of the row the step is on (the controller's: its entry is the row's and it spawned within 12 yd of the
row's position - rows of other steps are no reason), a boss of any row of the route wherever it stands (every unit of a boss row's entry; of a heroic-only row only the unit
that spawned within 12 yd of the row's position - the same entry elsewhere is ordinary trash), a creature that attacks the party, a fight that is on or a member in a
fight, a pull of the strategy that is under way, a leader that is no tank, no ranged weapon or pull spell (`CanDoPullAction`),
no line of sight, an order the pull refuses, and for a minute after a ranged pull of this leader that led to no fight - for
any creature, not only the one it was made for (the pull is over, with the leader not in combat and the creature untouched, as the next attack asks for it or as the 2 s pass
sees it, or 20 s have passed without one; there is no retry loop, and the pull's own 15 s end bounds a pull that goes nowhere). The party's members are held through
the hold of a boss row, for the pack the leader's AI sees when it gives the order: the target and up to 15 other living hostile
creatures within 12 yd of it that are not in combat yet (no pets, totems or triggers); creatures that join later are not held.
The hold is on the members' `dps assist` and ends for a creature as soon as it has a victim, and at the latest 5 s after the
order (the limit of every published hold). While the leader's own pull is under way the controller gives no pull order of its
own. The early end of the pull (above) covers the leader's own pull as well. What the leader keeps for its own pulls is
dropped when its session ends. The `own_pull` event records each own pull (how, whether it was accepted, whether the leader
left the spot within 3 s).

In a heroic dungeon the pause after a fight is held longer while a member is hurt (`HeroicRestHealthPct`, 85 by default, for
`HeroicRestSeconds`, 20 by default, at most). Between two fights the leader waits only for the pause every fight gets
(`PostCombatMinSeconds`) and for readiness, whose health limit is `PostCombatMinHealthPct` (50): a normal pack does not punish a
party that starts it a little hurt, a heroic one does. The rest counts the leader and every living member on the leader's map that
is not in a fight (a bot walking back from far away is judged by its distance alone), is re-read on every pass, so it ends the
pass the party is back up, and is bounded counted from the end of the fight; a party that is not rested by then walks on. The
healer heals a member below mod-playerbots' `AlmostFullHealth` (85), so a limit at or below that waits for a heal, not for natural
regeneration. The pull controller asks the same question (`PartyRests`), so a pack already in pull range of the last fight is not
pulled during the rest. It is a pause of the `PostCombat` state, not a recovery: it cannot end a run, and a normal dungeon is not affected. A
`rest_hold` event records each rest that went beyond the ordinary pause (how long, why it ended: `rested`, `limit`, `fight` or `other`, the
party's lowest health when it began and when it ended, and whether a bleeding member held it longer).

A member that bleeds out is the one case where the bound is longer. A harmful periodic damage aura that does not end by itself
(King Dred's bite in Drak'Tharon Keep runs until the target is at full health) takes a tank from half health to nothing in
under half a minute, and a party that walks on at the end of the rest leaves the healer following instead of healing. While a
member is below 50 % out of combat with such an aura that takes at least 1 % of its maximum health per second, and a healer is
alive, within 40 yards and has mana, the pause is held for `HeroicRestBleedSeconds` (60 by default) from the end of the fight
instead of `HeroicRestSeconds`; once begun it goes on up to full health while the aura is on, since the bleed does not stop at half health nor at the healer's own 85 %. With `HeroicRestSeconds` 0 there is no rest and no such hold. A
weak poison or disease takes less than that per second and is no such aura. The bound is its own: a member that is not healed
by then is not waited for any longer. Nothing is done to a member's food or its standing: the module only waits.

A `heal_probe` event is the diagnostic of the same case: a member that has stood below 50 % out of combat for 5 seconds with a
healer within 40 yards and no fight on is written up every 1.5 seconds at most (the world thread's guard pass, which runs every 2 seconds, in heroic and normal dungeons alike), at most 20 times per run for a member that bleeds and 5 for any other, with what the core and the AI
of the member and of each healer say (combat flag, stand state, movement, cast, health gained, the AI's engine, its last action
and how long ago, the member its own heal value names, and whether its heal could be cast now). It decides nothing. Its note of
the last action is one small listener that the engine of a probed bot carries until its AI is gone; the registry that finds it is
under a mutex and the listener takes its own entry out when it is deleted.

Before a pull the target plan takes every hostile within 20 yards of the row's lead, and a boss ranks first. A boss that
stands near a pack is therefore left out of the scan of every row that is not a boss row: a creature the module ranks as a
boss, or the entry of a boss row of the route, is no pull target, no mark and no plan candidate for a pack row, so the pull
controller takes the pack's own members instead (Azjol-Nerub's Krik'thir stands 18 yards from the watcher group before him).
It stays in the scan when the row is about that very creature (an event or stand-spot row on its entry) and when it already
fights the party. Boss rows and the fight scan, once the leader is in combat, are unchanged.

A pull waits for patrols to pass and for the party to stand still, each
wait bounded. A fight that does not start, or a pack
that resets too often, is a failed attempt; when attempts run out the objective policy decides.

A bear tank is brought into its form before the ranged order. mod-playerbots' druid pull casts Faerie Fire (Feral)
(Growl where that is not learned yet) from a bear form, and its own step into the form is "dire bear form", learned at
level 40, which fails below that and is useless in the form, so a bear out of its form received the order and cast
nothing until the try timed out. The controller now shifts the leader into the best bear form it knows (Dire Bear
Form, else Bear Form) with its own cast on the pass that gives the order, and gives the order once the leader is in
the form; a shift that does not happen (no mana, mounted, silenced) is given up after 4 seconds (or half of
`PullInitiateTimeoutSeconds` if that is shorter) and the order goes out as it did before. The `pull_start` detail
has `form=` for a bear tank: `in` (was in a form), `shifted`, `failed` (the wait ran out) or `none` (no form
learned). A warrior with a bow, a gun or a crossbow is given the range of its shot before the order (`ShotRangeDue`), since
mod-playerbots looks it up by a spell name no character knows and falls back to 5 yards. A bear tank without Faerie Fire (Feral) (learned at 18) has no ranged pull and is sent in with the attack
order; a stand spot row is still pulled by the ranged order, which is its only way. Other classes' pulls are not
changed.

### Before the pull

`DungeonPrePull.h` (pure) and `DungeonPrePullLive.cpp` (the world side) take one decision just before a pull order is
given (`AiPlayerbot.DungeonLead.PrePull`, heroic dungeons by default). Where it runs:

- **A row's pull** (`DungeonPullController::Update`): where the old patrol wait is decided, once the leader is in
  range, the party is ready and nothing rests. A `wait` is the existing `WaitingPatrol` state with its own clock; a
  `back` keeps the state `Approaching` while the route walk goes to the spot (`StopForPull` and the walk ask
  `DungeonPrePull::Live::BackSpot`), and the pass that follows decides again from the new position. A row with a stand
  spot is never moved.
- **The leader's own attack** (`DungeonLeadAttackAnythingAction`, before `TryOwnRangedPull`, also with
  `OwnRangedPull` 0): trash that no row names. Only the count and the wait are made there: moving the leader from
  inside a grind action would fight the walk of the route, so no other spot is looked for.

The facts are read only when a pull is about to be ordered, at most once a second per leader, from one search of the
creatures within 45 yards of the pull target (no path search per creature: one path query for each of at most three
candidate spots, and only when a `back` would be used). What counts is what the core asks of a creature. A pack is the
row's own units plus the chain of creatures that a call for help would take, within 10 yards of each other (the
same faction, one that answers calls, `Creature::CanAssistTo`; units of one formation). A joiner is a creature
outside it that either starts an attack (`Creature::CanStartAttack`: hostile to the leader and not neutral, react
state aggressive, not held (stunned, confused, fleeing, evading), within 3 yards of height unless it flies, its
detection range `Creature::GetAggroRange` with the server's aggro rate plus a slack reaches the spot, and it
sees it), or answers a call (the same faction as a unit of the pack or of a joiner, one that answers calls, within
10 yards of it and in sight of it; three links at most; a creature that does not call for help brings nobody), or
is a patrol whose way within the next 8 seconds comes within the reach of either test. The way of a patrol is read
from its waypoint path once (the nodes after the one it passed last, their delays and speeds; a follower of a
formation walks its leader's way); where the path cannot be read, only a patrol that stands within 10 yards plus
its walk of a unit of the pack and sees it counts. When the pull target is itself a patrol, a creature that stands
still beside its way is no part of the pack, unless it is of its formation or of the row: it is a patrol joiner when
the patrol is within 10 yards of it at the time the shot lands (2 to 4 seconds ahead), and the wait lets the patrol
walk on to where it is alone. A patrol that is pulled from a stand spot and will be out of the pull range at any time
from the order to the hit is waited for in the same way (`leaving`): the leader would follow it off the spot, into what
the patrol passes. Otherwise the decision acts when at least one creature would join and
pack plus joiners is above `PrePullMaxUnits`; a pack above it on its own is pulled as before (that is for crowd
control).

Another spot (`back`) is a point on a ring of 6, 12 and at most 18 yards around the leader that is within the pull
range of the target and in sight of it, out of every creature's reach with the slack (the pack's units
included), not nearer to the pack than the leader stands now, with nothing that would join from it. The
straight way to it and the path the navigation mesh gives (at most three paths are asked for) both stay out of
reach, apart from the band of slack the leader stands in already, and a path through a closed door is refused.
Spots on the side the party stands on and the nearer ones come first.

It never stalls a run and never fails or skips a row: the wait for a patrol ends at `PrePullWaitMaxSeconds`, the
walk to another spot ends at the spot, at 15 seconds or at `PrePullBackMaxYards`, a row is moved once per round, and
the whole decision of a row ends `PrePullBudgetSeconds` after its first wait or walk (not its first pass); the
walk has a clock of its own that ends it where the route walk does not ask; the end of any bound is the pull order
as it would be given without the decision. A row's decision is made once per round: a pull that failed is a new
round, with its own clocks and its own record. The leader's own attack is one decision while its calls follow
within a few seconds of each other, whatever the target. A real player of the party who is in combat or stands nearer
the target than the leader, a member who gets into a fight and the leader's own combat end it at once. With
`PrePull` 0 nothing of it runs. The record is the `pre_pull` event (`docs/telemetry-schema-v2.md`), and `pull_start`
carries `predicted_joiners`.

### Boss cast cones

Some boss casts hit a cone in front of the boss and take their targets when the cast ends. The module
knows two bosses (the spell ids and the maps are `DungeonLeadKernel::kNamedCones`): Utgarde Keep's Ingvar with Smash
and, in his second form, Dark Smash, a 3.75 s cast, and Azjol-Nerub's Anub'arak with Pound, a 3.2 s cast at a 120
degree cone of 15 yd that stuns and, on heroic, kills everyone but the tank in one hit. The core takes the targets inside the cone and also inside a ring of
about 2 yd around the caster's centre, whichever way they face. A bot that stands where a melee bot stands
(1-1.5 yd from the centre) is in the ring. mod-playerbots' own Ingvar dodge covers the tank only and ends 2 yd
behind the boss, on the ring's edge; its Pound dodge sends every bot in front of the boss through it, which is too far
for a healer who stands 14 yd away.

`AiPlayerbot.DungeonLead.ConeDodge` puts the `dungeon lead dodge` combat strategy on every bot of a
session. It reads the boss's cast in the bot's own AI tick (the guard pass is ~2 s wide, the cast 3.75 s), and
the read is cheap in a dungeon without such a cast: the switch, the bot's state and the map are asked first, and
a dungeon whose map has no named cast stops there. On a map that has one, the caster is looked for among the
units the bot, or else a member of its group, is in combat with (their combat references), never by a search of
the surrounding grid. One reader per bot serves the action and the multiplier, and re-reads at most every
100 ms. A real player's character with bot AI and a simulated player are never acted for.

The zone to leave is the cone, widened by a margin and at least 120 degrees wide, to the spell's radius plus 3 yd,
together with a ring of 3 yd. A member in the zone that can walk (not rooted, stunned, feared, charmed, in a
vehicle, jumping, knocked back or charging) walks to the nearest open spot outside it
(`DungeonLeadKernel::DecideConeAct`, `ConeDodgeCandidates`), around the boss at its own distance or straight back out of
reach: the spot has ground, the navmesh way to it is not
much longer than the straight line. A channel is ended first, because a walk order given to a channelling bot
is held up and would count as sent. While the cast runs a multiplier keeps every other movement, a jump or
charge to the target (by action name) and, while it is in the zone or walking, every spell with a cast time away from the member, so nothing brings it
back into the zone or stops the walk; it also sets aside mod-playerbots' Ingvar and Pound dodges by action name. A
member that no open spot was found for twice, or that is still in the zone after three walk orders, is given up on
(`ConeGivenUp`): nothing is kept from it any more. When the cast ends the bot's other actions and the formation
take over again, which is the walk back.

A bot that is in the middle of a cast with a cast time never reaches its engine (mod-playerbots' tick waits for
the cast), so the engine cannot stop it. A spell hook does it when the boss starts the cast: it runs on the map
thread that updates the boss, which is the thread of every bot on that map, and for each session bot that is in
the zone, able to walk and in the middle of a cast or channel it calls `RequestSpellInterrupt`, which only sets
the bot's flag for its next tick (mod-playerbots' own encounter scripts use it the same way). A cast a member
starts after that is held back by the multiplier once the member is seen in the zone; one started in the one tick
before that is not.

Threads: the cast is read and the walk ordered in the bot's own AI tick (a map thread); the only
state shared with other threads is a per-member record under a lock, which the world thread turns into the
`cone_dodge` events after the map updates (a record whose bot has not been seen for 12 s is closed out there
too, which is how a member that died is written). A dungeon without such a cast reads nothing and decides nothing.

#### Ground hazards

The same strategy walks a member out of the circle around a creature that stands on the ground and hurts everyone
in it: in Utgarde Keep, the axe Ingvar throws in his second form is a dummy creature (entry 23997) that runs to a
random party member and for about 11.5 s (ten seconds standing, then its way back) hits everyone within 5 yd of it every second. It is no aura on the member,
so mod-playerbots' `avoid aoe` does not see it. The creatures are a table (`DungeonLeadKernel::kHazardCreatures`:
entry, map, damage radius), and a creature hook (`AllCreatureScript`) keeps the few of them that are in the world, so
the bot's tick finds them in a short list under a lock instead of searching the grid; with none on the ground the
read costs one atomic load. The zone to leave is a circle of the damage radius plus 2 yd: around the place the
creature runs to while it is on its way (the member it was thrown at does not have to wait for it to arrive), around
the creature itself once it stands. When it moves again after it has stood (its charge back to the boss, which the zone
would follow into the boss's own area), it is no hazard any more. What is not covered: the line it runs along on its way
out is no zone and a member on that line is not moved for it (it is crossed at about 20 yd/s, one damage tick at most);
spots clear of the line are only tried first. A member at the boss can take the hazard's last tick while it is on its way back
(it lasts until it is picked up, about 1.5 s after the charge starts); that is kept rather than walking the party off
the boss.

The second entry is the Corrupted Nova Totem of Mennu in the Slave Pens (18179, 15 yd, heroic 20 yd). It does no damage while it stands:
it goes off once, when it is killed or after a while (5 s, heroic 15 s), so it is marked `bursts` in the table. The members
leave its circle like any other, and `DungeonTargetManager` leaves a creature that bursts out of the target plan while a
living member other than a tank stands within its radius and 1 yd (`DungeonLeadKernel::BurstHoldsTarget`). Once they are out
the plan takes it again, and the tank or a ranged member sets it off.

The walk is the cone dodge's: `DodgeCandidates` offers spots on rings just beyond the zone's edge, nearest first,
outside the zone, the boss's ring and the cone zone of a cast in progress; the same ground, navmesh-way and walk-order
tests choose the spot, and the same three orders and two failed searches give a member up. A cone dodge's own spot is
never one inside a hazard zone. A member just outside the zone (2 yd) keeps its place: the multiplier keeps movement
and charges from it for as long as the creature lasts (a cast with a cast time is not kept, the hazard lasts about
11.5 s). A tank keeps the boss on it, so it only walks to a spot within the boss's melee reach and two steps of it
(`HazardTankReachYd`); with no such spot, or no known boss, it finds none, and after two failed searches it is the class AI's again (a tank
that left the boss's reach would leave the boss to the others). A member that is in the middle of a cast reaches its engine only
when the cast is over; the creature needs a moment to run to its place, and a spell hook like the cone's is not used.

Each creature a bot of a session saw is one `ground_hazard` event, written by the world thread when it leaves the world:
the member it was thrown at, when that member left the zone and whether before the creature stood, how many members
and how long (summed over members) were seen inside the damage radius while it stood, the walk orders and the members
no spot was found for. The time inside is read from the members' own ticks, so it is an estimate of the damage ticks
taken, not a count of them.

### Scripted boss pairs that stop half way

Scarlet Commander Mograine and High Inquisitor Whitemane (Scarlet Monastery Cathedral) are two SmartAI
creatures whose encounter is a chain of steps in `smart_scripts`. Mograine sets a floor of 1 health
whenever he enters combat (SmartAI clamps every hit at it), and at 1 % health his not-repeatable step
makes him feign death (unattackable, passive, evade disabled) and calls Whitemane; she sleeps at half
health, wakes, and resurrects him; his "reached point 1" step lifts the floor, removes the not-selectable
flag and sends him back into the fight. Two states are seen in which a step never comes and the party
can do nothing about it:

- Mograine stays unattackable and Whitemane stays alive at almost no health, without a victim and
  casting nothing: her resurrection never started.
- After a wipe the encounter did not reset: his feigned death is spent (it runs once until the script is
  reset), his floor is set again by the new fight, and no Whitemane fights on (dead, or not in the fight).
  He is attackable at 1 health and cannot die, whatever the party does.

`DungeonLeadKernel::DecideScriptStall` decides from what the world shows and from how long it has lasted,
with bounds clear of what the script itself takes (a fake death lasts up to about 95 s, her sleep about
10 s, the floor is never seen outside the stall): Mograine unattackable for 100 s with the helper idle
(alive, at or below half health, no victim, not casting) for 30 s, or Mograine attackable at his floor for
45 s with no Whitemane in the fight (180 s whatever she does). The remedy is the script's own step, sent
again from the guard pass (the world thread, after the map updates joined, so no race with the creatures'
own update): Whitemane's data message 1/1 (the one her sleep step sends herself), or Mograine's movement
event "reached point 1", whose rows lift the floor. His one fake death is already spent then, so this only lets him die: the second state has no other
way to a regular end, the party kills him by damage (loot and kill credit as in any fight), and the first
state continues with Whitemane's own resurrection. At most twice a fight, 30 s apart, and six times a run;
only for a boss of `kScriptStallCases` (one entry) in a Dungeon Lead session, and
`AiPlayerbot.DungeonLead.EncounterNudge` = 0 turns it off. `encounter_nudge` and
`encounter_nudge_result` write what was seen and whether the state ended.

The watch runs on the fight record of the boss. After a wipe the party can come back and be in combat
with Whitemane alone, hurt and with no victim: no unit attacks a party member, so no fight opens and no
record holds Mograine. For that case the same clocks and the same decision run on a record of their own
(`DungeonLeadState::scriptPair`, `ScriptPairWatchedOutsideFight`) while the party is in combat, no fight
record holds the boss and the case's map is the current one; the boss is looked for within
`kScriptPairSeekYd` of the leader. The clocks stop when the party is not in combat, and the record starts
again when a fight record takes over or the party leaves combat or the map, with no result pending; the cap of
two acts counts per combat episode there. An act whose result is still pending when the party leaves the map is
written as unresolved. The events are the same, with `in_fight` false.

### Crowd control that goes with the pull

With `AiPlayerbot.DungeonLead.CcOpen` the module plans the crowd control of a pack when the pull is ordered
(`DungeonCcOpen.cpp`, the decisions in `DungeonLeadKernel::PlanCcOrders` and the functions around it). Three rules
decide how far a plan reaches:

- **The pack is counted with the target's chain.** A pack row's plan and its Sap and trap openers take the units the row's
  sighting names and the unengaged hostile creatures around the pulled unit (`RowPackUnits` in the pull controller, the
  same chain the leader's own pull uses, merged by `CcMergePack`), so that a row that names one unit still has its pack.
  Only units linked to the target count: in its formation, or spawned within 12 yards of its home and not on a waypoint path
  (a patrol is no part of the pack). A still group that spawns next to the pack cannot be told apart without spawn group
  data, which the creatures do not carry. The chain is looked at only where a crowd control setting needs it. The plan needs
  three units (`kCcOpenMinPack`).
- **An offer is what the member has, not where it stands.** `JudgeCcOffer` says whether a member can hold a unit with a
  kind: the spell is known, it is off cooldown, the mana is there, the unit's creature type is one the spell hits
  (`CcKindHitsType`, for every kind and every offer) and the unit is not immune to it. The kinds are Polymorph, Shackle
  Undead, Hibernate, Banish, Repentance and Hex (a shaman of level 80, humanoids and beasts); the trap and Sap are the
  openings of a pull. Range and line of sight are not part of it: the cast waits for the pull to take effect, and a caster
  that is out of range for 3 seconds (`kCcOutOfRangeGiveUpMs`) gives the order up and the backup is called. A member that
  makes no offer is written in the plan record's `refused` list with the reason of its nearest try (`CcRefusal`,
  `CcNearerRefusal`). Where a member stands decides only who is the primary: the units are shared out as before (the
  kind the pack plan names, then the member that can hold the fewest units), and afterwards a unit's primary that is out of
  range or sight (`CcOffer::inRange`) hands the hold to its backup when that one is in reach. So reach never takes a member
  from a unit that nobody else can hold.
- **A fight that no pull plan covers** (the tank's own attack, a walk up to a stand spot, a patrol) is planned for once,
  behind `AiPlayerbot.DungeonLead.CcInFight` (default off). the guard pass (world thread) gives the creatures that attack
  the party to `CcOpen::PlanInFight` right after the target plan was updated, so that the skull and the cross of that pass are
  known; `DecideCcInFight` says to plan when the setting covers the
  dungeon, no boss is among the units, no pull plan was made for the fight (`CcPlanCoversFight`) and no order or marker of
  the group lives, and the fight has three units (the attackers and the creatures in combat within 12 yards of the one
  nearest the leader) within 8 seconds of its first sighting. The plan is the pull plan's, with a different candidate rule:
  a unit that the party has hit (`CcUnitHit`), the tank's victim, the skull and the cross are never held, and neither is a
  unit that a hold is on or being cast at (what the class AI placed is left alone). The orders need no pull to take effect,
  and Sap and the trap are not offered. While the plan is awaited (`CcInFightPending`: covered, not yet made, within the
  window, no boss, no pull plan) the target plan puts up no moon of its own, so that the in-fight plan decides alone; when it
  made no order, or the window is over, the old moon follows as before.
- **The units that join a fight** are planned for behind `AiPlayerbot.DungeonLead.CcExtras` (default on, any dungeon,
  whatever `CcOpen` and `CcHold` cover). The guard pass asks the extra pack tracker
  (`DungeonExtraPack::Tracker::RoleOf`) about each unit that attacks the party: the units of the chain of home positions that
  starts at the opener are the pulled pack, however staggered their aggro is, and need no pull plan to be told; a unit the
  tracker judged a joiner that passes `CcExtraEligible` (alive, in combat, not hit, no boss, no pet or totem, not a summoned
  unit, not planned for before) is an extra, and
  `DecideCcExtras` plans when three or more units fight and no boss is among them. `CcOpen::Plan` runs in its extra
  mode: only the extras are candidates (`CcCandidate::excluded` for the rest), a unit the threat table marks as a
  summoner goes first (`CcCandidate::summoner`), the need of the pull's plan does not apply, a member that holds a unit
  already is skipped (`CcRefusal::Busy`), and what lives is neither closed nor undone. What a member's spell can hold
  is the plan's own check (the kind's creature types, `IsImmunedToSpell`), so a unit that nothing of the party's can touch
  gets no order. The target plan's single moon asks the same of the class AI's crowd control spells
  (`DungeonLeadKernel::CcKindOfSpellName`, immunities) and leaves a summoned unit alone. While the extra plan's orders live,
  `CcHold` keeps the party away from the units they hold, in any dungeon.
  The order's caster is walked into reach (`AiPlayerbot.DungeonLead.CcExtrasApproach`): a free caster that is out of range or
  sight of its unit is sent toward it by `MoveExact` (`CcApproachStandOffYd`), a caster that only moves is stopped so that a
  spell with a cast time can start, and the order's give-up time is counted from when the free caster was first blocked
  (`CcStepFacts::msBlocked`, `kCcExtraGiveUpMs`). A druid's Entangling Roots is a kind of these orders (`CcKind::Roots`,
  `AiPlayerbot.DungeonLead.CcExtrasRoots`) for units that are no casters.
- **The flee guard** (`AiPlayerbot.DungeonLead.FleeGuard`, default on, `DungeonFleeGuard`): `FleeGuardActive` is true for a
  unit that runs for help (unit state or assistance movement) with 15 % of its health or less while it and the party fight.
  The target manager makes it a kill target up to the fight radius (`FleeGuardIsTarget`) and not a crowd control hold even
  when a root is on it; the leader's leash multiplier does not let the tank's reach actions through while another enemy is on
  the party (`LeashFacts::holdPosition`, `FleeGuardHoldsTank`); the party's bots run `FleeGuard::Step` from the crowd
  control cast action when they are no tank and no healer: the first spell of a short list of class AI spell names whose
  effects are a root or a snare by the core's data (`JudgeFleeHold`: not immune, off cooldown, mana, range and sight),
  one cast per unit from the whole party in 3 seconds. Melee damage dealers follow the kill order as before.
  The list has the single-target roots and snares (Entangling Roots, Concussive Shot, Frost Shock, Chains of Ice, Curse of
  Exhaustion, Hamstring, Wing Clip) and, behind `FleeGuardArea`, the area ones (Frost Nova, Piercing Howl: the spell data
  says they hit an area around the caster; `FleeAreaHoldOk` wants the unit inside the radius and, for a spell with damage,
  no held unit in it). The reach is judged in the step itself (range plus both combat reaches, sight): the class AI's "can
  cast" answers yes to a unit out of range. The records go through the leader's AI, because a session's telemetry is the
  leader's and a member has none: `what=hold` when the cast was made (`area` says whether it was around the caster) and
  `what=hold_result` once the root or snare of that caster is on the unit or 2.5 seconds have passed (`landed`, `result`
  `landed`, `immune` or `resisted_or_missed`, `ms`).

### Interrupts

With `AiPlayerbot.DungeonLead.Interrupts` (every dungeon by default) the module assigns the party's interrupts
(`DungeonInterrupts`; the decisions are pure functions in the kernel, `InterruptDanger`, `PickInterrupters`,
`DecideIntStep`, `StockInterruptVetoed`). mod-playerbots is not changed: the module is one more strategy
("dungeon lead interrupt") whose default action is above the class AI's interrupt actions, and a multiplier.

- Only enemies that are fighting the party (in the bot's `attackers`, in combat and not held) are looked at, and
  only a cast whose cast bar is still running (or a channel).
- How dangerous a cast is is judged once per cast, in one function (`InterruptDanger`, fed effect by effect by
  `AddIntEffect`): a heal of the enemy (also a leech, a heal over time, a shield), a hold of a member = dangerous; a big
  hit (30 % of the median member's health) or an area hit = damage; a small hit and a slow = minor. An effect that
  is not known (a trigger spell, a missile, a dummy or script effect, a ground area, a summon, an enrage, any other
  aura) counts as damage, so no cast is minor by lack of knowledge. A minor cast is interrupted only while two
  interrupts are ready. The generated threat table will replace this function.
- Who can act is one check (`CanActNow`) used for naming the first member, the backup, the tick of each member and the
  veto of the class AI: the cast can be stopped by that spell, the member is alive, not controlled, not the only
  healer while a member is below the heal threshold, not casting (the autorepeat Auto Shot or a wand does not count),
  the unit is not immune, the cost is paid (energy, rage, runic power, mana), and the core's own cast check passes
  (spell known, cooldown, global cooldown, range - a melee spell by both combat reaches, not a fixed number of yards
  -, line of sight, stance, weapon, combo points, silenced or stunned caster). Facing is left to the cast, which turns
  the member.
- A cast is judged again with every look (at most every 100 ms) until the members have cast, so a member that was busy
  or on cooldown at first sight is named as soon as it is ready and a name that cannot act is replaced at once; after
  the first member has cast, the backup is chosen again from who can act. A look at the same spell is the same cast
  when it is due to end at the same time (the look's time plus the time left, within a jitter of 300 ms), however
  long the unit was not looked at; a cast of the same spell again ends later and is a new cast. A record
  is closed when the unit was seen not to cast the spell any more (and no longer after a gap of 700 ms), or 700 ms
  after the cast was due to end if nothing was seen of it, so that one cast is one record.
- The members are ranked for a cast in this order: a tank last (only when no other member can act it is named: its
  kick costs a global cooldown and rage, and it holds the threat; another member's stun for a dangerous cast also
  comes before its interrupt), a ranged member first for a caster away from the tank's target, a long cooldown last
  unless the cast is dangerous, the member that has waited longest.
- What stops a cast (core: `Spell::EffectInterruptCast`, `AuraEffect::HandleAuraModSilence`): an interrupt effect only
  a cast that has the silence prevention type and the interrupt flag; a silence aura a cast of the silence prevention
  type; a stun every cast. A cast nothing but a stun can stop is judged only when it is dangerous.
- Nobody moves for an interrupt: only members in reach from where they stand are candidates, so a melee member
  never runs off the tank's target for a kick. A caster away from the tank's target goes to a ranged member first;
  then the rotation (the member that has not used its interrupt for the longest, a long cooldown last unless the cast
  is dangerous). A stun is the fallback for a dangerous cast.
- The class AI's own interrupt actions (the base spells, their "on enemy healer" variants and the warlock's
  "spell lock") are kept from acting only while the module has an order out for the cast (a named member can act),
  for a stun on a cast that is not dangerous (the stun is kept for what follows), and for a cast the action cannot
  stop (a kick on a cast without the interrupt flag, a spell already on its way). Otherwise the class AI stays the
  fallback: a cast the module leaves alone (a minor cast with no second interrupt ready) is the class AI's interrupt
  spell's to answer - the module either acts or lets it act.
- A minor cast that is left alone for lack of a second interrupt must not be one that kills often: a spell that was
  completed shortly before a member's death far more often than the others can be raised to damage with the threat
  table's `damage=` override fact (the letter D of the spell, `docs/threat-table.md`), and so is answered with one
  interrupt ready. The table decides the danger only where `AiPlayerbot.DungeonLead.ThreatTable` covers the dungeon.
- A bot never sends a kick at a cast that has ended: the cast is read again in the tick that casts, and a cast with
  less than 350 ms left is left alone. The exception is a cast that must be stopped (`IntMustStop`, today every
  dangerous cast; a list of the casts that matter replaces that one function): a member whose spell has no cast time
  and who is standing, in reach and facing the unit casts down to 120 ms left (`kIntInstantMinRemainingMs`), in the
  same pass as the look - 0.5 s casts are over before 350 ms are left. A member that must walk, turn or stand up
  first keeps the 350 ms guard. A cast that ended with time left and no cast of the module's is recorded as
  `stopped_other` (the end was seen: a real player's interrupt, the class AI's, a stun), `ended_unseen` (nothing was
  seen of its end), `held` or `unit_gone`. The record also says why each other bot of the party was no candidate
  (`refused`: cooldown, gcd, casting, out_of_range, no_los, dead, cc, no_spell, ...) and whether the cast can be
  stopped by anything but a stun (`kickable`).
- A member that casts a spell of its own does not reach its engine, so it was never named while it cast. For a cast
  that must be stopped (`IntMustStop`: today a dangerous cast, not a damage cast) it is a candidate after every
  member that is ready as it is - a ready stun or a ready tank too (`IntCandidate::busy`; never the backup, never after
  anybody has cast): the module
  asks its bot to cancel the running cast (`RequestSpellInterrupt`, as the cone dodge does), and the member casts
  its interrupt at a later tick: the bot's tick takes the request, the one after casts, so the enemy's cast must last
  for two ticks of that bot (`IntSlowStepFits`: twice its react delay and 250 ms). The cancel gives the global
  cooldown of the cast back (`IntOwnCastHoldsGcd`). A channel is never cancelled (it keeps its global cooldown), nor a
  crowd control on an enemy (Cyclone too), a resurrection or a summon.
  Once per cast of the enemy (`IntCancelFacts::used`); a heal of the member (a heal effect or a heal over time) on
  someone below 70 % health (`kIntSafeHealPct`; the lowest member when it heals no one in particular) is never
  cancelled. The record has `own_cast_cancelled`.
- The backup used to act only after the first member had cast (and 500 ms later), or when the first member could not
  act - and a first member that cannot act is replaced at the next look anyway - so a named member that could act
  and did not (its tick came late, it had to turn) was waited for until it was passed over after 500 ms, longer than a
  0.5 s cast. For a cast that must be stopped (`IntMustStop`) the backup now casts when the first member has not cast
  `kIntNamedGraceMs` (150 ms) after it was named, and the first member then leaves the cast alone for
  `kIntBackupAfterMs` (`backupCast`); a first member is passed over after `kIntLateMustStopMs` (250 ms) once it has
  had a tick since it was named (a member acts only at its own tick, some hundred milliseconds apart: the bot's last
  tick that reached the step is kept, `IntTickedSince`), or after a second with no tick at all. Other casts keep the old bounds.
- A warrior that is not a tank and stands in the wrong stance for Pummel (spell data: Pummel needs the Berserker
  stance, stance mask 0x40000; Shield Bash needs a shield and the Battle or Defensive stance, mask 0x30000; the
  stance spells cost no rage, have no global cooldown and a cooldown of 1 s) may change to the Berserker stance for a
  cast that must be stopped (`IntMustStop`): the core refuses Pummel for the stance before it looks at the range, so
  the module checks the cooldowns, the melee reach and the line of sight itself, and the rage the change leaves
  (`AuraEffect::HandleAuraModShapeshift` keeps the rage the warrior spells with icon 139 give, Stance Mastery and
  Tactical Mastery) has to pay for Pummel (`IntMaySwapStance`). Every option of the warrior is tried as it is first
  (Concussion Blow, Shield Bash with a shield); the change is made only when none works, only when the refusal really
  is the stance (the stance it stands in is not one Pummel allows), never out of the Defensive stance, and for a cast
  that lasts two ticks of the bot (`IntSlowStepFits`). The step that changes the stance is the member's order; the
  Pummel follows at a later tick. Once per cast of the enemy, never the backup, ranked after every member that is
  ready as it is (a stun or a tank too). The record has `stance_changed`.
- The strategy and the veto act only in a session of the module, in a dungeon the setting covers (the leader's
  session, for a follower too): a bot that kept the strategy after its session ended does nothing.
- A named member that does not act within half a second is passed over for the rest of the cast (the next is named, the
  class AI is free again). A member that was passed over is the last resort: it is named again when no other candidate is
  left, and it does not hold the class AI off.

The interrupts and stuns of the classes (3.3.5 spell data; only what stops a cast is used):

| Class | Spell (id) | Learned | Stops by | Reach, cost, needs |
|---|---|---|---|---|
| Warrior | Pummel (6552) | level 38 | interrupt | melee, 10 rage, Berserker Stance |
| Warrior | Shield Bash (72) | level 12 | interrupt | melee, 10 rage, Battle or Defensive Stance, a shield |
| Warrior | Concussion Blow (12809) | Protection talent | stun | melee, 30 s cooldown |
| Rogue | Kick (1766) | level 12 | interrupt | melee, 25 energy |
| Rogue | Kidney Shot (408) | level 30 | stun | melee, 25 energy, combo points |
| Mage | Counterspell (2139) | level 24 | interrupt | 30 yd |
| Shaman | Wind Shear (57994) | level 16 | interrupt | 25 yd, 6 s cooldown |
| Death Knight | Mind Freeze (47528) | level 57 | interrupt | 5 yd (melee), 20 runic power |
| Death Knight | Strangulate (47476) | level 59 | silence | 30 yd, 120 s cooldown |
| Priest | Silence (15487) | Shadow talent | silence | 30 yd, 45 s cooldown |
| Hunter | Silencing Shot (34490) | Marksmanship talent | silence | 35 yd, 20 s cooldown, a ranged weapon |
| Paladin | Hammer of Justice (853) | level 8 | stun | 10 yd |
| Druid | Bash (5211) | level 14 | stun | melee, bear form only |
| Druid | Feral Charge - Bear (16979) | when known | interrupt (triggers 19675, an interrupt effect; immunity is read from the triggered spell) | 8 to 25 yd, 15 s cooldown, 5 rage, bear form; the bear runs to the unit, so only for a cast that must be stopped, never with a hostile that is not fighting yet within 15 yd of the unit, never as a member that acts at once (the interrupt is read at the charge's end: the backup waits a second longer) |
| Warlock | Spell Lock (19244, 19647), the felhunter's | level 36, 52 | interrupt | 30 yd, cast by the pet |

Not used: Earth Shock (no interrupt effect in 3.3.5), Avenger's Shield (a daze), Repentance (an incapacitate that
breaks on the first damage, so it stops one cast and the unit is free again), Intercept (not an interrupt), Death Coil of
the warlock (a horror: the unit runs off into other packs), the ghoul's Gnaw (the pet and its form are not known to be
there). Spell Lock is ordered the way mod-playerbots' own raid code
orders it (`Pet::CastSpell` on the target), so mod-playerbots stays as it is; the stock "spell lock" action is
vetoed like the other interrupts.

#### The must-kick list

With `AiPlayerbot.DungeonLead.KickList` (every dungeon by default; it needs `Interrupts` and, for the lists, `ThreatTable`)
the interrupts are spent on the casts that matter instead of every dangerous one. The decision is one pure function,
`JudgeKick` (kernel; `KickFactsOf` reads the unit's row and boss plan), asked once per new cast in `Judge`:

- A cast whose spell is in the unit's list (its row's `kick`, spell ids of the row's own mode, or its boss plan's
  interrupt list) is `listed`: ordered, and judged as dangerous whatever the runtime judgement says, so it gets the
  must-stop treatment (`IntMustStop`: the shorter minimum time left, the own cast a member cancels, the stun as the
  fallback). A listed cast that only a stun can stop (no interrupt flag, or a prevention type other than silence) is still
  ordered: the list is the decision, the stun is the answer.
- A unit that has a list (ids, or `kick=none`, or a boss plan list) gets no order for any other cast: the record is
  `worthless` (not judged, no member named, no backup), so the class AI's own interrupt actions are not vetoed for it. A
  `kick=none` unit is one nothing can stop (no cast of it has an interrupt flag, or it is immune to it) or whose casts are left to the
  class AI.
- A unit with no list, and a unit without a row, falls back to the danger 3 rule of before, kept to the casts that cannot do
  harm by being stopped (`kKickFallbackMinCastMs`): the runtime judgement must call the cast dangerous (a heal, control of
  the party, a silence, a mana burn), an interrupt or a silence must be able to stop it (a stun-only cast is no order
  without a list), the cast time must be a second or more (a half second cast is over before an answer lands), and the unit
  must not be weak. A big hit or an area hit without a list is no order: the lists name those that matter.
- With the key at 0, or in a dungeon it does not cover, every cast is judged as before (`off`). With the threat table off
  the fallback alone decides.

The list is data: `kick=` on a unit line of `data/threat_overrides/*.tsv`, one spell per unit as a rule, chosen in the order
heal of others, hold of the party or mana burn, big area hit, big single hit, summon (`docs/threat-table.md`). The event
`interrupt` says `kick` (`listed`, `fallback`, `off`).

#### The need for crowd control

With `AiPlayerbot.DungeonLead.CcNeed` (every dungeon by default) the crowd control plan of a pull is a gate before it is a
choice of units: `CcNeedHolds` (kernel) says how many holds the group needs, and `PlanCcOrders` makes no more than that
(`holdCap`; the units a real player's marker holds count toward it, a backup is no extra hold). The data comes first: the
pack plan of the table that fits the group (every entry present and at least `min_units` living units, since a plan's entries
are a set and a count is no part of it) says `holds` (0 to 2) or, without it, the length of its hold list. A group that no
plan speaks for is judged by size: five or more strong units (elite, not weak by the table, not a boss) get two holds;
three or four units none, because a hold there is justified only for a named pack (the groups of that size that hurt are in
the data); one or two never. A group with a boss keeps the boss plan and is not capped. A group that needs no hold gets no
plan at all (`why=no_need`), no marker for a real player and no Sap or trap opening; the older single moon (`MarkCc`) is put
on no new unit (`PickTargetPlan` with `newCc` false; a moon that is up stays), so that the two ways to hold a unit agree.

### Objectives and route progress

Each route row has a kind (`boss`, `required`, `optional`, `door`, `use`, `talk`, `event`, ...) and
from it a requirement:

- **Boss / Required**: retried for a number of rounds, then the run ends `Partial`. The route never
  advances past them silently.
- **Optional**: skipped after its first failed round, and recorded as skipped; an optional pack that has wiped the party twice is skipped too (the route resumes before it after each wipe, and one more try at a pack that killed the party twice is another wipe towards the limit; the first wipe is tried again, since most are cleared on the next try).

The route ends when no step is left. The leader's walk finds that only while the party is ready to
walk, so the guard pass asks as well: once the last mandatory step is done, the party is not in a fight and
the leader is up, the route ends at once when nothing else is left and nobody is on the way back, three
minutes after the last mandatory step when a bot is still dead or on its way back (or a player is missing), and, with optional steps
left to walk, when the party has been held from walking them for ten minutes in all (they are skipped).
A session nobody holds for a player (a test, the canary, the dungeon queue) is then stopped and a bot
that is still dead comes back on its own (mod-playerbots' release and corpse run, free inside the
dungeon); a session a player started goes on holding and its run back goes on. No bot is moved by the
end (`route_end_early`).

A pack step advances only when its pack is observed cleared, never because the tank reached a
coordinate. A trash row is satisfied by its own group. The group is known dead when a corpse that
spawned at the row, or a remembered kill there, shows it and no unit of the entry that spawned at the
row is alive. Then a living unit of the entry counts for the row only when it spawned within 30 yd
of it or stands at its spot (12 yd), so the leader does not travel to another group of the same entry
and does not pull a patrol of one that comes by. Spawn points are
the static spawn data: a unit's home position moves with patrols and fights. A boss row keeps the
nearest unit of its entry.

Path anchors (`entry = 1`, the GM-only waypoint template) are pure navigation. A chain of them is walked from
the first on, and after a wipe again from the entrance (every anchor before the resume step
is reopened, but not those of a dead end the party is past: where the chain comes back to a spot it passed before,
within 5 yards in the plane and 2 in height, the anchors in between are left out). An anchor
that exists for one place only, such as the way back from a platform that the entrance side never needs, names it
with `near=<x>/<y>/<z>/<r>` in its note: the row is walked only while the leader stands within r yards (3D, 5 to 300)
of the point, and a leader farther away passes it without a visit (nothing is remembered, so a later wipe asks again).
Once the walk to the row has begun it goes on to the end wherever the leader is. The token is for path anchor rows only
(`tools/validate_routes.py` rejects it elsewhere); a malformed token is no zone and the row is walked as any anchor.
One path query is cut at 148 points (about 600 yards of path): a way longer than that needs an anchor every 400 yards
or so, each leg with progress towards its anchor (the walk counts a leg as stuck after `StuckSeconds` without 5 yards
of straight-line gain).

### Combat anchor and leash

Every fight is held around the spot where it started (a boss fight around the boss's home, unless it
grows out of a fight that began farther from it than the boss leash). The anchor is taken again at the
start of each fight, and a fight keeps its own, even when the leader's state leaves and re-enters
combat during it. The tank leaves the anchor only to pick up a mob
that is beating a party member, and then only within `PickupRadius` of it (never less than
`CombatLeashRadius` / `BossLeashRadius`); a lower radius keeps it nearer the fight's spot and out of the
next group. A mob beating another
member who stands within the leash radius of the tank is reachable farther out, up to the pickup
radius plus the leash radius from the anchor; a mob beating the tank itself is judged by its
distance from the anchor alone. Any other target farther
than the leash radius is not chased, and a mob running for help is the party's first kill target only
inside that radius - ranged members finish it, or it comes back. With a lower radius set, casters that
stand off beyond it are left to the party's ranged members. The target plan uses the same bound: a mob the
tank would not pick up is not sent to the party's damage dealers either.

The leash covers the charges of a warrior and a bear as well: their class AI asks for the charge after the run, so a run
the leash set aside was followed by a charge at the same target. In a fight the leader also makes no charge at a unit that
stands where an idle enemy would notice it (`DecideLeaderCharge`, `charge_hold`); it runs there, which gives the unit time
to come.

### Authored jump

Some dungeons have no walkable way on, and the game's own way is a jump. Azjol-Nerub is the one case today: from
the lowest web layer under Hadronox the way to Anub'arak is a jump into the lake 357 yards below, which is deep
water (about 12 yards, and 20 yards from any shore, at the landing). A path anchor row (entry 1) whose note has
`drop=<x>/<y>/<z>` is such a step: the row's own position is the take-off, the token is the landing
(`tools/validate_routes.py`: three numbers in the world, at least 100 yards below the row, within 30 yards of it
sideways). The staged drop's limits (12 or 40 yards of fall, a landing 6 yards away) do not apply to the step, and
nothing of this applies to a row without the token or to any other map.

- The leader walks to the take-off like to any anchor. Reaching it does not finish the step: the party gathers.
  `jump` events (`gather`, `go`, `jump`, `placed`, `passed`, `done`, `not_down`, `finished`) tell each stage.
- Gather: everyone alive that is still above the drop, out of combat, at 80 percent health or better, every bot
  within 8 yards of the take-off and every real player within 30 yards of it. The wait is bounded by 3 minutes (the
  party then goes without who is missing; a fight is always waited out). The leader arrives within 3 yards of the take-off (and nothing starts while it is away from it, nor in mid-air; the 3 minutes count from its return to the edge).
  A leader that a fight pulled away from the edge walks back to it once the fight is over (also during the
  jumps); that walk is bound by the step's walk limit (`StepWalkLimitSeconds`), and the wait at the edge by the
  3 minutes - the gather has no bound of its own besides, so the wait for a real player (the normal 15-minute rule)
  is not cut short. Nothing new starts while the session is paused (`startdungeon pause`), held for its dead
  player, or while its player (the master) is dead, offline or out of the party: no gather ends and no bot is sent,
  the 3 minutes and the turn clock stand still, and jumps already in the air go on (a bot-only session has neither
  a master nor a player hold, so nothing changes for it). Two things do not wait: a master who lies dead below the
  drop (the way to him is the jump), and the leader's turn while a bot that is down is fighting (not while paused). A
  leader that is down or in the air no longer holds the bots above for the player (a pause still does), and the landing is the leader's last good spot from the moment it lands, so the recovery's put-back never takes it up to the ledge. A
  member who eats or drinks is waited for like one not at the edge, within the same 3 minutes. While the start is
  held for the master the recovery sees nothing but his absence (it moves nobody), so the 15-minute rule ends the run
  with his reason rather than the stall watch ending it later. A real player who has already gone down (below the drop, or 15 yards under the take-off within 60 yards
  of it) starts the jump even before the party has gathered: neither his distance nor that of any living member below the
  drop counts for the party's readiness and cohesion (a bot or a player alike), so nothing is "too far" or fragmented; the
  leader and the bots come to the edge (for 30 seconds at most) and follow him.
- When a real player is in the group the leader says in party chat where the way goes: a jump into the lake through
  a hole in the web about 5 by 7 yards beside it, to be hit exactly (water under it is deep and takes no fall damage, but
  the webs and ledges around the hole are deadly and missing it kills); that it stays there until he has jumped and does
  not move him; that the bots follow if he goes first and wait below if they go first. With a real player in the
  party the leader goes last and stays at the take-off, which marks the hole, until he has jumped (or is dead or gone,
  or for 2 minutes after the bots are down, or at once when a bot that is down is fighting). A real player who is the only healer and went down alone is told once per run that the bots come after him. A player who misses and dies is a dead player like any other: the
  bots wait below.
- Go: the bots jump one after another, the tank first, then the others, and the leader last (when it is the tank
  and no real player is in the party it goes first), each after the one before is down (at least 2.5 seconds
  apart; a jumper not down after 20 seconds is put on the landing; one whose turn it is and who is not at the edge is
  passed over after 30 seconds). The jump is a spline to the landing; the core caps a spline at 28 yards a second, so
  357 yards take about 12.8 seconds. In the water no fall damage is taken. The bots' own follow walks a straight
  line to its target, which across the drop is a line through the air, so it is held: the leader's from the gather on
  and while it and a living real player are on different sides of the drop, the others' while the order runs (and the leader is down or in the air) and
  while they and the leader are on different sides (a bot below while the leader walks in from above stays where it is),
  except that a bot still on its way to the edge follows the leader there while the leader is above. The leader reads its
  hold in the follow branch of its own multiplier (a fight does not lift it); the others in the run back strategy's.
  The follow action is only one way a bot follows: the core's own follow movement goes on without it, so a held bot
  that is not in flight loses that movement and stops. Bots are held only while alive (a dead bot is released as ever).
  The recovery does not watch the party meanwhile (nor while the leader is in its flight), the readiness and cohesion
  leave out a bot that is in the air, the run back skips it and the fall rescue leaves the jumpers alone. A member in
  its jump is never stopped: the route walk's stuck rules, the pause command, the player hold, the pull stop and the
  mesh-end hold all ask `DungeonLead::MidJump` (the staged drop's flag or `JumpAirborne`: sent down, not yet on the
  landing, within the flight's bound) before they stop or clear a leader's movement. The core's own actions (a meal,
  an item) stop a moving bot too, so both multipliers of a party bot return 0 for every action while it is in the air:
  `SendDown` and the run back's own jump write the flight (`PublishJumpFlight`: when, and the landing's height) and
  it ends by itself at the landing, at the bound (flight bound plus 2 seconds) and at the bot's death, whatever
  becomes of the session or the leader. The cold-open orders (trap walk, step back, facing for a cast), which the
  pull controller drives from the guard pass and no multiplier gates, ask the same flight before they move or stop a
  hunter. A bot held at the edge (not in the air) is not guarded against such an order: the orders live only for a pull
  that is under way, and the gather waits for a bot that has been moved off the edge. The module never moves a real player.
- Down: the step is finished once the leader is below the drop (also when it was revived there, without a jump of
  its own) and the order has run its course; the landing is then the last good spot; the walk goes on to Anub'arak by the usual path search from the lake. A
  real player who has not followed is waited for by the party's own waiting rules (the master is too far, for up
  to 15 minutes of his absence). A sequence that leaves the leader up is tried at most twice, then the objective
  policy decides.
- After a wipe the step is walked again with the path anchors before it (the party is back at the entrance, and
  the step is an anchor); a leader that stands below the drop does not walk back. A bot revived below while the
  leader is above stays there (its follow is held): the party's readiness leaves it out and no walk order or teleport brings it up. A bot
  above the drop whose leader is below walks in from the entrance to the take-off and takes the same jump
  (`run_back` phase `jump`); there is no walk or bring over the 350 yards of air.

What the core's script of Anub'arak (`boss_anubarak.cpp`, `instance_azjol_nerub.cpp`) asks of a party, for the fight that
follows the jump (no boss tactics are built yet):

- The room doors (three game objects, door type "room") close 5 seconds after the fight starts and open only when it
  ends or the boss evades; nothing blocks the way in. The fight is bound to a circle of 32 yards around the boss's
  spawn: a boss that leaves it evades.
- At 75, 50 and 25 percent health he submerges: he cannot be attacked or selected, loses his debuffs and cannot die
  for the minute it lasts (damage is capped at 1 health). He emerges after 60 seconds, or 5 seconds after the
  Guardians and Venomancers of that phase are dead (a Guardian at 75 percent, 2 on heroic; a Guardian and a
  Venomancer at 50 and 25, 2 and 2 on heroic). A fight watch that waits for a boss that can be attacked sees an unattackable boss three times; the
  adds of the phase are what moves the fight on.
- The adds are summoned by world triggers: one about 100 yards north of him (Guardians, Venomancers, who walk to the
  party), eight on the balconies around the room (Assassins, and Darters at 25 percent). If an add evades, the boss
  evades with it and everything is despawned.
- Emerged: Carrion Beetles every 25 seconds (a swarm of small summons), Leeching Swarm every 20 seconds (a raid-wide
  drain) and Pound every 18 seconds on a random target within 10 yards, after which he roots himself for 3 seconds.
  Impale (a periodic cast on random players) runs while he is submerged.
- The lake the party lands in is the way to the room: from the landing the path search finds a complete path to him.

### Stand spot

A boss, required, event or heroic_only row can name the spot where the party holds its fight with
`stand=<x>/<y>/<z>` in its note (slashes, since notes live in CSV; `tools/validate_routes.py` accepts
the token on those kinds only, as three numbers inside the world, on the row's floor and within a pull
of the row). Without the token nothing changes. With it:

- the leader walks to the spot instead of to the unit (also when the unit is seen elsewhere) and counts
  as arrived closer than `ArriveDistance`, so it does not stop short of the spot on the unit's side;
- the row is done when its own group is dead: a living creature of the same entry counts only when it
  spawned, or stands, within 12 yards of the row (30 yards for the spawn without the token), since the
  next group is out of reach from the spot;
- the row is worked by the pull controller whatever its kind (an event row included), and the pull is
  made from the spot, never while the leader is still on its way, as a ranged pull when
  `RangedPull` is on, boss or not: the tank stays at the spot and the fight comes to it (with
  `AiPlayerbot.DungeonLead.PullStand`; without it the stock tank runs or charges at its target);
- the combat anchor of that step's fight is the spot, with the leash of the fight (`BossLeashRadius` for
  a boss row, `CombatLeashRadius` otherwise): `combat_anchor_set` says `kind` `stand`. This holds when
  the fight began within that radius of the spot and the row's unit stands within it too. A unit out of
  reach of the spot, or a fight that grew out of an earlier one farther away, is anchored as it is
  without a spot (the boss's home with the boss leash, or where the fight began);
- while the row's unit cannot be attacked - `UNIT_FLAG_NON_ATTACKABLE`, `UNIT_FLAG_NOT_SELECTABLE` or
  `UNIT_FLAG_IMMUNE_TO_PC`, the flags that make `Unit::_IsValidAttackTarget` refuse a bot - the party
  waits at the spot: no pull is started at the unit, the unit is no target of the plan, the leader never
  walks to it (out of a fight it returns to the spot), and only what comes to the party (the unit's adds)
  is fought. When the unit can be attacked again the fight goes on as a normal fight of the row,
  anchored as above. The leash does not keep the tank out of the unit's surroundings while it waits: the
  spot itself has to be outside whatever the unit does to its surroundings. The fights of that wait are
  fights of the unit's adds, not of its pack: a lull between waves (the combat flag is dropped after
  `kStaleCombatMs`, 20 s) does not count as the pack resetting (`kMaxPackResets`), however often it
  repeats;
- the leader's own pulls (its own "attack anything") are held for the whole step, at the spot and on the way to it
  (`pull_gate` `why` `stand_spot`), so a creature the leader sees on its way, the row's unit included, does not open the fight
  from where the leader happens to stand; a creature that already attacks the party is still engaged. The pull controller's
  pull from the spot is not affected;
- the party's bots keep away from the row's unit until the leader holds the spot. A party bot attacks
  whatever carries the skull, in or out of a fight (mod-playerbots' `dps target` and `tank target` values
  return the skull unit first, and the non-combat engine of a dps or tank runs `dps assist` / `tank assist`
  on it), so a plan that marked the unit while the leader was still walking sent the members at it from
  where they stood: at Drak'Tharon Keep the plan named Novos 6-8 s before each of five fights, 65-70 yd
  away, and the fights opened 31-66 yd from the spot. Until the leader has reached the spot
  (`kStandArriveYd`, 3 yd) nothing is marked for that step, and a skull or cross the module itself left up
  is taken off; the target plan is made all the same, and the marks follow on the first pass after the
  arrival (`mark_hold`, once per step, says what was held back). A fight that is running and a hold at the
  spot that has begun keep their marks. A mark a player puts up is not touched;
- the pull has no melee fallback. A pull from a stand spot is the ranged pull (`pull rti target`) only;
  when the order is refused, or `RangedPull` is off, the try fails (`order=refused`) and the pull
  controller's retry rounds follow, then the objective policy. An `attack rti target` would send the tank
  and the melee into the unit the spot keeps the party away from;
- the hold at the spot is bounded. Time at the spot with the unit alive and no pull under way (the pull
  state is none, approaching or failed: no marking, no wait for the party or a patrol, no fight) counts;
  a fight (the next walk tick comes 15 s or more later) or any pull under way starts the count over.
  After 4 minutes (`kStandIdleMaxMs`) the objective fails (`PullPlanning` / `objective_timeout`, why
  `stand_hold_timeout`) through the objective policy; on an optional row after 20 seconds (`kStandIdleStillMs`)
  when the row's unit can be attacked, stands still (no path, no formation; a stroll of at most 5 yards around
  its spawn counts as standing) and is out of `PullRange` or sight,
  because such a unit never comes. So a spot without line of sight to the unit, or
  with the unit beyond `PullRange`, ends in a failed objective and its retry rounds instead of a party
  that waits for ever. The bound follows Novos's first phase, which lasts at least 70 s and whose waves
  come every 3, 9 and 30 s: the longest lull between two fights of a working hold is well under a minute.
  A configured `PullRange` shorter than the spot's distance to the unit is such a case: no pull is made
  from the spot, and the party holds until the bound.

The `first_hit` event names the member that first engaged the row's unit (once per step), with the leader's
distance to the spot at that moment.

The `stand_spot` event reports the spot once per step, `stand_hold_start` the start of the hold at it
(once per step and round) and `stand_hold_timeout` its end by the bound.

With `fight=spot` in the note as well (only together with `stand=`) the whole fight is kept at the spot. Archers and casters
do not come to the tank, and the tank and the melee damage dealers used to run to them, into the camp the spot keeps the party
out of. On such a row neither goes to a unit that stands where an idle enemy would notice them - the rules of
`AiPlayerbot.DungeonLead.TankStand` and `AiPlayerbot.DungeonLead.MeleeStand`, whatever the two settings
are. The wait is longer here, 60 seconds instead of 20 (the tank, for one unit) and 15 (the melee, in one fight), because a healer or a caster that
stays with its camp outlives the shorter limits; the melee waits that long only while a living ranged damage dealer can hit the
unit. The tank also leaves a unit more than 15 yards away that shoots at another member to the ranged damage dealers; one that stands at a member and beats it is
taken as ever. It does
not follow a unit more than 15 yards away that walks (a patrol, one that runs for help) past idle enemies either; this wait
is bounded by the same 60 seconds.

### Rows for one faction

Some instance scripts turn a spawn into another creature for one faction. The Nexus does it to the Commander of
the first hall: a Horde party meets Commander Stoutbeard, an Alliance party Commander Kolurg at the same spot, and
the other one never exists for it. A row can say which party it is for with `team=alliance` or `team=horde` in its
note (`tools/validate_routes.py` accepts the token once per row, on a row with a unit or object of its own). A party
of the other faction passes the row at once: no walk, no wait for the stuck timeout, no failure round and no skipped
stop; the `objective_absent` event says `team`. The faction is the instance's (the one its scripts decide by: the
team of the player who created the instance, replaced by the connected group leader's team when there is one), the
bot's own while the instance has none yet. A row without the token is walked as ever.

### Pack members after a respawn

A pack's members are locked when it engages (what joins afterwards is an add). When the group is respawned during the
step - Krik'thir's reset brings his watcher groups back, one new creature object for each spawn - the lock names
creatures that are no longer in the world, and the new ones are no members: the pack stays engaged with nothing to
find at its spot, and the step waited for the stuck timeout (`not_found`, then a retry round). A lock none of whose
creatures is in the world (a corpse is still one) for 10 seconds in a row, with no fight under way, is let go
(`pack_lock_released`), and the pack is resolved by its spawn area again. The wait is for the respawn: with dynamic
respawn (the default group of spawns, as the watchers have it) a respawned group is queued and comes back on the map's
next respawn check, up to 5 seconds later, so a pack let go in that gap could be settled as killed while it comes
back; the tick the lock is let go never settles the pack by the kill memory.

### Kill-first units

A boss, required or event row can name creatures the party kills before the row's own unit with
`first=<entry>[/<entry>...]` in its note (slashes, since notes live in CSV; up to eight entries;
`tools/validate_routes.py` accepts the token on those kinds only, once per row, with entries that are
numbers). For a creature that keeps adding to the fight for as long as it lives - The Nexus's Chaotic
Rift (`first=26918` on the Anomalus row) spawns a Crazed Mana-Wraith
about every ten seconds - the order of kills decides the fight. Without the token nothing changes. With it,
while the row is the current step and the party is in a fight:

- a creature of a listed entry that is part of the fight (the same candidates as any fight target) ranks
  above the boss in the target plan (`TargetRank`): after a mob running for help and an enemy totem,
  before the boss, the elite casters and the rest; ties go by distance to the combat anchor;
- a kept primary does not hold its slot against it - the kept boss, or any other kept mob, gives up the skull
  while one lives (a kept totem or fleeing mob keeps it, as they outrank it). The cross goes the same
  way: a second such unit takes it from a kept secondary that is not one, so two rifts are the skull and
  the cross while the boss waits. When the last one dies the plan is the ordinary one again;
- it is not chosen as a new crowd control target; one that a class AI has crowd controlled already keeps
  that mark and waits for its turn like any controlled mob (rank 6, and the kept primary holds);
- before the pull the row's scan is unchanged: the token acts in the fight only, on creatures that are in
  it.

A token that is not a list of creature entries is ignored (and logged at load): a doubtful note must not
reorder a fight.

### Recovery and wipes

Recovery reasons (fragmented party, lost member, dead member, lost leadership, unavailable master,
persistent waits) each have an action, a timeout, an escalation and an abort. Escalation only ever
moves bot members - a real player is never teleported. Dead bots come back like players: a
resurrecter of the party brings a bot back in place when it can (its release is held for that, and
once the fight is over the leader orders the resurrecter to cast on it - only a bot resurrecter whose
own target it is, that is in reach, standing still, out of combat, not casting and has the mana, every
6 s until it is back or released; a dead real player is not part of this),
otherwise the bot releases, walks as a ghost from the graveyard to the dungeon's portal, steps in
and walks to the party; a straggler gets a walk order to the leader, who waits. The ghost's walk is
judged by the ground it covers as well as by the straight line to the portal (the way to a portal in a
ravine or on a plateau first leads away from it), with a larger time limit; when it fails anyway the
ghost is put beside the leader, which revives it (the instance revives a ghost whose corpse lies in
it, wherever it enters), not at the entrance to walk the dungeon alone - at the entrance only when
the leader is dead or not in the dungeon, and not into a fight or a pull that is under way (it waits where it is). A teleport is the
fallback of a walk that failed within its bound or was held up for a minute by a combat flag no
enemy backs, the replacement of a walk that has already killed the bot twice (see below), or it
takes a bot out of its fight with an enemy the session leaves out of its combat rule
(`DungeonStuckEnemy`) - each with a `member_teleport` event. A recovery
waits for such a bot, a dead healer included, within the walk's own bounds instead of running its
windows out. A bot that died twice alone on the walk back to the party (within 20 minutes, outside the
party's fights, with no walk getting through in between) is brought to the leader, once neither
it nor the party is in a fight, instead of walked a third time (`member_teleport` reason
`rejoin_deaths`); the count runs out 20 minutes after its last such death, so every later walk
back within that time is a bring as well, also after one. A dead bot that stays dead past all its
bounds together is no longer waited for. And the fight of a bot walking back after a death
farther from the leader than the hard range does not hold the party in combat (for up to 5 minutes
from its first such fight): the party waits for the member in a recovery. A bot that falls through the world (no floor and no navmesh under it, so every path from it fails) is put back by the guard pass: off the ground for 8 seconds, 25 yards lower than where it left the ground and 40 yards below the last spot it stood on (150 yards in a fight), next to the leader when the leader stands, else on that spot, else at the entrance, with a `fall_rescue` event (`DungeonLeadKernel::ObserveFall`); a bot in water, on a transport or a vehicle, in flight or in its own drop is not watched, and a real player never. Each bot is brought to the leader at most three times on one route step and twelve times in a run
(route progress starts the step's count over, never the run's); past either the recovery runs its
course and ends the run as `straggler_limit`, not as a missing player. The leader's
own death is `WipeRecovery`. The route resumes after the last checkpoint confirmed
safe, so nothing that was only passed over stays skipped because of a wipe.

A bot brought to the leader (the escalation of a lost member or a straggler) is not put among enemies. While a hostile
creature that is not fighting the party can get at the leader's spot - it is in a fight already within 30 yards of the
spot, or it is awake and its own aggro distance against that bot reaches the spot with a line of sight to it (a sleeping
or stunned one counts within 5 yards only) - the escalation holds (`bring_held`, once per wait) and looks again every
pass, for 30 seconds at most; then the bot is brought as before, and the `recovery_escalate` detail says `enemies_near`
and `held_ms`. The hold keeps the escalation step and touches no clock of the recovery, and it only uses the time that is
left before the abort: when the abort is due (it was turned into the escalation because the clock ran on through a
fight) or less than 5 seconds are left, the bot is brought at once and the abort stays the fallback after the bring. The aggro distance is read against the leader when the bot is on another map, so nothing of a player on another map is read.
A fight of the party does not hold it: the bot is wanted
there. Without the hold a revived healer arrived alone next to a pack that was not fighting the party, drew it and died
within seconds, again after every revive.

A recovery that is open when a fight begins is not charged the fight: its clocks (the reason's window and the
episode cap of two full windows) start over on the first pass after the fight ends, and its step with them
(`recovery_clock_restart`), so a fight of several minutes cannot use up the windows of a wait that began before it, and
the reason seen after the fight - another one, such as a healer low on mana after a boss - gets its own full windows
(a straggler's recovery that was still open when Novos's fight began, 230 seconds long, used to end the run 8 seconds
after the boss died). The restart is bounded: the clocks of one recovery restart after at most its first 3 fights (`kMaxFightRestarts`); from the fourth on they run through the fights, so a wait that nothing else bounds (a dead or lost member, a straggler that is no bot) cannot be stretched for ever by fights in between (the recovery is no state the stall watch looks at). The count ends with the recovery. The episode cap stays shared across a change of reason, on purpose: it bounds a party that flaps
between reasons (a straggler, a drink, a straggler again) as one problem; it measures the time spent waiting, not
fighting. A run that ends because a recovery ran out is `player_missing` only when the reason concerns the session's
player (`master_unavailable`, `master_too_far`, or a member that is no bot); a bot's reason ends it as `recovery_timeout`.

A session a player started waits for that player instead of running the recovery windows
(`RecoveryTimeoutSeconds`, `RecoveryEscalationSeconds`) out: while the player is dead, offline or
beyond the leash, the recovery waits, up to 15 minutes of one absence. The absence is timed by its
own clock, from the first guard pass that misses the player, and is not a recovery's to open or
close: fights, the party's own wipe recovery, a bot's run back and a change of the reason (dead,
then alive far away, then a bot drinking) neither pause nor restart it. It ends only when the
player has been back (online, alive, in the group, within the leash) for a minute of consecutive
passes; the next absence is a new wait with its own 15 minutes. "Too far" and "on another map" are
measured from the leader, so they count only while the leader is the party's position - alive, in
the world and on the dungeon's map. While it is not (dead, a ghost in the graveyard's map, running
back, or a corpse beside the player) such a pass says nothing about the player: no absence starts, it
is not counted as the player being back, and an open absence is frozen, so the leader's own run
back is never charged to the player's 15 minutes; the leader's absence has its own bounds (the wipe
recovery's limits, the stall watch). Dead, offline and out of the group count whatever the leader
does. A player who has left
the group (online or not; a dropped connection keeps the membership) is not waited for: the normal windows apply, from that moment. Nothing in the
wait acts on the player's character. The stall watch (`session_stalled`: no progress and no leader
movement - leaving a 5 yard spot - for 5 minutes) is paused for a player's session while its player is away, or present but
marked away, and only for the same 15 minutes of that absence or mark; a leader that is stuck in a
state the recovery does not judge therefore still ends the session, 5 minutes after the bound. An
absence starts and ends with `player_absence_start` / `player_absence_end` events.

While the session's player lies dead within the leash the party also holds where it stands: mod-playerbots'
follow strategy would otherwise walk the leader on towards the corpse (into the next pack, or the boss beside
it). The leader keeps the follow action off and is stopped if it walks, opens no pull and takes no route step, and
says why once in party chat (to the real players of the group, at most once a minute). A fight that is running goes
on, and bots come back as they do. The hold is bounded by the same absence clock - it ends when the player is up,
or with the 15 minutes - and a corpse that is five yards beyond the leash ends it (hysteresis, so a distance that
jitters at the edge does not start and end it every pass). It applies to every session a player asked for,
including a validation party with a simulated player, and never to a bot-only session. A dead player farther away,
a ghost running back and an offline player stay the absence wait's business. `player_hold` events record start and
end.

The session's player can also ask for time in party chat (`AiPlayerbot.DungeonLead.PartyChat`). The core's
group chat hook hears every party message of a real player, and of a bot character that sends one as a chat
packet (the simulated player of a validation party does); a short message (up to six words) with one of the words in it, and no question mark, negation or command prefix, is queued
for the world thread, which judges it against the session: only the player the session was started for is
obeyed, never a bot or another player, and every word, accepted or not, is a `player_chat` event.
`oom`, `mana` or `drinking` start a hold that is the readiness's `PlayerResting` - the walk and the pull wait
for it - and ends when the player's mana is back at 80% and they are not eating or drinking, at 90 s of waiting
out of a fight (a fight that is running neither ends it nor counts), when the player is gone, or at `ready`;
the leader says so in party chat when the time runs out and the player is on their feet (a player who still sits is waited for by the `Drinking` readiness as before). The same pass lets a bot healer that the leader
waits for say once that it is drinking. The hold is no recovery reason and no progress for the stall watch.

What a session writes over and over while it only waits or flaps - the wait report, pack and pull state
changes, holds, target plans and crowd control marks, the strategy repair of the guard - is no progress and
does not keep the watch quiet; the waits that have their own bound (a door, a step's event, a bot's run back, a
recovery) are exempt from the watch itself, not through these events, and the pull's own timeouts (seconds) are far
shorter than the watch. A wait without a bound of its own - the party in combat as a member reports it, a party
spread out, a healer out of reach - is watched like any other state: five minutes of it without progress or
leader movement end the session as `session_stalled`. Movement here is displacement: the leader has moved when it stands
5 yards or more from where the movement clock was last restarted, so a leader that turns or circles in place - around a unit that
evades, say - does not keep the watch quiet.

A fight has its own stall watch with a limit of 10 minutes, since nothing else bounds one: an enemy
the party cannot reach or hurt keeps the combat flag, and with it the fight state, up for as long as
it lives. Progress in a fight is a kill (`mob_died`, `boss_killed`) or damage - the health of the enemies
holding the fight falling to a new low - so a long fight that only moves health bars is not cut;
the leader's movement and everything an enemy that keeps evading, fleeing or reappearing writes
over and over (target plans, crowd control marks, joins, member deaths) do not count. The same exemption for the session's real player
applies, for the same bounded time. A stalled fight ends the session as `session_stalled`, with the
enemies that hold it in the event.

Most such fights are held by one enemy the core lets no hit through: a creature that cannot path to
its target takes no damage from anything while it stays so, and the party's healing keeps it on the
threat list. `DungeonStuckEnemy` finds it long before the watch does. Each enemy of a watched fight has
its own clocks: any drop in its health is damage (for a unit that cannot reach its target only a new low, since the core heals it back between the hits that get through), and the clocks hold while it is crowd controlled (the root of a vehicle's passenger is its seat and does not count),
shielded (and struck by a member: a shield nobody strikes explains nothing), immune, evading, running away or not attackable, while the party is still closing in, while
the party swings at it and it is not the core's unreachable case, and while another enemy is still
being fought. A unit that is the last one for 45 s (it cannot reach its target) or 120 s (it can) without
damage is reported with what each party member sees and does. One the core lets be hurt is first made
the skull target again (two tries of 20 s); one that is not hurt, or is not hurt after that, is left
out of the module's combat rule if the route does not need it: the brain, the readiness, the walk, the
fight scan, the combat evidence, the pack tracking and the target plan no longer count it, and the
party's bots it holds are taken out of its fight by a same-map teleport, which ends their combat and
their threat with it. It comes back into the rule when it moves away, when anybody hurts it or is hurt
by it, when it fights the party again, or after ten minutes - at most twice. A unit the route needs
is judged only on being cut off for three minutes - the core's own answer that it cannot reach its target, or
none of the party's bots with a way to it or an enemy in sight (`far_fight` without a walk) - and then goes
through the objective failure policy while it belongs to the current step, and is left out like any
other once that step is skipped; everything else about it stays with the fight watch, as does a unit
that fights a real player. A swing of the party at a unit that loses no health excuses it for three
minutes at most.

A fight can also go on out of the party's sight: an attack order is refused for a unit the attacker does
not see, and in combat nobody follows. `DungeonTargetManager::GoToFarFight` sends each bot that has had no
enemy of the fight on it, or in sight within 30 yards, for six seconds to the unit that beats a member (the
healer's first), over a whole path of at most 100 yards (`far_fight`). A bot that fights from range ends
the walk 24 yards from the unit and in sight of it. A healer looks at the beaten member instead of the enemy:
it walks when it does not see that member within 38 yards, and only to 30 yards from them. For the leading tank the combat
anchor moves to that member, or the leash would end the walk. A tank that a pull stand keeps at its spot
for the idle group beside the unit is not sent.

### The walk's stuck watch

The route walk fails a step - or, for a leader with no ground under it, puts the leader back at the last
spot it made progress from (`leader_unstuck`) - when it has made at least 5 walk attempts without getting
closer to the step and its clock has run `StuckSeconds`. The clock measures walking: the time a fight, a
wait or a recovery takes is left out of it. Getting back to Travelling after such an interruption used to
start the measurement over every time, so a loop that never moved the leader - a member that walks back
alone into a pack it cannot beat, dies, is revived and waited for, again and again - never let the walk
add up to the limit. Now the measurement goes on where it stopped, minus the time away, unless a creature
died while the party was away (a kill is a change in the situation: the measurement starts over). A
fight without a kill is no progress for the watch, whatever its length and whether or not the enemies
lost health first (an enemy that evades heals up again).

The bound of such a loop is `StuckSeconds` of walking in all: a cycle of the measured loop walks for about
8 seconds of its two to three minutes, so the watch fires after about 6 cycles (a quarter of an hour at
the default 45 s), then the step fails or - after the one move back to the last good spot - fails at the
second firing. Progress of the walk itself (the leader gets 5 yd closer than before) starts the
measurement over as before, and so does the next step.

### Doors and events

A closed door on the way is opened the way a player can - by hand, with a key a bot carries, or
with a lever - or waited for (`DoorWaitSeconds`). A lever is chosen for the door in this order:
a lever whose database script (SmartAI, "activate game object" on a door) names this door and that the
leader can walk to without going through the door; else a lever that has no such script and can be
walked to (the nearest one, as it always was); else a lever that names this door although the path test
refused it, but only when the leader stands on its side of the door's plane (decided from the door's
position and orientation, with a margin of 0.3 yards for a lever set in the plane) - a lever is used
from where the leader stands, and one behind the closed door is not pulled. A lever whose scripts name
only other doors is never used: the lever of the next cell opens the next cell. Only a target that is a
door counts as a link. `use` and `talk` steps run the
events a route needs; their effect is confirmed in the world before the step counts as done, where
the effect is observable. A `use` row whose note carries `confirm=state` (the containment spheres of
The Nexus) is confirmed only by the object it used leaving its spawn state. An object that is out of
its spawn state already (used by a player, or saved so) makes the step done at once. Otherwise the
leader does not use the object while it is not selectable (the world ignores such a use without a
word): it waits, bounded by `EventWaitSeconds`, and the step fails through the objective retry
rounds when the object never becomes usable or never changes. `tools/validate_routes.py` allows the
token on `use` rows only. A `talk` step whose NPC is dead is settled at once instead of waited out:
skipped when the NPC is hostile to the party (the route lists the NPCs of both factions, and only
the party's own can be talked to), done when what the talk is for is already in the world, failed
through the objective retry rounds when the party's own NPC is dead for good; only an NPC that is not
known dead, or one due back within the wait that is left, is waited for, and the wait is reported
when it starts. What a talk is for is named by the route data: a door row lists the NPCs whose talk opens it
as `opener=<entry>` in its note, and a talk NPC that is dead or simply gone (it walks off or despawns once
its event is over) while such a door is open ends the step as done at once. An NPC that is not found while the
leader stands at its spot (or, when it was seen in this round, where it was last seen: it walked off or despawned
from there), with no such door open, is waited for one minute, then the step fails through the objective retry
rounds. Zul'Farrak's crew despawns together 156 seconds after the pyramid's last wave if nobody has talked to
them: the clock the talk steps there run against.

## Boss state from the instance

The vanilla 5-man instance scripts define no boss states, so `GetBossState` and
`IsEncounterInProgress` say nothing about them. What the instance does record is the
completed-encounter mask: the bit of a boss's DungeonEncounter is set when its kill-credit creature
(`instance_encounters`, credit type 0) dies to a player, and it is saved with the instance. A boss row
of the route maps to that bit when the route table is loaded: its own entry is the credit creature, and
`encounter=<entry>` in its note names another (Sneed's Shredder: Sneed). A boss with no encounter row
resolves to nothing and works as before; `encounter=-` in its note (Scarlet Commander Mograine, Sandfury
Executioner) only records that for `tools/validate_routes.py`.

`data/boss_encounters.tsv` lists the encounters of every route map for that validator (a boss row that
resolves to none and says nothing is a warning; a named credit entry that no encounter has is an error).
It is generated, not edited: `tools/gen_boss_encounters.py` joins the server's `DungeonEncounter.dbc` with
the credit type 0 rows of `instance_encounters` (a dump, or `mysql -N -B -e "SELECT entry, creditType,
creditEntry FROM instance_encounters" <world database>`); run it again when the world database or the DBC
changes or a route gets a map it did not have.

The mask is evidence for "done" and nothing else; it says nothing about a boss that is alive, in
progress or absent. A boss it credits, with nothing of it alive at its static spawns or seen, is
remembered as killed (the memory of kills the walk already keeps), read where no fight is running: the
walk passes it without going there, and a boss pack the leader reaches is done at once instead of
after the not-found wait. A living creature of the entry always wins: a credited boss with one alive
is a `boss_state_conflict`, the remembered kill is taken back and it is fought. A boss that is absent without a credit is waited for as before;
`boss_absent_diag` records what the map holds of it. In a fresh instance, where the memory already
knows every kill, nothing changes except the `boss_state` events. `BossStateFromInstance` = 0 turns
the credit off: only the session's own kills and creature presence decide, and no `boss_state` events are written.

## Threads

Bot AI runs on the map update threads. The chat shortcuts are heard there too, so `startdungeon` and
`stopdungeon` only queue a request (bounded; a repeat of the request just before it is dropped, a
request for a bot that is mid-teleport waits up to ten seconds); the world update carries it out
after checking the facts again.

A session is started in the world thread only (the chat requests, the automatic starts, the
validation tools). It can still be ended from the leader's own AI tick: the route walk ends a session
it finds finished or failed (route end, objective failure, wipe give-up, left the instance); the guard pass
can end one at the route end too (the world thread, after the map updates). That
tick is asked its verdict once per world tick.

The guard pass, the controllers that act on several bots and
all file I/O run on the world thread after the map updates have joined, so they never race a bot's
own AI tick. Telemetry producers only append to a bounded in-memory buffer; the world thread writes
it to the files every ~2 s. No database access happens in an AI tick: the route table is loaded
once and is read-only afterwards.

## Route data

`data/dungeon_routes.csv` is the source; `sql/playerbots_dungeon_route.sql` is the complete table
for the `acore_playerbots` database and must equal the CSV (`tools/check_route_sql.py`).
`tools/validate_routes.py` checks the rows against the LFG dungeon list; `tools/route_insert.py`
inserts steps and writes a numbered update with its rollback (`sql/updates/README.md`).

## Threat table

`data/threat_table.tsv` has a row for every creature entry on the route maps (what it casts, what crowd
control works on it, how urgently it dies), generated by `tools/gen_threat_table.py` from the world
database, the spell data files, the core's scripts and the hand-written facts in
`data/threat_overrides`. `sql/playerbots_dungeon_threat.sql` is the same data for the `acore_playerbots`
database; `DungeonThreat.h` is its pure lookup and `DungeonThreatMgr` loads it once, at server start. The crowd control plan, the kill order and the danger of an enemy cast decide by it (`ThreatTable`); the must-kick list (`KickList`, the table's `kick` column) and the need for crowd control (`CcNeed`, the pack plans' `min_units` and `holds`) are read from it.
See [threat-table.md](threat-table.md).

## Telemetry and replay

- `DungeonLeadSessions.csv` / `DungeonLeadRuns.csv`: one row per event / per finished run.
- `DungeonLeadEvents.v2.jsonl`: structured events with a per-run sequence and a run context
  (module, core and mod-playerbots commits, route, config and mmap digests). Schema:
  [telemetry-schema-v2.md](telemetry-schema-v2.md).
- `tools/run_replay` rebuilds a run into a timeline, a map and a verdict with findings, and compares
  runs. A dungeon counts as Verified after two full-route runs on the same run context
  ([dungeons.md](dungeons.md)).
