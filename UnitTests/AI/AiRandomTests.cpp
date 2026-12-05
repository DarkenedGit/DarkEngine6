#include <gtest/gtest.h>

#include "AI/AiRandom.h"

#include <random>
#include <set>

using namespace Dark::AI;

TEST(AiRandom, AgentsOnTheSameTickGetDifferentSeeds)
{
    std::set<uint32_t> seeds;
    for (uint32_t id = 1; id <= 64; ++id)
        seeds.insert(aiAgentSeed(id, 12.5f));
    EXPECT_EQ(seeds.size(), 64u);

    std::mt19937 a{ aiAgentSeed(7, 3.0f) };
    std::mt19937 b{ aiAgentSeed(8, 3.0f) };
    EXPECT_NE(a(), b());
}

TEST(AiRandom, UnitIsInRangeAndDiffersPerEntity)
{
    int differ = 0;
    for (uint32_t id = 1; id <= 256; ++id)
    {
        const float u = aiUnit(id, 1.0f);
        EXPECT_GE(u, 0.0f);
        EXPECT_LT(u, 1.0f);
        if (u != aiUnit(id + 1, 1.0f))
            ++differ;
    }
    EXPECT_GT(differ, 250);
    EXPECT_FLOAT_EQ(aiUnit(42, 5.0f), aiUnit(42, 5.0f));
}
