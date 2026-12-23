/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonCcOpen.h
 *
 * Crowd control that goes with the pull (DungeonLeadKernel::PlanCcOrders and the notes there): the plan is made
 * where a pull is ordered (the pull controller's pass and the leader's own ranged pull), the order is given to
 * the member that casts it, the member casts it from its own AI tick, and the marker of the held unit stays only
 * while an order for it lives. What keeps the party's attacks away from a held unit is DungeonCcHold.
 */

#ifndef MOD_DUNGEONLEAD_CCOPEN_H
#define MOD_DUNGEONLEAD_CCOPEN_H

#include "Action.h"
#include "Position.h"
#include "Strategy.h"

#include <cstdint>
#include <string>
#include <vector>

class Creature;
class Player;
class PlayerbotAI;
struct DungeonLeadState;

namespace DungeonLead::CcOpen
{
    // The crowd control of a pack that is about to be pulled: called with the leader's AI after the pull order was
    // given (the world thread's pass, or the leader's own tick). `units` are the pack's live creatures, `pullTarget`
    // the one the tank pulls (never held), `kind` is "row" or "own". Plans nothing while a member of the party is
    // in combat. Queues one cc_open_plan event. `worldThread`: the caller is the world thread, which may put the
    // markers up at once; otherwise the next pass does.
    // `inFight`: the plan is made in a fight that is on (PlanInFight): members that fight are no reason to wait, a unit the party
    // has hit is not held and no trap is offered.
    // `extraUnits` (with `inFight`): the plan is for the units that joined a fight that is on (PlanExtras): only these may be held,
    // the party's orders and markers that live stay, and a member that holds a unit is not asked again.
    void Plan(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& units, Creature* pullTarget,
              char const* kind, std::string const& name, bool worldThread, bool inFight = false,
              std::vector<uint64_t> const* extraUnits = nullptr);

    // The crowd control of a fight that no pull plan covers (AiPlayerbot.DungeonLead.CcInFight; DecideCcInFight): called by
    // the guard pass (world thread) with the creatures that attack the party. When the fight has three or more units and
    // no plan, one is made for the units that are not the party's kill targets and have not been hit, with the same kinds, holds
    // and markers as a pull's (kind `fight` in the plan record). Once per fight.
    void PlanInFight(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& attackers);

    // The crowd control of the units that join a fight that is on (AiPlayerbot.DungeonLead.CcExtras; DecideCcExtras): called by the
    // guard pass (world thread) with the creatures that attack the party. A unit that is new at a pass after the fight's first,
    // is not of the pull's pack, has not been hit and is no boss and no summoned unit gets a hold from a member that holds nothing
    // yet, the units that summon first (kind `extra` in the plan record). Works whatever CcOpen covers.
    void PlanExtras(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& attackers);

    // The fight is waiting for PlanInFight (CcInFight covers it, no plan was made yet, the window has not run out, no boss, no
    // pull plan): the target plan puts up no moon of its own meanwhile, so that the in-fight plan decides alone (DungeonLeadKernel::
    // CcInFightPending). Cheap where the setting is off.
    bool InFightPending(PlayerbotAI* leaderAI, DungeonLeadState const& st);

    // The Sap opening of a pull (AiPlayerbot.DungeonLead.CcSapOpen), judged where the pull controller marks the target of a
    // pack row (the world thread): when a rogue of the party can sap a unit of the pack from behind, unseen, with the
    // way clear, the order is given and the star goes on the unit; either way one `sap_open` record says what was done
    // or why not. `patrolNear`: the controller saw a patrol near the pack.
    void TryOpener(PlayerbotAI* leaderAI, DungeonLeadState& st, std::vector<Creature*> const& units, Creature* pullTarget,
                   char const* kind, std::string const& name, bool patrolNear);

    // A Sap order of this group is on its way and has not landed, or a trap order is not down with its hunter behind it:
    // the pull controller waits (bounded by it, for both together).
    bool OpenerLive(uint64_t groupKey);

    // The members of those orders (a rogue while it is on its way and a few seconds after the Sap landed, while it walks
    // back; a hunter while its trap order lives): they are left out of the party's spread for the pull's readiness.
    void OpenerCasters(uint64_t groupKey, std::vector<uint64_t>& out);

    // Once per pass (world thread): markers up and down, records written, "rti cc" put back.
    void Pass(PlayerbotAI* leaderAI);

    // This bot has an order that wants a look now (cheap: the caster's strategy asks every tick).
    bool HasOrder(Player* bot);

    // What happened to the druids' Entangling Roots in the plans for the units that joined a fight, since the last call (a JSON
    // object; the counters start again): druid-and-unit pairs looked at, skipped (setting, mana pool), offered, refused by reason, orders.
    std::string TakeRootStatsJson();

    // The caster's tick: judges its order, casts when it is time. True when a cast was started.
    bool Step(PlayerbotAI* botAI);

    // A hunter's trap order wants it at a place now (the lay place, then the place where it waits): the formation of the
    // follow action walks it there.
    bool Place(PlayerbotAI* botAI, WorldLocation& out);

    // The units of the group that an order is for (a hold that is not on yet, a player's marker), not a backup's.
    void OrderedTargets(uint64_t groupKey, std::vector<uint64_t>& out);

    // An order or a marker of this group is live (the party is carrying out a crowd control plan).
    bool GroupActive(uint64_t groupKey);

    // The units a hold is being cast at now (the cast is under way and the hold has not landed).
    void CastingTargets(uint64_t groupKey, std::vector<uint64_t>& out);

    // The units a hold of an order has landed on and that is on still. A banished unit is immune to every attack and is not
    // among the targets the party sees, so the held units are told from here as well.
    void LandedTargets(uint64_t groupKey, std::vector<uint64_t>& out);

    // The units a trap order's Distracting Shot has called to the hunter and that are not yet frozen, at the hunter or
    // out of time: they are kept away from as a held unit is, so that the party's attacks do not take them off the way.
    void RunningTargets(uint64_t groupKey, std::vector<uint64_t>& out);

    // The hunter has a trap order that is not done (its pet stays passive meanwhile: a pet put back to aggressive could break
    // the freeze).
    bool TrapOrderLive(Player* bot);

    // An order or a marker of this group uses this icon (the square is the second unit of a kind).
    bool IconWanted(uint64_t groupKey, int icon);

    // Counted for the order of this unit: an area attack that was kept away from it.
    void NoteAoeVeto(uint64_t groupKey, uint64_t unit);

    // The session ended: its orders and markers are dropped without a record, "rti cc" put back.
    void Forget(uint64_t leaderKey);
}

// On every party bot of a session in heroic dungeons (AiPlayerbot.DungeonLead.CcOpen): the order's cast as a default
// action (both engines).
class DungeonLeadCcStrategy : public Strategy
{
public:
    DungeonLeadCcStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead cc"; }
    std::vector<NextAction> getDefaultActions() override;
};

class DungeonLeadCcAction : public Action
{
public:
    DungeonLeadCcAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead cc cast") {}

    bool isUseful() override;
    bool Execute(Event event) override;
};

#endif
