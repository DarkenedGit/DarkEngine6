#include <gtest/gtest.h>

#include "AI/PathClusters.h"
#include "AI/Pathfinder.h"
#include "AI/Walkability.h"
#include "Terrain/HeightMap.h"

#include <cmath>

using namespace Dark::Math;
using namespace Dark::Terrain;
using namespace Dark::AI;

namespace
{
    constexpr int   kSamples = 769;
    constexpr float kLand    = 10.0f;
    constexpr float kWater   = 0.0f;

    HeightMap makeFlat(int samples)
    {
        HeightMap hm;
        EXPECT_TRUE(hm.create(static_cast<uint32_t>(samples), static_cast<uint32_t>(samples), 1.0f, 1.0f));
        hm.setOrigin(Vector3f{ 0, 0, 0 });
        for (int z = 0; z < samples; ++z)
        {
            for (int x = 0; x < samples; ++x)
                hm.setHeight(x, z, kLand);
        }
        return hm;
    }

    // A wall along sample row z that spans x in [from, to].
    void wallRow(HeightMap& hm, int z, int from, int to, float h = kWater)
    {
        for (int x = from; x <= to; ++x)
            hm.setHeight(x, z, h);
    }

    // Three full-width walls with the gaps alternating right, left, right: a serpentine of about 2400 cells.
    void buildSerpentine(HeightMap& hm)
    {
        wallRow(hm, 190, 0, 740);
        wallRow(hm, 380, 28, kSamples - 1);
        wallRow(hm, 570, 0, 740);
    }

    bool bakeMap(Walkability& w, const HeightMap& hm)
    {
        WalkabilityDesc d;
        d.heightMap  = &hm;
        d.waterLevel = 5.0f;
        return w.bake(d);
    }

    PathRequest serpentineRequest()
    {
        PathRequest req;
        req.startX = 10.5f;
        req.startZ = 10.5f;
        req.destX  = 10.5f;
        req.destZ  = 760.5f;
        return req;
    }

    // Every point is on a walkable cell and each consecutive pair is joined by a clear line.
    bool pathIsWalkable(const Walkability& w, const PathResult& p)
    {
        if (p.points.size() < 2)
            return false;
        for (size_t i = 0; i < p.points.size(); ++i)
        {
            if (!w.walkableWorld(p.points[i].x, p.points[i].z))
                return false;
            if (i == 0)
                continue;
            int ax = 0, az = 0, bx = 0, bz = 0;
            if (!w.worldToCell(p.points[i - 1].x, p.points[i - 1].z, ax, az) || !w.worldToCell(p.points[i].x, p.points[i].z, bx, bz))
                return false;
            if (!w.lineOfSight(ax, az, bx, bz))
                return false;
        }
        return true;
    }

    float pathLength(const PathResult& p)
    {
        float len = 0.0f;
        for (size_t i = 1; i < p.points.size(); ++i)
        {
            const float dx = p.points[i].x - p.points[i - 1].x;
            const float dz = p.points[i].z - p.points[i - 1].z;
            len += std::sqrt(dx * dx + dz * dz);
        }
        return len;
    }
} // namespace

TEST(PathCluster, SerpentineExhaustsTheFineBudgetButTheClusterSearchSucceeds)
{
    HeightMap hm = makeFlat(kSamples);
    buildSerpentine(hm);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    ASSERT_EQ(w.islandWorld(10.5f, 10.5f), w.islandWorld(10.5f, 760.5f));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));

    PathRequest fine = serpentineRequest();
    fine.clusterMode = PathClusterMode::Off;
    PathResult none;
    EXPECT_FALSE(pf.find(fine, none));
    EXPECT_GE(pf.lastExpanded(), kPathMaxExpansions / 2);

    PathResult out;
    ASSERT_TRUE(pf.find(serpentineRequest(), out));
    EXPECT_TRUE(pf.lastUsedClusters());
    EXPECT_TRUE(pathIsWalkable(w, out));
    EXPECT_NEAR(out.points.front().x, 10.5f, 1.0f);
    EXPECT_NEAR(out.points.back().z, 760.5f, 1.0f);
    EXPECT_GT(pathLength(out), 2000.0f);
    EXPECT_LE(pf.lastExpanded(), kPathMaxExpansions);
    EXPECT_GT(pf.clusters().lastCoarseExpanded(), 0);
    EXPECT_GE(pf.lastFailedFineExpanded(), kPathMaxExpansions / 2);
}

TEST(PathCluster, ForcedRefinedPathOnOpenGroundStaysNearStraight)
{
    HeightMap hm = makeFlat(kSamples);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathRequest req;
    req.startX = 20.5f;
    req.startZ = 30.5f;
    req.destX  = 700.5f;
    req.destZ  = 640.5f;
    req.clusterMode = PathClusterMode::Force;
    PathResult out;
    ASSERT_TRUE(pf.find(req, out));
    EXPECT_TRUE(pf.lastUsedClusters());
    EXPECT_TRUE(pathIsWalkable(w, out));
    const float dx = req.destX - req.startX;
    const float dz = req.destZ - req.startZ;
    EXPECT_LE(pathLength(out), 1.15f * std::sqrt(dx * dx + dz * dz));
}

TEST(PathCluster, PartialEdgeClusterOnAWideShortMapStillRoutes)
{
    HeightMap hm;
    ASSERT_TRUE(hm.create(21, 13, 1.0f, 1.0f));
    hm.setOrigin(Vector3f{ 0, 0, 0 });
    for (int z = 0; z < 13; ++z)
    {
        for (int x = 0; x < 21; ++x)
            hm.setHeight(x, z, kLand);
    }
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    EXPECT_EQ(w.cellsX(), 20);
    EXPECT_EQ(w.cellsZ(), 12);

    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathRequest req;
    req.startX      = w.cellCenterX(1);
    req.startZ      = w.cellCenterZ(1);
    req.destX       = w.cellCenterX(18);
    req.destZ       = w.cellCenterZ(10);
    req.clusterMode = PathClusterMode::Force;
    PathResult out;
    ASSERT_TRUE(pf.find(req, out));
    EXPECT_TRUE(pf.lastUsedClusters());
    EXPECT_TRUE(pathIsWalkable(w, out));
}

TEST(PathCluster, ShortTripsKeepTheFineSearch)
{
    HeightMap hm = makeFlat(kSamples);
    wallRow(hm, 100, 0, 150);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathRequest req;
    req.startX = 20.5f;
    req.startZ = 20.5f;
    req.destX  = 120.5f;
    req.destZ  = 180.5f;
    PathResult viaDefault;
    ASSERT_TRUE(pf.find(req, viaDefault));
    const int defaultExpanded = pf.lastExpanded();
    EXPECT_FALSE(pf.lastUsedClusters());
    PathRequest fineOnly = req;
    fineOnly.clusterMode = PathClusterMode::Off;
    PathResult fine;
    ASSERT_TRUE(pf.find(fineOnly, fine));
    EXPECT_EQ(pf.lastExpanded(), defaultExpanded);
    ASSERT_EQ(viaDefault.points.size(), fine.points.size());
    for (size_t i = 0; i < fine.points.size(); ++i)
    {
        EXPECT_FLOAT_EQ(viaDefault.points[i].x, fine.points[i].x);
        EXPECT_FLOAT_EQ(viaDefault.points[i].z, fine.points[i].z);
    }
}

TEST(PathCluster, AutoReturnsTheFineSearchPathUnchangedWhenItSucceeds)
{
    HeightMap hm = makeFlat(kSamples);
    wallRow(hm, 300, 100, 600);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathRequest req;
    req.startX = 20.5f;
    req.startZ = 30.5f;
    req.destX  = 700.5f;
    req.destZ  = 640.5f;
    PathResult viaAuto;
    ASSERT_TRUE(pf.find(req, viaAuto));
    EXPECT_FALSE(pf.lastUsedClusters());
    EXPECT_EQ(pf.lastFailedFineExpanded(), 0);
    const int autoExpanded = pf.lastExpanded();
    req.clusterMode        = PathClusterMode::Off;
    PathResult fine;
    ASSERT_TRUE(pf.find(req, fine));
    EXPECT_EQ(pf.lastExpanded(), autoExpanded);
    ASSERT_EQ(viaAuto.points.size(), fine.points.size());
    for (size_t i = 0; i < fine.points.size(); ++i)
    {
        EXPECT_FLOAT_EQ(viaAuto.points[i].x, fine.points[i].x);
        EXPECT_FLOAT_EQ(viaAuto.points[i].z, fine.points[i].z);
    }
}

TEST(PathCluster, ReusedScratchGivesTheSameClusterPath)
{
    HeightMap hm = makeFlat(kSamples);
    buildSerpentine(hm);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathResult first;
    ASSERT_TRUE(pf.find(serpentineRequest(), first));
    const int expanded = pf.lastExpanded();
    for (int i = 0; i < 4; ++i)
    {
        PathRequest other = serpentineRequest();
        other.destX       = 500.5f;
        other.destZ       = 300.5f;
        PathResult scratch;
        pf.find(other, scratch);
        PathResult again;
        ASSERT_TRUE(pf.find(serpentineRequest(), again));
        ASSERT_EQ(again.points.size(), first.points.size());
        for (size_t k = 0; k < first.points.size(); ++k)
        {
            EXPECT_FLOAT_EQ(again.points[k].x, first.points[k].x);
            EXPECT_FLOAT_EQ(again.points[k].z, first.points[k].z);
        }
        EXPECT_EQ(pf.lastExpanded(), expanded);
    }
}

TEST(PathCluster, AWallChangeRebuildsOnlyTheClustersAroundIt)
{
    HeightMap hm = makeFlat(kSamples);
    buildSerpentine(hm);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathResult before;
    ASSERT_TRUE(pf.find(serpentineRequest(), before));
    EXPECT_EQ(pf.clusters().lastRebuiltClusters(), pf.clusters().clusterCount());
    float maxLeftBefore = 0.0f;
    for (const Vector3f& p : before.points)
        maxLeftBefore = std::fmax(maxLeftBefore, p.x);
    EXPECT_GT(maxLeftBefore, 700.0f); // the first wall's gap is on the right

    // Close the first wall's gap on the right and open one on the left.
    wallRow(hm, 190, 741, kSamples - 1);
    wallRow(hm, 190, 0, 27, kLand);
    ASSERT_TRUE(bakeMap(w, hm));
    PathResult after;
    ASSERT_TRUE(pf.find(serpentineRequest(), after));
    EXPECT_TRUE(pf.lastUsedClusters());
    EXPECT_TRUE(pathIsWalkable(w, after));
    EXPECT_GT(pf.clusters().lastRebuiltClusters(), 0);
    EXPECT_LT(pf.clusters().lastRebuiltClusters(), pf.clusters().clusterCount() / 10);
    // The route now goes through the left gap of the first wall: no point sits right of x = 100 below the second wall.
    for (const Vector3f& p : after.points)
    {
        if (p.z < 375.0f)
        {
            EXPECT_LT(p.x, 100.0f);
        }
    }
}

TEST(PathCluster, InvalidateCellsRebuildsTheTouchedClusters)
{
    HeightMap hm = makeFlat(kSamples);
    buildSerpentine(hm);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    PathClusterGraph graph;
    graph.sync(w);
    EXPECT_EQ(graph.lastRebuiltClusters(), graph.clusterCount());
    graph.sync(w);
    EXPECT_EQ(graph.lastRebuiltClusters(), 0);
    graph.invalidateCells(300, 300, 301, 301);
    graph.sync(w);
    EXPECT_GE(graph.lastRebuiltClusters(), 1);
    EXPECT_LE(graph.lastRebuiltClusters(), 5);
    graph.sync(w);
    EXPECT_EQ(graph.lastRebuiltClusters(), 0);

    const int        cellsX = w.cellsX();
    std::vector<int> wp;
    EXPECT_TRUE(graph.route(w, 10 * cellsX + 10, 760 * cellsX + 10, wp));
    EXPECT_FALSE(graph.route(w, 10 * cellsX + 10, 12 * cellsX + 12, wp)); // same cluster
}

TEST(PathCluster, AnUnreachableGoalStillFailsWithClusters)
{
    HeightMap hm = makeFlat(kSamples);
    wallRow(hm, 380, 0, kSamples - 1);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathResult out;
    EXPECT_FALSE(pf.find(serpentineRequest(), out));
    EXPECT_FALSE(pf.lastUsedClusters());
    EXPECT_TRUE(out.points.empty());
}

TEST(PathCluster, ForcedModeFallsBackToTheFineSearchWhenTheGraphCannotRoute)
{
    HeightMap hm = makeFlat(65);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathRequest req;
    req.startX      = 2.5f;
    req.startZ      = 2.5f;
    req.destX       = 9.5f;
    req.destZ       = 9.5f; // same 16-cell cluster as the start
    req.clusterMode = PathClusterMode::Force;
    PathResult out;
    ASSERT_TRUE(pf.find(req, out));
    EXPECT_FALSE(pf.lastUsedClusters());
    EXPECT_GT(pf.lastExpanded(), 0);
}

TEST(PathCluster, TheFirstLongTripBuildsEdgesLazilyWithoutPrepare)
{
    HeightMap hm = makeFlat(kSamples);
    buildSerpentine(hm);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    PathResult first;
    ASSERT_TRUE(pf.find(serpentineRequest(), first));
    EXPECT_TRUE(pf.lastUsedClusters());
    EXPECT_GT(pf.clusters().lastLazyEdgeClusters(), 0);
    PathResult second;
    ASSERT_TRUE(pf.find(serpentineRequest(), second));
    EXPECT_EQ(pf.clusters().lastLazyEdgeClusters(), 0);
}

TEST(PathCluster, ALongTripAfterPrepareRebuildsNothing)
{
    HeightMap hm = makeFlat(kSamples);
    buildSerpentine(hm);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));

    Pathfinder lazy;
    ASSERT_TRUE(lazy.bind(&w));
    PathResult expected;
    ASSERT_TRUE(lazy.find(serpentineRequest(), expected));

    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    EXPECT_EQ(pf.clusters().nodeCount(), 0);
    pf.prepareClusters();
    EXPECT_GT(pf.clusters().nodeCount(), 0);
    EXPECT_EQ(pf.clusters().lastRebuiltClusters(), pf.clusters().clusterCount());
    EXPECT_EQ(pf.clusters().pendingEdgeClusters(), 0);

    PathResult out;
    ASSERT_TRUE(pf.find(serpentineRequest(), out));
    EXPECT_TRUE(pf.lastUsedClusters());
    EXPECT_EQ(pf.clusters().lastRebuiltClusters(), 0);
    EXPECT_EQ(pf.clusters().lastLazyEdgeClusters(), 0);
    EXPECT_EQ(pf.clusters().pendingEdgeClusters(), 0);
    ASSERT_EQ(out.points.size(), expected.points.size());
    for (size_t i = 0; i < out.points.size(); ++i)
    {
        EXPECT_FLOAT_EQ(out.points[i].x, expected.points[i].x);
        EXPECT_FLOAT_EQ(out.points[i].z, expected.points[i].z);
    }
}

TEST(PathCluster, PrepareAfterARebakeLeavesNoLazyWork)
{
    HeightMap hm = makeFlat(kSamples);
    buildSerpentine(hm);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    Pathfinder pf;
    ASSERT_TRUE(pf.bind(&w));
    pf.prepareClusters();
    pf.prepareClusters(); // a second call with nothing changed rebuilds nothing
    EXPECT_EQ(pf.clusters().lastRebuiltClusters(), 0);
    EXPECT_EQ(pf.clusters().pendingEdgeClusters(), 0);

    wallRow(hm, 190, 741, kSamples - 1);
    wallRow(hm, 190, 0, 27, kLand);
    ASSERT_TRUE(bakeMap(w, hm));
    pf.prepareClusters();
    EXPECT_GT(pf.clusters().lastRebuiltClusters(), 0);
    EXPECT_EQ(pf.clusters().pendingEdgeClusters(), 0);

    PathResult out;
    ASSERT_TRUE(pf.find(serpentineRequest(), out));
    EXPECT_TRUE(pf.lastUsedClusters());
    EXPECT_EQ(pf.clusters().lastLazyEdgeClusters(), 0);
    EXPECT_TRUE(pathIsWalkable(w, out));
}

TEST(PathCluster, PrepareWithoutABindOrAfterUnbindDoesNothing)
{
    Pathfinder pf;
    pf.prepareClusters();
    EXPECT_EQ(pf.clusters().nodeCount(), 0);

    HeightMap hm = makeFlat(65);
    Walkability w;
    ASSERT_TRUE(bakeMap(w, hm));
    ASSERT_TRUE(pf.bind(&w));
    pf.prepareClusters();
    EXPECT_GT(pf.clusters().nodeCount(), 0);
    pf.unbind();
    pf.prepareClusters();
    EXPECT_EQ(pf.clusters().nodeCount(), 0);
    EXPECT_EQ(pf.clusters().pendingEdgeClusters(), 0);
}
