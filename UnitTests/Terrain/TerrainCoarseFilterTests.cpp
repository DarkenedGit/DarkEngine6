#include <gtest/gtest.h>

#include "Math/Vector3f.h"
#include "Terrain/HeightMap.h"
#include "Terrain/SplatMap.h"
#include "Terrain/TerrainGrid.h"

#include <cmath>
#include <cstdint>

using namespace Dark::Terrain;
using Dark::Math::Vector3f;

namespace
{
    float fineHeight(int x, int z)
    {
        return 0.01f * static_cast<float>(x) + 0.1f * static_cast<float>(z);
    }

    // Box-filters a working map into the coarse map and checks it spans the same world rectangle.
    void checkCoarse(uint32_t fineW, uint32_t fineH, uint32_t wantW, uint32_t wantH)
    {
        HeightMap seed;
        ASSERT_TRUE(seed.create(9, 9, 1.0f, 1.0f));
        TerrainGrid grid;
        ASSERT_TRUE(grid.createFromHeightMap(std::move(seed), 8));

        HeightMap working;
        ASSERT_TRUE(working.createWorking(fineW, fineH, 1.0f, 1.0f));
        working.setOrigin(Vector3f(-10.0f, 0.0f, 5.0f));
        for (uint32_t z = 0; z < fineH; ++z)
        {
            for (uint32_t x = 0; x < fineW; ++x)
                working.setHeight(static_cast<int>(x), static_cast<int>(z), fineHeight(static_cast<int>(x), static_cast<int>(z)));
        }
        const float worldX = working.cellSize() * static_cast<float>(fineW - 1u);
        const float worldZ = working.cellSize() * static_cast<float>(fineH - 1u);
        HeightMap   copy;
        ASSERT_TRUE(copy.createWorking(fineW, fineH, 1.0f, 1.0f));
        for (uint32_t z = 0; z < fineH; ++z)
        {
            for (uint32_t x = 0; x < fineW; ++x)
                copy.setHeight(static_cast<int>(x), static_cast<int>(z), working.height(static_cast<int>(x), static_cast<int>(z)));
        }

        SplatMap splat;
        ASSERT_TRUE(grid.setWorking(std::move(working), std::move(splat)));
        ASSERT_TRUE(grid.boxFilterCoarseFromWorking());
        const HeightMap& coarse = grid.coarse();
        ASSERT_EQ(coarse.width(), wantW);
        ASSERT_EQ(coarse.height(), wantH);
        EXPECT_FLOAT_EQ(coarse.cellSize() * static_cast<float>(coarse.width() - 1u), worldX);
        EXPECT_FLOAT_EQ(coarse.cellSize() * static_cast<float>(coarse.height() - 1u), worldZ);
        EXPECT_FLOAT_EQ(coarse.origin().x, -10.0f);
        EXPECT_FLOAT_EQ(coarse.origin().z, 5.0f);

        // Each coarse sample averages the same square block of fine samples on both axes.
        const uint32_t step = (fineW - 1u) / (wantW - 1u);
        const uint32_t probes[3][2] = { { 0u, 0u }, { wantW / 2u, wantH / 2u }, { wantW - 2u, wantH - 2u } };
        for (const auto& probe : probes)
        {
            double sum = 0.0;
            int    n   = 0;
            for (uint32_t z = probe[1] * step; z < probe[1] * step + step && z < fineH; ++z)
            {
                for (uint32_t x = probe[0] * step; x < probe[0] * step + step && x < fineW; ++x)
                {
                    sum += copy.height(static_cast<int>(x), static_cast<int>(z));
                    ++n;
                }
            }
            EXPECT_NEAR(coarse.height(static_cast<int>(probe[0]), static_cast<int>(probe[1])), static_cast<float>(sum / n), 1e-3f) << probe[0] << "," << probe[1];
        }
    }
} // namespace

TEST(TerrainCoarseFilter, SquareWorkingMapKeepsTheSameRectangle)
{
    checkCoarse(4097, 4097, 1025, 1025);
}

TEST(TerrainCoarseFilter, NonSquareWorkingMapUsesOneCellSizeOnBothAxes)
{
    checkCoarse(4097, 1025, 1025, 257);
    checkCoarse(1025, 2049, 513, 1025);
}
