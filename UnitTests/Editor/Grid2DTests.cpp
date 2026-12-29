#include <gtest/gtest.h>

#include "EditorCore/Grid2D.h"
#include "Math/Vector2f.h"

using Dark::Grid2DCache;
using Dark::buildGridLines;
using Dark::Math::Vector2f;

namespace
{
    bool linesEmpty(const Dark::LineMeshData& data)
    {
        return data.positions.empty() && data.indices.empty();
    }
} // namespace

TEST(Grid2D, FirstBuildIsRequired)
{
    const Grid2DCache cache;
    EXPECT_TRUE(cache.needsRebuild(true, 1.0f, Vector2f(0.0f, 0.0f), Vector2f(96.0f, 22.0f)));
}

TEST(Grid2D, SameKeyDoesNotRebuild)
{
    Grid2DCache cache;
    const Vector2f min(0.0f, 0.0f);
    const Vector2f max(96.0f, 22.0f);
    cache.record(1.0f, min, max);
    EXPECT_FALSE(cache.needsRebuild(true, 1.0f, min, max));
    EXPECT_FALSE(cache.needsRebuild(true, 1.0f, min, max));
}

TEST(Grid2D, EachKeyComponentInvalidates)
{
    Grid2DCache cache;
    const Vector2f min(0.0f, 0.0f);
    const Vector2f max(96.0f, 22.0f);
    cache.record(1.0f, min, max);

    EXPECT_TRUE(cache.needsRebuild(true, 1.01f, min, max));

    Vector2f minX = min;
    minX.x += 0.01f;
    EXPECT_TRUE(cache.needsRebuild(true, 1.0f, minX, max));

    Vector2f minY = min;
    minY.y += 0.01f;
    EXPECT_TRUE(cache.needsRebuild(true, 1.0f, minY, max));

    Vector2f maxX = max;
    maxX.x += 0.01f;
    EXPECT_TRUE(cache.needsRebuild(true, 1.0f, min, maxX));

    Vector2f maxY = max;
    maxY.y += 0.01f;
    EXPECT_TRUE(cache.needsRebuild(true, 1.0f, min, maxY));

    EXPECT_FALSE(cache.needsRebuild(true, 1.0f, min, max));
}

TEST(Grid2D, HiddenGridDefersRebuild)
{
    Grid2DCache cache;
    const Vector2f min(0.0f, 0.0f);
    const Vector2f max(10.0f, 10.0f);
    EXPECT_FALSE(cache.needsRebuild(false, 1.0f, min, max));

    EXPECT_TRUE(cache.needsRebuild(true, 1.0f, min, max));
    cache.record(1.0f, min, max);

    Vector2f changed = max;
    changed.x = 12.0f;
    EXPECT_FALSE(cache.needsRebuild(false, 2.0f, min, changed));
    EXPECT_TRUE(cache.needsRebuild(true, 2.0f, min, changed));
    cache.record(2.0f, min, changed);
    EXPECT_FALSE(cache.needsRebuild(true, 2.0f, min, changed));
}

TEST(Grid2D, InvalidationForcesRebuild)
{
    Grid2DCache cache;
    const Vector2f min(0.0f, 0.0f);
    const Vector2f max(4.0f, 4.0f);
    cache.record(1.0f, min, max);
    cache.invalidate();
    EXPECT_TRUE(cache.needsRebuild(true, 1.0f, min, max));
}

TEST(Grid2D, CachesGridsWithoutMinorLines)
{
    Dark::LineMeshData minor;
    Dark::LineMeshData major;
    const Vector2f min(0.0f, 0.0f);
    const Vector2f max(0.25f, 0.25f);
    buildGridLines(minor, major, min, max, 1.0f);
    EXPECT_FALSE(linesEmpty(major));
    EXPECT_TRUE(linesEmpty(minor));

    Grid2DCache cache;
    cache.record(1.0f, min, max);
    EXPECT_FALSE(cache.needsRebuild(true, 1.0f, min, max));
}

TEST(Grid2D, CachesEmptyAndMinorOnlyGrids)
{
    Dark::LineMeshData minor;
    Dark::LineMeshData major;
    buildGridLines(minor, major, Vector2f(1.0f, 1.0f), Vector2f(0.0f, 0.0f), 1.0f);
    EXPECT_TRUE(linesEmpty(major));
    EXPECT_TRUE(linesEmpty(minor));

    Grid2DCache emptyCache;
    emptyCache.record(1.0f, Vector2f(1.0f, 1.0f), Vector2f(0.0f, 0.0f));
    EXPECT_FALSE(emptyCache.needsRebuild(true, 1.0f, Vector2f(1.0f, 1.0f), Vector2f(0.0f, 0.0f)));

    const Vector2f min(1.0f, 1.0f);
    const Vector2f max(1.25f, 1.25f);
    buildGridLines(minor, major, min, max, 1.0f);
    EXPECT_TRUE(linesEmpty(major));
    EXPECT_FALSE(linesEmpty(minor));

    Grid2DCache minorCache;
    minorCache.record(1.0f, min, max);
    EXPECT_FALSE(minorCache.needsRebuild(true, 1.0f, min, max));
}

TEST(Grid2D, DefaultWorldHasMajorAndMinorLines)
{
    Dark::LineMeshData minor;
    Dark::LineMeshData major;
    buildGridLines(minor, major, Vector2f(0.0f, 0.0f), Vector2f(96.0f, 22.0f), 1.0f);
    EXPECT_FALSE(linesEmpty(major));
    EXPECT_FALSE(linesEmpty(minor));
}
