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

class PlayerbotAI;

namespace DungeonLead
{
    // What a bot's AI tick sees of a route boss's cast the dodge applies to (none: `applies` false).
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
    };

    // The cast as of now, read at most once per kReadTtlMs by a bot's own objects (a tick asks several times).
    class ConeCastReader
    {
    public:
        ConeCast const& Get(PlayerbotAI* botAI);

    private:
        uint32_t m_readAt = 0;
        bool m_read = false;
        ConeCast m_cast;
    };
}

// A route boss casts a frontal cone with a cast time (Utgarde Keep's Ingvar: Smash, and Dark Smash in his
// second form): the core picks the targets when the cast ends, so a member who is out of the cone and
// out of the ring around the boss by then takes nothing (DungeonLeadKernel::InConeZone). The strategy is
// on every party bot of a session in combat (`AiPlayerbot.DungeonLead.ConeDodge`, 0 = off):
//  - its default action moves a member who is in the zone to the nearest open spot outside it, at once,
//    from the bot's own AI tick (the guard pass is ~2 s wide, the cast 3.75 s);
//  - its multiplier keeps every other movement - and any cast that takes time, which would stop the
//    walk - away from a member until the cast ends, so the member is not walked back into the zone, and
//    sets aside mod-playerbots' own Utgarde Keep tank dodge, which walks the tank through the boss to a
//    spot 2 yd behind it, inside the ring.
// Each member's cast is one `cone_dodge` event, written from the world thread.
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
    DungeonLead::ConeCastReader m_reader;
};

class DungeonLeadConeDodgeMultiplier : public Multiplier
{
public:
    DungeonLeadConeDodgeMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "dungeon lead dodge") {}

    float GetValue(Action* action) override;

private:
    DungeonLead::ConeCastReader m_reader;
};

namespace DungeonLead
{
    // From the world thread, once per tick: writes the cone_dodge events the bots' ticks queued and closes
    // out a cast whose bot has not been seen since (it died, left the map).
    void FlushConeDodgeEvents();
}

#endif
