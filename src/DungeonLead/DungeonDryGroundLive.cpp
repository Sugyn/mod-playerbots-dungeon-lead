/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonDryGroundLive.h"

#include "DungeonDryGround.h"
#include "DungeonLeadKernels.h"
#include "Map.h"
#include "MapCollisionData.h"
#include "MapDefines.h"
#include "PathGenerator.h"
#include "Player.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
    // The kinds of ground a way out of the water keeps out of (it swims, so water is left in): the ground of the lava and
    // slime, and the steep ground (the slopes of 50 to 60 degrees that the mesh extractor tags; the core's player filter
    // includes them, a client does not climb them). The way then answers to the slope check of its points (PathClimbable).
    constexpr uint16 kWetTerrain = NAV_WATER | NAV_MAGMA | NAV_SLIME;
    constexpr uint16 kDryExclude = kWetTerrain | NAV_GROUND_STEEP;
    constexpr uint16 kSwimExclude = NAV_MAGMA | NAV_SLIME | NAV_GROUND_STEEP;
    // The search for the nearest dry spot from the water: the dry polygons within this reach, the nearest few (a
    // spot at the waterline counts double against one above or below it) tried in turn, each one only when a
    // complete way leads to it from where the unit is; the spots tried are at least kExitSpacingYd apart.
    constexpr float kExitReachYd = 40.f, kExitReachHeightYd = 15.f, kExitSpacingYd = 4.f;
    constexpr int kExitPolys = 1024, kExitTries = 4;
    // The reach of the nearest dry ground when no complete way leads to any spot (NearestDryGround), in every direction.
    constexpr float kDryNearestReachYd = 40.f;

    // Whether the path generator found a complete way: no mesh at all (a map without one, a flying or swimming unit), no
    // path, or a path that stops short or starts or ends far from the mesh is no complete way.
    bool IsCompletePath(PathGenerator const& gen)
    {
        PathType const type = gen.GetPathType();
        return !(type & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_INCOMPLETE | PATHFIND_SHORTCUT | PATHFIND_FARFROMPOLY |
                         PATHFIND_SHORT));
    }

    // The path of `p` to the spot, with the ground in `exclude` kept out of the search (0: the core's filter for a
    // player); true when the way is complete, the points in `pts`.
    bool BuildPath(Player* p, float x, float y, float z, uint16 exclude, std::vector<DungeonLeadKernel::PathPoint>& pts)
    {
        PathGenerator gen(p);
        if (exclude)
            gen.SetExcludeFlags(exclude);
        gen.CalculatePath(x, y, z);
        bool const complete = IsCompletePath(gen);
        pts.clear();
        if (!(gen.GetPathType() & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH)))
            for (G3D::Vector3 const& v : gen.GetPath())
                pts.push_back({v.x, v.y, v.z});
        return complete;
    }

    // The mesh does not know the water of a building or a cave model: the floor of such a pool is plain ground to it, and the
    // ground nearest to a unit on that floor is the floor itself. So a spot counts as dry only when the map says so there.
    bool SpotDry(Player* p, float const* pt)  // Detour order (y, z, x)
    {
        return !p->GetMap()->IsInWater(p->GetPhaseMask(), pt[2], pt[0], pt[1] + DungeonLeadKernel::kDrySpotWadeYd,
                                       p->GetCollisionHeight());
    }

    // The spots of the dry search for the polygons: the point of each nearest to `from` and, for a polygon that runs from
    // the water up the shore, its centre. In the order in which they are tried.
    std::vector<DungeonLeadKernel::DrySpot> DrySpots(dtNavMeshQuery const* query, dtPolyRef const* polys, int count, float const* from)
    {
        std::vector<DungeonLeadKernel::DrySpot> spots;
        spots.reserve(size_t(count) * 2);
        dtNavMesh const* mesh = query->getAttachedNavMesh();
        for (int i = 0; i < count; ++i)
        {
            float pt[3];
            bool over = false;
            if (!dtStatusFailed(query->closestPointOnPoly(polys[i], from, pt, &over)))
                spots.push_back(DungeonLeadKernel::MakeDrySpot(from, pt));
            dtMeshTile const* tile = nullptr;
            dtPoly const* poly = nullptr;
            if (!mesh || dtStatusFailed(mesh->getTileAndPolyByRef(polys[i], &tile, &poly)) || !poly->vertCount)
                continue;
            float c[3] = {0.f, 0.f, 0.f};
            for (int v = 0; v < poly->vertCount; ++v)
                for (int k = 0; k < 3; ++k)
                    c[k] += tile->verts[size_t(poly->verts[v]) * 3 + k] / float(poly->vertCount);
            if (!dtStatusFailed(query->closestPointOnPoly(polys[i], c, pt, &over)))
                spots.push_back(DungeonLeadKernel::MakeDrySpot(from, pt));
        }
        DungeonLeadKernel::SortDrySpots(spots);
        return spots;
    }

    // The path of a swimming `p` to the nearest dry ground it can get to by a complete way. False when there is none.
    bool BuildExitPath(Player* p, std::vector<DungeonLeadKernel::PathPoint>& pts)
    {
        Map* map = p->GetMap();
        if (!map)
            return false;
        dtNavMeshQuery const* query = map->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
        if (!query)
            return false;
        dtQueryFilter filter;
        filter.setIncludeFlags(NAV_GROUND);
        filter.setExcludeFlags(kWetTerrain);
        float const from[3] = {p->GetPositionY(), p->GetPositionZ(), p->GetPositionX()};  // Detour order (y, z, x)
        float const ext[3] = {kExitReachYd, kExitReachHeightYd, kExitReachYd};
        dtPolyRef polys[kExitPolys];
        int count = 0;
        if (dtStatusFailed(query->queryPolygons(from, ext, &filter, polys, &count, kExitPolys)) || count <= 0)
            return false;
        std::vector<DungeonLeadKernel::DrySpot> const spots = DrySpots(query, polys, count, from);
        float tried[kExitTries][3];
        int triedCount = 0;
        for (DungeonLeadKernel::DrySpot const& sp : spots)
        {
            if (triedCount >= kExitTries)
                break;
            bool near = false;
            for (int k = 0; k < triedCount && !near; ++k)
                near = std::pow(sp.pt[0] - tried[k][0], 2.f) + std::pow(sp.pt[2] - tried[k][2], 2.f) <
                       kExitSpacingYd * kExitSpacingYd;
            if (near || !SpotDry(p, sp.pt))
                continue;
            std::copy(sp.pt, sp.pt + 3, tried[triedCount++]);
            // a candidate whose way is not complete, or climbs more than a player can walk, is passed over for the next
            if (BuildPath(p, sp.pt[2], sp.pt[0], sp.pt[1], kSwimExclude, pts) &&
                DungeonLeadKernel::PathClimbable(pts.data(), pts.size()))
                return true;
        }
        return false;
    }
}

bool DungeonLead::NearestDryGround(Player* p, float& x, float& y, float& z, bool* byPath)
{
    if (!p || !p->GetMap())
        return false;
    std::vector<DungeonLeadKernel::PathPoint> pts;
    if (BuildExitPath(p, pts) && !pts.empty())
    {
        x = pts.back().x;
        y = pts.back().y;
        z = pts.back().z;
        if (byPath)
            *byPath = true;
        return true;
    }
    dtNavMeshQuery const* query = p->GetMap()->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
    if (!query)
        return false;
    dtQueryFilter filter;
    filter.setIncludeFlags(NAV_GROUND);
    filter.setExcludeFlags(kDryExclude);
    float const from[3] = {p->GetPositionY(), p->GetPositionZ(), p->GetPositionX()};  // Detour order (y, z, x)
    float const ext[3] = {kDryNearestReachYd, kDryNearestReachYd, kDryNearestReachYd};
    dtPolyRef polys[kExitPolys];
    int count = 0;
    if (dtStatusFailed(query->queryPolygons(from, ext, &filter, polys, &count, kExitPolys)) || count <= 0)
        return false;
    std::vector<DungeonLeadKernel::DrySpot> const spots = DrySpots(query, polys, count, from);
    int const pick = DungeonLeadKernel::FirstDrySpot(spots, [&](DungeonLeadKernel::DrySpot const& sp) { return SpotDry(p, sp.pt); });
    if (pick < 0)
        return false;
    x = spots[size_t(pick)].pt[2];
    y = spots[size_t(pick)].pt[0];
    z = spots[size_t(pick)].pt[1];
    if (byPath)
        *byPath = false;
    return true;
}
