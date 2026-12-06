#include <gtest/gtest.h>

#include "Terrain/GrassRangeSet.h"

#include <cstdint>
#include <vector>

using namespace Dark::Terrain;

namespace
{
    std::vector<uint8_t> coverage(const GrassRangeSet& set, uint32_t limit)
    {
        std::vector<uint8_t> out(limit, 0);
        for (uint32_t i = 0; i < set.size(); ++i)
        {
            const GrassBladeRange& r = set.data()[i];
            for (uint32_t b = r.begin; b < r.begin + r.count && b < limit; ++b)
                out[b] = 1;
        }
        return out;
    }
} // namespace

TEST(GrassRangeSet, MergesTouchingAndOverlapping)
{
    GrassRangeSet set;
    set.add(10, 5);
    set.add(15, 5);
    ASSERT_EQ(set.size(), 1u);
    EXPECT_EQ(set.data()[0].begin, 10u);
    EXPECT_EQ(set.data()[0].count, 10u);
    set.add(30, 2);
    set.add(0, 2);
    ASSERT_EQ(set.size(), 3u);
    EXPECT_EQ(set.data()[0].begin, 0u);
    EXPECT_EQ(set.data()[2].begin, 30u);
    set.add(1, 30);
    ASSERT_EQ(set.size(), 1u);
    EXPECT_EQ(set.data()[0].begin, 0u);
    EXPECT_EQ(set.data()[0].count, 32u);
    set.add(5, 0);
    EXPECT_EQ(set.size(), 1u);
}

TEST(GrassRangeSet, FullSetMergesClosestAndKeepsEveryBlade)
{
    GrassRangeSet        set;
    std::vector<uint8_t> want(4096, 0);
    uint32_t             seed = 7u;
    for (int i = 0; i < 500; ++i)
    {
        seed               = seed * 1664525u + 1013904223u;
        const uint32_t beg = (seed >> 8) % 4000u;
        const uint32_t cnt = 1u + ((seed >> 4) % 16u);
        set.add(beg, cnt);
        for (uint32_t b = beg; b < beg + cnt; ++b)
            want[b] = 1;
        ASSERT_LE(set.size(), GrassRangeSet::kCapacity);
        for (uint32_t r = 1; r < set.size(); ++r)
            ASSERT_LT(set.data()[r - 1].begin + set.data()[r - 1].count, set.data()[r].begin);
    }
    const std::vector<uint8_t> got = coverage(set, 4096);
    for (uint32_t b = 0; b < 4096; ++b)
    {
        if (want[b])
        {
            ASSERT_EQ(got[b], 1) << b;
        }
    }
}

TEST(GrassRangeSet, PopFrontAndClampAndOverlaps)
{
    GrassRangeSet set;
    set.add(100, 50);
    set.add(300, 10);
    EXPECT_TRUE(set.overlaps(149, 1));
    EXPECT_FALSE(set.overlaps(150, 150));
    EXPECT_TRUE(set.overlaps(0, 101));
    EXPECT_FALSE(set.overlaps(0, 100));

    GrassBladeRange r;
    ASSERT_TRUE(set.popFront(20, r));
    EXPECT_EQ(r.begin, 100u);
    EXPECT_EQ(r.count, 20u);
    EXPECT_EQ(set.blades(), 40u);
    ASSERT_TRUE(set.popFront(1000, r));
    EXPECT_EQ(r.begin, 120u);
    EXPECT_EQ(r.count, 30u);
    EXPECT_EQ(set.size(), 1u);

    set.add(200, 10);
    set.clampTo(305);
    ASSERT_EQ(set.size(), 2u);
    EXPECT_EQ(set.data()[1].begin, 300u);
    EXPECT_EQ(set.data()[1].count, 5u);
    set.clampTo(250);
    EXPECT_EQ(set.size(), 1u);
    set.clampTo(0);
    EXPECT_TRUE(set.empty());
    EXPECT_FALSE(set.popFront(10, r));
}
