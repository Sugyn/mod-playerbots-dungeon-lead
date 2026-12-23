// Unit tests for src/DungeonLead/DungeonScanKernels.h - no worldserver needed.
// Called from main() of test_kernels.cpp.

#include "DungeonScanKernels.h"

#include <cmath>
#include <cstdio>

using namespace DungeonLeadKernel;

namespace
{
    int* g_checks = nullptr;
    int* g_failures = nullptr;

    void Check(bool ok, char const* what)
    {
        ++*g_checks;
        if (!ok)
        {
            ++*g_failures;
            std::printf("FAIL: %s\n", what);
        }
    }

    bool Near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }

    std::vector<ScanPoint> Line(float len)
    {
        return {{0.f, 0.f, 0.f}, {len, 0.f, 0.f}};
    }

    void TestPathBasics()
    {
        std::vector<ScanPoint> const l = {{0, 0, 0}, {3, 4, 0}, {3, 4, 12}};
        Check(Near(ScanPathLength(l), 17.f), "path length sums the pieces");
        Check(ScanPathLength({}) == 0.f, "empty path has no length");
        ScanPoint const mid = ScanPointAlong(l, 2.5f);
        Check(Near(mid.x, 1.5f) && Near(mid.y, 2.f), "point along inside the first piece");
        ScanPoint const up = ScanPointAlong(l, 11.f);
        Check(Near(up.x, 3.f) && Near(up.z, 6.f), "point along on the second piece");
        ScanPoint const past = ScanPointAlong(l, 99.f);
        Check(Near(past.z, 12.f), "point past the end is the end");
        Check(Near(ScanDist2d({0, 0, 5}, {3, 4, 9}), 5.f), "2d distance ignores height");
    }

    void TestHops()
    {
        std::vector<ScanPoint> const hops = ScanHops(Line(100.f), 25.f);
        Check(hops.size() == 4, "100 yd at 25 yd spacing: 25, 50, 75 and the end");
        Check(Near(hops[0].x, 25.f) && Near(hops.back().x, 100.f), "hops start one spacing out and end at the end");
        std::vector<ScanPoint> const odd = ScanHops(Line(60.f), 25.f);
        Check(odd.size() == 3 && Near(odd[1].x, 50.f) && Near(odd[2].x, 60.f), "a short last piece ends at the end");
        std::vector<ScanPoint> const nearEnd = ScanHops(Line(51.f), 25.f);
        Check(nearEnd.size() == 2 && Near(nearEnd[1].x, 51.f), "no hop within a quarter spacing of the end");
        Check(ScanHops(Line(10.f), 25.f).size() == 1, "a path shorter than the spacing is one hop");
        Check(ScanHops({{0, 0, 0}}, 25.f).empty(), "a one-point path has no hops");
        Check(ScanHops(Line(10.f), 0.f).empty(), "no spacing, no hops");
    }

    void TestRays()
    {
        std::vector<ScanRay> const rays = ScanRays({{0, 0, 0}, {30, 0, 0}, {30, 20, 0}}, 12.f, 1.f);
        Check(rays.size() == 3 + 2, "30 yd in 12 yd rays is 3, 20 yd is 2");
        Check(Near(rays[0].a.z, 1.f) && Near(rays[0].b.x, 10.f), "rays are lifted and equal parts");
        Check(Near(rays[3].alongStart, 30.f) && Near(rays[4].alongStart, 40.f), "second piece rays start where the first ended");
        Check(ScanRays({{0, 0, 0}, {0, 0, 0}}, 12.f, 1.f).empty(), "a zero-length piece gives no ray");
        Check(ScanRays(Line(10.f), 0.f, 1.f).empty(), "no max length, no rays");
        std::vector<ScanRay> const steep = ScanRays({{0, 0, 0}, {0, 0, 24}}, 12.f, 0.5f);
        Check(steep.size() == 2 && Near(steep[1].b.z, 24.5f), "a climb is cut by its 3D length");
    }

    void TestResume()
    {
        ScanPoint next;
        Check(ScanResumeAfterHit({10, 0, 0}, {20, 0, 0}, 0.6f, next) && Near(next.x, 10.6f), "resume just behind the hit");
        Check(!ScanResumeAfterHit({19.7f, 0, 0}, {20, 0, 0}, 0.6f, next), "nothing left after a hit at the end");
        Check(!ScanResumeAfterHit({20, 0, 0}, {20, 0, 0}, 0.6f, next), "zero rest is nothing left");
    }

    void TestMergeHits()
    {
        std::vector<ScanHit> hits = {{40.f, 7, 1, 2, 3}, {41.f, 7, 1, 2, 3}, {10.f, 9, 0, 0, 0}, {41.5f, 7, 1, 2, 3},
                                     {90.f, 7, 5, 5, 5}};
        std::vector<ScanBlock> const b = ScanMergeHits(hits, 6.f);
        Check(b.size() == 3, "two faces of one door and a far hit of the same key are three blockers");
        Check(b[0].key == 9 && Near(b[0].firstAlong, 10.f), "blockers are in path order");
        Check(b[1].key == 7 && b[1].hits == 3 && Near(b[1].lastAlong, 41.5f), "hits within the gap merge");
        Check(b[2].key == 7 && Near(b[2].firstAlong, 90.f), "a hit of the same thing far along is its own blocker");
        Check(ScanMergeHits({}, 6.f).empty(), "no hits, no blockers");
        std::vector<ScanHit> const two = {{5.f, 1, 0, 0, 0}, {6.f, 2, 0, 0, 0}};
        Check(ScanMergeHits(two, 6.f).size() == 2, "different things never merge");
    }

    std::vector<ScanRouteRow> DoorRows()
    {
        ScanRouteRow door;
        door.step = 4;
        door.isDoor = true;
        door.entry = 500;
        door.x = 100.f;
        door.y = 100.f;
        ScanRouteRow boss;
        boss.step = 2;
        boss.entry = 600;
        boss.x = 10.f;
        boss.y = 10.f;
        return {boss, door};
    }

    void TestJudgeBlock()
    {
        std::vector<ScanRouteRow> const rows = DoorRows();
        Check(ScanJudgeBlock(500, 101.f, 100.f, rows, 4, 5, 3.f, 60.f) == ScanCover::DoorRowBefore,
              "a leg that starts at the door row is covered");
        Check(ScanJudgeBlock(500, 101.f, 100.f, rows, 7, 8, 3.f, 60.f) == ScanCover::DoorRowBefore,
              "a door row long before covers a later leg");
        Check(ScanJudgeBlock(500, 101.f, 100.f, rows, 3, 4, 52.f, 55.f) == ScanCover::DoorRowAtArrival,
              "the leg that ends at the door row is covered near its end");
        Check(ScanJudgeBlock(500, 101.f, 100.f, rows, 3, 4, 10.f, 55.f) == ScanCover::None,
              "the same leg is not covered for a door far from its end");
        Check(ScanJudgeBlock(500, 101.f, 100.f, rows, 1, 2, 3.f, 60.f) == ScanCover::None,
              "a door row later than the leg does not open the door for it");
        Check(ScanJudgeBlock(501, 101.f, 100.f, rows, 7, 8, 3.f, 60.f) == ScanCover::None, "another entry is not opened");
        Check(ScanJudgeBlock(500, 130.f, 100.f, rows, 7, 8, 3.f, 60.f) == ScanCover::None,
              "a blocker of the entry far from the row's spot is another door");
        Check(ScanJudgeBlock(500, 101.f, 100.f, {}, 7, 8, 3.f, 60.f) == ScanCover::None, "a route with no rows opens nothing");
        Check(ScanJudgeBlock(600, 10.f, 10.f, rows, 7, 8, 3.f, 60.f) == ScanCover::None, "a boss row is not a door row");
        Check(std::string(ToString(ScanCover::DoorRowBefore)) == "door_row_before", "cover names");
    }

    void TestApproaches()
    {
        std::vector<ScanPoint> const path = Line(100.f);
        Check(ScanNearPath(path, 50.f, 10.f, 12.f), "a creature 10 yd off the path is near it");
        Check(!ScanNearPath(path, 50.f, 20.f, 12.f), "a creature 20 yd off is not");
        Check(ScanNearPath(path, 110.f, 0.f, 12.f), "past the end within reach is near");
        Check(ScanNearPath({{0, 0, 0}}, 3.f, 4.f, 5.f), "a one-point path is a point");
        Check(!ScanNearPath({}, 0.f, 0.f, 5.f), "no path is near nothing");

        std::vector<ScanApproach> const a = ScanApproaches(path, {50.f, 8.f, 0.f}, 14.f, 1.f, 3, 4.f);
        Check(!a.empty() && Near(a[0].dist, 8.f, 0.1f) && Near(a[0].along, 50.f, 0.6f), "the nearest spot is straight across");
        Check(a.size() <= 3, "at most the asked number of spots");
        for (size_t i = 1; i < a.size(); ++i)
            Check(std::fabs(a[i].along - a[0].along) >= 4.f, "spots are spaced along the path");
        Check(ScanApproaches(path, {50.f, 8.f, 5.f}, 14.f, 1.f, 3, 4.f).empty(), "a creature 5 yd above is out of vertical reach");
        Check(ScanApproaches(path, {50.f, 20.f, 0.f}, 14.f, 1.f, 3, 4.f).empty(), "out of range");
        Check(ScanApproaches(path, {50.f, 0.f, 0.f}, 0.f, 1.f, 3, 4.f).empty(), "no range, no approach");
        Check(ScanApproaches({}, {50.f, 0.f, 0.f}, 10.f, 1.f, 3, 4.f).empty(), "no path, no approach");
        std::vector<ScanApproach> const endHit = ScanApproaches(path, {104.f, 0.f, 0.f}, 6.f, 7.f, 2, 1.f);
        Check(!endHit.empty() && Near(endHit[0].along, 100.f), "the end of the path is always considered");
    }

    void TestPathContinues()
    {
        Check(ScanPathContinues({50, 0, 0}, {100, 0, 0}, 20, 4.f, 0, 6), "a path that stops 50 yd short is walked on");
        Check(!ScanPathContinues({99, 0, 0}, {100, 0, 0}, 20, 4.f, 0, 6), "a path that ends at the target is done");
        Check(!ScanPathContinues({50, 0, 0}, {100, 0, 0}, 20, 4.f, 6, 6), "the number of continuations is bounded");
        Check(!ScanPathContinues({0, 0, 0}, {100, 0, 0}, 0, 4.f, 0, 6), "a path with no points is not continued");
        ScanPoint const row{1, 2, 3}, drop{4, 5, 6};
        Check(ScanLegStart(row, false, drop).x == 1.f && ScanLegStart(row, true, drop).x == 4.f,
              "a leg after a jump row starts at the landing");
    }

    void TestHop()
    {
        ScanHopFacts f;
        f.distToSpot = 1.f;
        Check(DecideScanHop(f) == ScanHop::Arrived, "within reach is arrived");
        f.beingTeleported = true;
        Check(DecideScanHop(f) == ScanHop::Wait, "still teleporting is a wait");
        f.beingTeleported = false;
        f.distToSpot = 40.f;
        f.msSinceOrder = 1000;
        Check(DecideScanHop(f) == ScanHop::Wait, "not there yet, inside the time");
        f.msSinceOrder = kScanHopTimeoutMs;
        Check(DecideScanHop(f) == ScanHop::Retry, "not there in time is a retry");
        f.retries = kScanHopMaxRetries;
        Check(DecideScanHop(f) == ScanHop::Failed, "out of retries fails");
        ScanHopFacts off;
        off.onMap = false;
        off.distToSpot = 0.f;
        off.msSinceOrder = 100;
        Check(DecideScanHop(off) == ScanHop::Wait, "off the map is never arrived");
        Check(ScanAccountRank(0, 0) < ScanAccountRank(1, 5) && ScanAccountRank(1, 5) < ScanAccountRank(1, 9) &&
                  ScanAccountRank(1, 9) < ScanAccountRank(2, 1),
              "the accounts with the fewest entries come first, then the one that entered longest ago");
        Check(!ScanEntriesExhausted(4, 5) && ScanEntriesExhausted(5, 5) && !ScanEntriesExhausted(50, 0),
              "the hourly entry limit");
        Check(ScanWithinBudget(1999, 2000) && !ScanWithinBudget(2000, 2000), "the budget is a strict bound");
        Check(std::string(ToString(ScanEnd::HopFailed)) == "hop_failed" && std::string(ToString(ScanEnd::Complete)) == "complete",
              "end names");
    }

    void TestBossEntries()
    {
        std::vector<uint32_t> const a = ScanBossEntries(642, "Sneed pops out after the shredder dies; encounter=643");
        Check(a.size() == 2 && a[0] == 642 && a[1] == 643, "a boss row with an encounter note stands for both units");
        std::vector<uint32_t> const b = ScanBossEntries(100, "encounter=7/8/9 and more");
        Check(b.size() == 4 && b[3] == 9, "several entries");
        Check(ScanBossEntries(100, "no marker").size() == 1, "no marker, one entry");
        Check(ScanBossEntries(100, "encounter=").size() == 1, "an empty marker adds nothing");
    }
}

void RunScanTests(int& checks, int& failures)
{
    g_checks = &checks;
    g_failures = &failures;
    TestPathBasics();
    TestHops();
    TestRays();
    TestResume();
    TestMergeHits();
    TestJudgeBlock();
    TestApproaches();
    TestPathContinues();
    TestHop();
    TestBossEntries();
}
