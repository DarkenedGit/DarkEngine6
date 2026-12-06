#include <gtest/gtest.h>

#include "Terrain/GrassTypes.h"
#include "Terrain/TerrainLodFile.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

using namespace Dark::Terrain;

namespace
{
    // Tile-by-tile reference: every 8 m tile centre against every sample position.
    GrassRegionBudget bruteForce(const GrassLodDistances& d)
    {
        GrassRegionBudget out{};
        const double      outer[kGrassLodCount] = { d.demote0, d.demote1, d.demote2, d.evictRadius };
        double            outer2[kGrassLodCount]{};
        for (int b = 0; b < kGrassLodCount; ++b)
            outer2[b] = outer[b] * outer[b];
        const int reach = static_cast<int>(std::ceil((outer[3] + 8.0) / 8.0)) + 2;
        uint32_t  bestBand[kGrassLodCount]{};
        uint32_t  bestDisc = 0;
        for (int sx = 0; sx < 64; ++sx)
        {
            for (int sz = 0; sz < 64; ++sz)
            {
                const double px = sx * 0.125;
                const double pz = sz * 0.125;
                uint32_t     band[kGrassLodCount]{};
                uint32_t     disc = 0;
                for (int ix = -reach; ix <= reach; ++ix)
                {
                    for (int iz = -reach; iz <= reach; ++iz)
                    {
                        const double dx = ix * 8.0 + 4.0 - px;
                        const double dz = iz * 8.0 + 4.0 - pz;
                        const double d2 = dx * dx + dz * dz;
                        if (d2 > outer2[3])
                            continue;
                        ++disc;
                        for (int b = 0; b < kGrassLodCount; ++b)
                        {
                            if (d2 <= outer2[b])
                            {
                                ++band[b];
                                break;
                            }
                        }
                    }
                }
                for (int b = 0; b < kGrassLodCount; ++b)
                    bestBand[b] = std::max(bestBand[b], band[b]);
                bestDisc = std::max(bestDisc, disc);
            }
        }
        for (int b = 0; b < kGrassLodCount; ++b)
            out.tiles[b] = bestBand[b];
        out.residentTiles = bestDisc + 1;
        return out;
    }

    std::string lodJson(float evict)
    {
        return R"({ "version": 1, "terrain": { "chunkMultiples": [2, 4, 8, 16, 32] }, "grass": {
            "nominal": [16, 40, 80, 256], "promote": [13.6, 34, 68], "demote": [18.4, 46, 92],
            "createRadius": 256, "evictRadius": )" + std::to_string(evict) + R"(, "fadeStart": 236, "fadeEnd": 256 } })";
    }
} // namespace

TEST(GrassBudget, DirectCountMatchesTileByTile)
{
    GrassLodDistances shipped;
    shipped.nominal3 = shipped.createRadius = 256.0f;
    shipped.evictRadius                     = 280.0f;
    GrassLodDistances odd;
    odd.demote0     = 17.3f;
    odd.demote1     = 43.9f;
    odd.demote2     = 99.1f;
    odd.evictRadius = 151.7f;
    for (const GrassLodDistances& d : { GrassLodDistances{}, shipped, odd })
    {
        const GrassRegionBudget fast = measureGrassRegions(d);
        const GrassRegionBudget ref  = bruteForce(d);
        for (int b = 0; b < kGrassLodCount; ++b)
            EXPECT_EQ(fast.tiles[b], ref.tiles[b]) << "band " << b << " evict " << d.evictRadius;
        EXPECT_EQ(fast.residentTiles, ref.residentTiles);
    }
}

TEST(GrassBudget, EvictRadiusAboveTheCapIsRejected)
{
    TerrainLodSettings s;
    EXPECT_TRUE(parseTerrainLodSettings(lodJson(280.0f), s));
    EXPECT_FLOAT_EQ(s.grass.evictRadius, 280.0f);
    TerrainLodSettings big;
    EXPECT_FALSE(parseTerrainLodSettings(lodJson(1000.0f), big));
    EXPECT_FALSE(parseTerrainLodSettings(lodJson(4000.0f), big));
}

TEST(GrassBudget, CodeBuiltRadiusIsClampedAndFast)
{
    GrassLodDistances huge;
    huge.evictRadius = 4000.0f;
    const auto              t0 = std::chrono::steady_clock::now();
    const GrassRegionBudget b  = measureGrassRegions(huge);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    GrassLodDistances capped = huge;
    capped.evictRadius       = kMaxGrassEvictRadius;
    EXPECT_EQ(b.tiles[3], measureGrassRegions(capped).tiles[3]);
    EXPECT_LT(ms, 2000.0);
    EXPECT_GT(b.bladeCap, 0u);
}

TEST(GrassBudget, BuiltInBudgetIsUnchanged)
{
    const GrassRegionBudget built = measureGrassRegions(builtinTerrainLodSettings().grass);
    EXPECT_EQ(built.tiles[0], 21u);
    EXPECT_EQ(built.tiles[1], 96u);
    EXPECT_EQ(built.tiles[2], 320u);
    EXPECT_EQ(built.tiles[3], 656u);
    EXPECT_EQ(built.residentTiles, 1070u);
}
