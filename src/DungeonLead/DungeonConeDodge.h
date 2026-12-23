/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef MOD_DUNGEONLEAD_CONEDODGE_H
#define MOD_DUNGEONLEAD_CONEDODGE_H

#include "Action.h"
#include "DungeonLeadKernels.h"
#include "Multiplier.h"
#include "Strategy.h"

#include <cstdint>
#include <string>

class Player;
class PlayerbotAI;

namespace DungeonLead
{
    // What a bot's AI tick sees of a named boss cast (none: `applies` false).
    struct ConeCast
    {
        bool applies = false;
        uint64_t bossGuid = 0;
        uint32_t bossEntry = 0;
        std::string bossName;
        uint32_t spellId = 0;
        uint32_t castMs = 0;
        uint32_t leftMs = 0;
        DungeonLeadKernel::ConeZone zone;
        // The ground hazards on the map (DungeonLeadKernel::kHazardCreatures), read in the same tick: `hazardOn` is true
        // when one is on the ground, whatever else the boss casts.
        bool hazardOn = false;
        DungeonLeadKernel::HazardField hazard;
        uint64_t hazardGuid = 0;     // the first hazard's creature, whose record the member's sightings go to
        bool hazardOutbound = false; // the creature is on its way to its place: the zone is where it is going
        float hazardX = 0.0f;        // the centre of the damage now
        float hazardY = 0.0f;
        float hazardDamageYd = 0.0f;
        float bossMeleeYd = 0.0f;    // the boss's melee reach to this bot
    };

    // The cast as of now, for one bot: read at most once per kReadTtlMs, however many of the bot's own
    // objects ask (the action and the multiplier share the bot's one reader). The reads that cost
    // anything come last: the switch, the bot, and the map are asked first, and the caster is found
    // among the units the party is in combat with, never by a search of the grid.
    class ConeCastReader
    {
    public:
        ConeCast const& Get(PlayerbotAI* botAI);

    private:
        uint32_t m_readAt = 0;
        bool m_read = false;
        ConeCast m_cast;
    };

    // The bot's reader (made on first use; it is only ever touched by the bot's own AI tick).
    ConeCastReader& ConeReaderFor(Player* bot);
}

// A named boss cast: a frontal cone with a cast time (Utgarde Keep's Ingvar: Smash, and Dark Smash in his
// second form). The core picks the targets when the cast ends, so a member who is out of the cone and out
// of the ring around the boss by then takes nothing (DungeonLeadKernel::InConeZone). The strategy is on every
// party bot of a session in combat (`AiPlayerbot.DungeonLead.ConeDodge`, 0 = off):
//  - its default action moves a member who is in the zone to the nearest open spot outside it, at once,
//    from the bot's own AI tick (the guard pass is ~2 s wide, the cast 3.75 s), ending a channel first;
//  - its multiplier keeps every other movement, a jump or charge to the target and any spell with a cast
//    time away from a member until the cast ends, so the member is not walked back into the zone, and
//    sets aside mod-playerbots' own Utgarde Keep tank dodge, which walks the tank through the boss to a
//    spot 2 yd behind it, inside the ring. A member that no open spot was found for, or that was sent
//    and is still in the zone, is given up on: nothing is kept from it any more;
//  - a spell hook stops a cast a member in the zone is in the middle of when the boss starts its cast
//    (a bot that is preparing a cast never reaches its engine until the cast is over).
// Each member's cast is one `cone_dodge` event, written from the world thread.
//
// The same strategy also walks a member out of the circle around a ground hazard: a creature that stands (or
// runs) on the ground and hurts everyone in a circle for a while, Ingvar's thrown axe in his second form
// (DungeonLeadKernel::kHazardCreatures, same key). A hook on creatures entering and leaving the world keeps
// the few such creatures of a map, so the tick finds them without a search; the member's walk uses the cone
// dodge's own spot test (ground, a short navmesh way) and keeps clear of a cast's cone and of the boss's ring.
// A tank only goes where the boss still reaches it, and stays otherwise. Each creature is one `ground_hazard`
// event, written from the world thread when it leaves the world.
class DungeonLeadConeDodgeStrategy : public Strategy
{
public:
    DungeonLeadConeDodgeStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "dungeon lead dodge"; }
    std::vector<NextAction> getDefaultActions() override;
    void InitMultipliers(std::vector<Multiplier*>& multipliers) override;
};

class DungeonLeadConeDodgeAction : public Action
{
public:
    DungeonLeadConeDodgeAction(PlayerbotAI* botAI) : Action(botAI, "dungeon lead cone dodge") {}

    bool isUseful() override;
    bool Execute(Event event) override;

private:
    DungeonLead::ConeCastReader& Reader();
    DungeonLead::ConeCastReader* m_reader = nullptr;
};

class DungeonLeadConeDodgeMultiplier : public Multiplier
{
public:
    DungeonLeadConeDodgeMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "dungeon lead dodge") {}

    float GetValue(Action* action) override;

private:
    DungeonLead::ConeCastReader* m_reader = nullptr;
};

namespace DungeonLead
{
    // From the world thread, once per tick: writes the cone_dodge events the bots' ticks queued and closes
    // out a cast whose bot has not been seen since (it died, left the map), and the ground_hazard events of the
    // hazard creatures that have left the world.
    void FlushConeDodgeEvents();
    // The member has a walk out of a boss's cone or a ground hazard that was ordered a moment ago: no other module stops or sends it
    // anywhere meanwhile.
    bool AvoidingArea(Player* bot);
    // The spell hook and the creature hook (registered once, from AddDungeonLeadScripts).
    void AddConeDodgeScripts();
}

#endif
