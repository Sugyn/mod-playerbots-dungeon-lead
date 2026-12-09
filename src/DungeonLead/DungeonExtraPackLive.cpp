/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonExtraPackLive.h"

#include "CellImpl.h"
#include "Creature.h"
#include "Formations.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "MotionMaster.h"
#include "Player.h"
#include "Playerbots.h"

#include <algorithm>
#include <list>

namespace
{
    // How far from the opener the creatures are looked at: the longest chain of a pack that is still one pack is
    // a few links of 10 yd.
    constexpr float kScanYd = 45.0f;
}

namespace DungeonExtraPack
{
    Node HomeNode(Creature* c)
    {
        Node n;
        n.id = c->GetGUID().GetRawValue();
        Position const& h = c->GetHomePosition();
        n.x = h.GetPositionX();
        n.y = h.GetPositionY();
        n.z = h.GetPositionZ();
        n.formation = uint64_t(reinterpret_cast<uintptr_t>(c->GetFormation()));
        return n;
    }

    std::vector<Node> NearbyNodes(Player* bot, Creature* opener)
    {
        std::vector<Node> out;
        if (!bot || !opener)
            return out;
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(opener, bot, kScanYd);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(opener, units, check);
        Cell::VisitObjects(opener, searcher, kScanYd);
        std::vector<Creature*> found;
        for (Unit* u : units)
            // (a critter, a trigger or a unit nobody can attack between two packs does not make them one)
            if (Creature* c = u->ToCreature(); c && c != opener && !c->IsPet() && !c->IsTotem() && !c->IsCritter() &&
                                               !c->IsTrigger() && !c->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE))
                found.push_back(c);
        std::sort(found.begin(), found.end(),
                  [opener](Creature* a, Creature* b) { return opener->GetExactDist(a) < opener->GetExactDist(b); });
        out.push_back(HomeNode(opener));
        for (Creature* c : found)
        {
            if (out.size() >= kMaxNodes)
                break;
            out.push_back(HomeNode(c));
        }
        return out;
    }

    JoinFacts MakeJoin(Player* bot, Creature* c, Player* victim, uint32_t ms)
    {
        JoinFacts j;
        j.id = c->GetGUID().GetRawValue();
        j.hasSpawn = c->GetSpawnId() != 0;
        j.home = HomeNode(c);
        j.waypoint = c->GetDefaultMovementType() == WAYPOINT_MOTION_TYPE;
        j.fromHomeYd = c->GetExactDist2d(j.home.x, j.home.y);
        j.ms = ms;
        j.aggroYd = AggroYd(c->GetLevel(), bot->GetLevel());
        j.victimIsMember = victim != nullptr;
        j.victimIsTank = victim && PlayerbotAI::IsTank(victim);
        return j;
    }
}
