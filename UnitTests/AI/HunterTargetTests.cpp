#include <gtest/gtest.h>

#include "AI/HunterTarget.h"

using Dark::AI::pickHunterTarget;
using Dark::AI::TargetCandidate;
using Dark::Math::Vector3f;

namespace
{
    TargetCandidate at(Dark::EntityID id, float x, float z, bool alive = true, bool inWater = false)
    {
        TargetCandidate c;
        c.id       = id;
        c.position = Vector3f{ x, 0.0f, z };
        c.alive    = alive;
        c.inWater  = inWater;
        return c;
    }
} // namespace

TEST(HunterTarget, NoCandidates)
{
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 0, nullptr, 0), -1);
}

TEST(HunterTarget, NearestLivingPlayerWins)
{
    const TargetCandidate c[] = { at(1, 30.0f, 0.0f), at(2, 5.0f, 0.0f), at(3, 12.0f, 0.0f) };
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 0, c, 3), 1);
}

TEST(HunterTarget, SkipsDeadAndSubmergedPlayers)
{
    const TargetCandidate c[] = { at(1, 30.0f, 0.0f), at(2, 2.0f, 0.0f, false), at(3, 3.0f, 0.0f, true, true) };
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 0, c, 3), 0);
}

TEST(HunterTarget, KeepsCurrentTargetWithinKeepBand)
{
    // Current (id 1) is 3 m farther than the nearest: kept. 5 m farther: switched.
    const TargetCandidate kept[] = { at(1, 13.0f, 0.0f), at(2, 10.0f, 0.0f) };
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 1, kept, 2), 0);
    const TargetCandidate switched[] = { at(1, 15.0f, 0.0f), at(2, 10.0f, 0.0f) };
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 1, switched, 2), 1);
}

TEST(HunterTarget, DeadCurrentTargetIsDropped)
{
    const TargetCandidate c[] = { at(1, 1.0f, 0.0f, false), at(2, 20.0f, 0.0f) };
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 1, c, 2), 1);
}

TEST(HunterTarget, NoEligiblePlayerKeepsCurrentOrFirst)
{
    const TargetCandidate c[] = { at(1, 1.0f, 0.0f, false), at(2, 2.0f, 0.0f, true, true) };
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 2, c, 2), 1);
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 0, c, 2), 0);
}

TEST(HunterTarget, RevivedPlayerIsEligibleAgain)
{
    TargetCandidate c[] = { at(1, 2.0f, 0.0f, false), at(2, 20.0f, 0.0f) };
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 0, c, 2), 1);
    c[0].alive = true;
    EXPECT_EQ(pickHunterTarget(Vector3f{ 0.0f, 0.0f, 0.0f }, 0, c, 2), 0);
}
