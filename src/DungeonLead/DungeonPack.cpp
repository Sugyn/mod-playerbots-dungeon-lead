/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPack.h"

#include "Creature.h"
#include "DungeonRouteMgr.h"
#include "CreatureData.h"
#include "Group.h"
#include "ObjectMgr.h"
#include "Player.h"

#include <algorithm>
#include <list>

namespace
{
    // How far from the bot the grid search reaches, and how far from the pack position a creature
    // may stand and still count as part of it - the same 150 yd the route walk uses.
    constexpr float kPackProbeRange = 150.0f;
    constexpr float kPackMemberRadius = DungeonPacks::kMemberRadius;

    // Where the creature spawns - the static spawn data. Its home position is rewritten by waypoint
    // and formation movement and when it engages, so it follows a patrol; only a unit with no spawn
    // data (a summon) falls back to it.
    float SpawnDistanceTo(Creature const* c, float x, float y, float z)
    {
        CreatureData const* spawn = c->GetSpawnId() ? sObjectMgr->GetCreatureData(c->GetSpawnId()) : nullptr;
        if (spawn)
            return Position(spawn->posX, spawn->posY, spawn->posZ).GetExactDist(x, y, z);
        return c->GetHomePosition().GetExactDist(x, y, z);
    }

    float SpawnDistance(Creature const* c, DungeonPack const& pack)
    {
        return SpawnDistanceTo(c, pack.x, pack.y, pack.z);
    }

    bool SpawnOffLevel(Creature const* c, DungeonPack const& pack)
    {
        CreatureData const* spawn = c->GetSpawnId() ? sObjectMgr->GetCreatureData(c->GetSpawnId()) : nullptr;
        Position const at = spawn ? Position(spawn->posX, spawn->posY, spawn->posZ) : Position(c->GetHomePosition());
        return DungeonLeadKernel::SpawnOnOtherLevel(at.GetExactDist2d(pack.x, pack.y), at.GetPositionZ() - pack.z);
    }

    bool UnitFell(Creature const* c, DungeonPack const& pack)
    {
        Position const& home = c->GetHomePosition();
        return DungeonLeadKernel::UnitFellFromRow(pack.optional, pack.bossPack, c->IsInCombat(),
                                                  c->GetDefaultMovementType() == WAYPOINT_MOTION_TYPE, c->CanFly(),
                                                  c->GetExactDist2d(home.GetPositionX(), home.GetPositionY()),
                                                  c->GetPositionZ() - home.GetPositionZ());
    }
}

DungeonPack DungeonPacks::ForStep(DungeonRoute const& route, uint32_t stepIndex, uint32_t spotIndex)
{
    DungeonPack pack;
    if (stepIndex >= route.steps.size())
        return pack;
    DungeonRouteStep const& step = route.steps[stepIndex];
    DungeonRouteNodeType const type = step.NodeType();
    // a door's entry is a game object, not creatures to fight
    if (!step.HasPosition() || type == DungeonRouteNodeType::Travel || step.IsInteractionStep())
        return pack;

    pack.id = stepIndex + 1;
    pack.type = type;
    pack.name = step.boss;
    pack.expectedEntries.push_back(step.entry);
    pack.x = step.x;
    pack.y = step.y;
    pack.z = step.z;
    if (spotIndex < step.spawnSpots.size())
    {
        pack.x = step.spawnSpots[spotIndex].x;
        pack.y = step.spawnSpots[spotIndex].y;
        pack.z = step.spawnSpots[spotIndex].z;
    }
    pack.probeRadius = kPackProbeRange;
    pack.bossPack = type == DungeonRouteNodeType::Boss;
    pack.entryKillMemory = EntryKillMemoryEligible(step.kind, step.entry);
    pack.hasStand = step.hasStand;
    pack.standX = step.standX;
    pack.standY = step.standY;
    pack.standZ = step.standZ;
    pack.optional = !step.IsMandatory();
    return pack;
}

DungeonRouteStep const* DungeonPacks::RouteBossRow(DungeonRoute const& route, Creature const* c)
{
    for (DungeonRouteStep const& step : route.steps)
    {
        if (step.entry != c->GetEntry())
            continue;
        // a boss row names every unit of its entry: no position to measure
        float dist = 0.f;
        if (step.kind != DungeonRouteKind::Boss)
        {
            dist = SpawnDistanceTo(c, step.x, step.y, step.z);
            for (DungeonRouteStep::SpawnSpot const& spot : step.spawnSpots)
                dist = std::min(dist, SpawnDistanceTo(c, spot.x, spot.y, spot.z));
        }
        if (::IsRouteBossUnit(step.kind, step.entry, c->GetEntry(), dist, kMemberRadius))
            return &step;
    }
    return nullptr;
}

bool DungeonPacks::IsRouteBossUnit(DungeonRoute const& route, Creature const* c)
{
    return RouteBossRow(route, c) != nullptr;
}

bool DungeonPacks::HeroicRowKilled(uint32_t instanceId, DungeonRouteStep const& step)
{
    if (!PositionKillMemory(step.kind, step.entry))
        return false;
    if (sDungeonRouteMgr.KilledNear(instanceId, step.entry, step.x, step.y, step.z, kMemberRadius))
        return true;
    for (DungeonRouteStep::SpawnSpot const& spot : step.spawnSpots)
        if (sDungeonRouteMgr.KilledNear(instanceId, step.entry, spot.x, spot.y, spot.z, kMemberRadius))
            return true;
    return false;
}

DungeonBossStrategy DungeonPacks::BossStrategyFor(DungeonPack const& pack, Creature const* boss, float leashRadius)
{
    DungeonBossStrategy s;
    s.bossEntry = pack.expectedEntries.empty() ? 0 : pack.expectedEntries.front();
    Position const& home = boss ? boss->GetHomePosition() : Position(pack.x, pack.y, pack.z);
    s.tankX = home.GetPositionX();
    s.tankY = home.GetPositionY();
    s.tankZ = home.GetPositionZ();
    s.leashRadius = leashRadius;
    return s;
}

DungeonPackSighting DungeonPacks::Observe(Player* bot, DungeonPack const& pack, uint32_t instanceId,
                                          std::vector<ObjectGuid> const& locked)
{
    DungeonPackSighting sighting;
    if (!pack.Exists())
        return sighting;

    // Candidate units: the expected entries around the bot (filtered to the pack's area), and
    // everything currently attacking a party member.
    std::vector<Creature*> units;
    // an enemy the session left out of its combat rule is neither a member nor an add of any pack
    static std::vector<DungeonLeadKernel::StuckIgnoreEntry> const none;
    std::vector<DungeonLeadKernel::StuckIgnoreEntry> const& ignored =
        sDungeonRouteMgr.HasState(bot->GetGUID()) ? sDungeonRouteMgr.State(bot->GetGUID()).stuckIgnored : none;
    auto addUnit = [&](Creature* c)
    {
        if (c && !DungeonLeadKernel::StuckIgnored(ignored, c->GetGUID().GetRawValue()) &&
            std::find(units.begin(), units.end(), c) == units.end())
            units.push_back(c);
    };
    for (uint32_t entry : pack.expectedEntries)
    {
        // Trash entries repeat across spatially distinct packs (several stops of the same entry) -
        // only a boss step's own kill is remembered instance-wide.
        if (pack.entryKillMemory && sDungeonRouteMgr.IsStepKilled(instanceId, entry))
            sighting.observation.rememberedKilled = true;
        // a heroic_only row: its own unit's death, by where it spawned (the same entry elsewhere does not count)
        if (pack.bossPack && !pack.entryKillMemory &&
            sDungeonRouteMgr.KilledNear(instanceId, entry, pack.x, pack.y, pack.z, kPackMemberRadius))
            sighting.observation.rememberedKilled = true;
        // AzerothCore's grid search is centred on a WorldObject only, so search around the bot and
        // then keep what stands in the pack's area.
        std::list<Creature*> found;
        bot->GetCreatureListWithEntryInGrid(found, entry, kPackProbeRange);
        for (Creature* c : found)
            if (c->GetExactDist(pack.x, pack.y, pack.z) <= pack.probeRadius)
                addUnit(c);
    }
    std::vector<Unit const*> partyAttackers;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->GetSource(); member && member->GetMap() == bot->GetMap())
                for (Unit* attacker : member->getAttackers())
                    if (Creature* c = attacker ? attacker->ToCreature() : nullptr)
                    {
                        addUnit(c);
                        partyAttackers.push_back(c);
                    }

    std::vector<DungeonLeadKernel::PackUnitFacts> facts;
    std::vector<uint64_t> lockedIds;
    for (ObjectGuid const& g : locked)
        lockedIds.push_back(g.GetRawValue());
    for (Creature* c : units)
    {
        DungeonLeadKernel::PackUnitFacts f;
        f.id = c->GetGUID().GetRawValue();
        f.expectedEntry = std::find(pack.expectedEntries.begin(), pack.expectedEntries.end(), c->GetEntry()) !=
                          pack.expectedEntries.end();
        f.alive = c->IsAlive();
        f.inCombat = c->IsInCombat();
        f.attackingParty = std::find(partyAttackers.begin(), partyAttackers.end(), c) != partyAttackers.end();
        f.distToPack = c->GetExactDist(pack.x, pack.y, pack.z);
        f.spawnDistToPack = SpawnDistance(c, pack);
        f.otherLevel = SpawnOffLevel(c, pack);
        if (f.alive && f.expectedEntry && !f.attackingParty && UnitFell(c, pack))
        {
            f.alive = false;
            if (!f.otherLevel && f.spawnDistToPack <= kPackMemberRadius)
                ++sighting.fallen;
        }
        facts.push_back(f);
    }

    // A trash row whose own group is known dead is not satisfied by a far group of the same entry
    // (DungeonLeadKernel::ResolvePack); boss rows keep the nearest unit of their entry.
    bool rowKilled = false;
    if (!pack.bossPack)
        for (uint32_t entry : pack.expectedEntries)
            rowKilled = rowKilled || sDungeonRouteMgr.KilledNear(instanceId, entry, pack.x, pack.y, pack.z, kPackMemberRadius);
    DungeonLeadKernel::PackResolution const r =
        DungeonLeadKernel::ResolvePack(facts, lockedIds, kPackMemberRadius,
                                       DungeonLeadKernel::RowLeadLimit(pack.bossPack, pack.hasStand, kPackMemberRadius),
                                       rowKilled);
    bool const remembered = sighting.observation.rememberedKilled;
    sighting.observation = r.observation;
    sighting.observation.rememberedKilled = remembered;
    sighting.engagedAdds = uint32_t(r.adds.size());
    sighting.rejected = r.rejected;
    sighting.farRejected = r.farRejected;
    sighting.farRejectedYd = r.farRejectedYd;
    for (Creature* c : units)
    {
        uint64_t const id = c->GetGUID().GetRawValue();
        if (std::find(r.core.begin(), r.core.end(), id) != r.core.end())
            sighting.members.push_back(c->GetGUID());
        if (id == r.lead)
            sighting.firstAlive = c;
    }
    return sighting;
}
