#include <gtest/gtest.h>

#include "AI/AiRandom.h"
#include "AI/AiSystem.h"
#include "AI/Awareness.h"
#include "Assets/AssetManager.h"
#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Core/AssetPinTable.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGrid.h"

#include <cmath>
#include <limits>
#include <set>

using namespace Dark;
using Dark::Math::Vector3f;

namespace
{
    constexpr float kFrame = 1.0f / 60.0f;

    Terrain::HeightMap flatMap()
    {
        Terrain::HeightMap hm;
        EXPECT_TRUE(hm.create(17, 17, 1.0f, 1.0f));
        hm.setOrigin(Vector3f{ 0.0f, 0.0f, 0.0f });
        for (int z = 0; z < 17; ++z)
        {
            for (int x = 0; x < 17; ++x)
                hm.setHeight(x, z, 0.0f);
        }
        return hm;
    }

    struct ClockWorld
    {
        World                world;
        AssetManager         assets;
        AssetPinTable        pins;
        AiSystem             ai;
        Terrain::TerrainGrid terrain;
        Entity               player{};

        bool setup(float playerX = 400.0f, float playerZ = 400.0f)
        {
            if (!terrain.createFromHeightMap(flatMap(), 16))
                return false;
            AI::WalkabilityDesc walk;
            walk.heightMap   = &terrain.coarse();
            walk.waterLevel  = -100.0f;
            walk.agentRadius = 0.8f;
            if (!ai.bake(walk))
                return false;
            player = world.createEntity();
            TransformComponent xf{};
            xf.position = Vector3f{ playerX, 1.0f, playerZ };
            xf.rotation = Math::Quaternion::IDENTITY;
            world.emplace<TransformComponent>(player, xf);
            HealthComponent hc{};
            hc.health = Health{};
            world.emplace<HealthComponent>(player, std::move(hc));
            ai.setAwarenessEnabled(true);
            return player.valid();
        }

        Entity spawn(float x, float z)
        {
            TransformComponent xf{};
            xf.position = Vector3f{ x, 1.0f, z };
            return ai.spawnHunter(world, pins, assets, xf);
        }

        void tick(float dt) { ai.tickHunters(world, terrain, false, dt, player); }
    };

    // Counts how often the guard's repath deadline moves while it chases a player in sight.
    int repathsOverTicks(double startTime, int ticks)
    {
        ClockWorld sim;
        EXPECT_TRUE(sim.setup(8.0f, 20.0f));
        const Entity guard = sim.spawn(8.0f, 4.0f);
        sim.ai.setSimTime(startTime);
        const PathAgentComponent* path = sim.world.get<PathAgentComponent>(guard);
        EXPECT_NE(path, nullptr);
        if (!path)
            return -1;
        int    changes = 0;
        double last    = path->repathAt;
        for (int i = 0; i < ticks; ++i)
        {
            sim.tick(kFrame);
            if (path->repathAt != last)
            {
                ++changes;
                last = path->repathAt;
            }
        }
        return changes;
    }
} // namespace

TEST(AiClock, AdvancesEveryStepAtLargeSessionTime)
{
    ClockWorld sim;
    ASSERT_TRUE(sim.setup());
    sim.spawn(8.0f, 4.0f);
    sim.ai.setSimTime(2.0e6);
    for (int i = 0; i < 600; ++i)
        sim.tick(kFrame);
    EXPECT_NEAR(sim.ai.simTime() - 2.0e6, 600.0 * static_cast<double>(kFrame), 1.0e-6);
}

TEST(AiClock, SetSimTimeKeepsSubFrameResolution)
{
    AiSystem ai;
    ai.setSimTime(1234567.890625);
    EXPECT_DOUBLE_EQ(ai.simTime(), 1234567.890625);
}

TEST(AiClock, SetSimTimeRejectsNegativeAndNonFinite)
{
    AiSystem ai;
    ai.setSimTime(5.0);
    ai.setSimTime(-3.0);
    EXPECT_EQ(ai.simTime(), 0.0);
    ai.setSimTime(5.0);
    ai.setSimTime(std::numeric_limits<double>::quiet_NaN());
    EXPECT_EQ(ai.simTime(), 0.0);
    ai.setSimTime(5.0);
    ai.setSimTime(std::numeric_limits<double>::infinity());
    EXPECT_EQ(ai.simTime(), 0.0);
}

TEST(AiClock, RepathCadenceDoesNotDependOnSessionLength)
{
    const int fresh = repathsOverTicks(0.0, 1200);
    const int late  = repathsOverTicks(3.0e6, 1200);
    ASSERT_GE(fresh, 20);
    EXPECT_NEAR(late, fresh, 1.0);
}

TEST(AiClock, AgentSeedsDifferEveryFrameAtLargeTime)
{
    std::set<uint32_t> seeds;
    double             t = 2.5e6;
    for (int i = 0; i < 600; ++i)
    {
        seeds.insert(AI::aiAgentSeed(7u, t));
        t += static_cast<double>(kFrame);
    }
    EXPECT_EQ(seeds.size(), 600u);
}

TEST(AiClock, SaltResolvesAFrameAtAnySessionLength)
{
    const double times[] = { 0.0, 1.0e3, 1.0e6, 1.0e7, 1.0e9 };
    for (double t : times)
        EXPECT_NE(AI::aiClockSalt(t), AI::aiClockSalt(t + static_cast<double>(kFrame))) << t;
}

TEST(AiClock, SaltAndPhaseMatchPlainFmodBelowThePeriod)
{
    EXPECT_FLOAT_EQ(AI::aiClockSalt(12.5), 12.5f);
    EXPECT_NEAR(AI::aiClockPhase(10.0, 3.7, 0.25, 1.0), static_cast<float>(std::fmod(37.25, 1.0)), 1.0e-6f);
}

TEST(AiClock, TickCounterToggleStaysDefinedAndAlternates)
{
    const double t = 1.0e6;
    EXPECT_NE(AI::aiClockTicks(t, 17.0) & 1u, AI::aiClockTicks(t + 1.0 / 17.0, 17.0) & 1u);
    EXPECT_NO_FATAL_FAILURE((void)AI::aiClockTicks(1.0e12, 1000.0));
}

// The phases of tickHunters keep their order and their early exits.
TEST(HunterTickPhases, GuardNoticesNearbyPlayerAndTargetsThem)
{
    ClockWorld sim;
    ASSERT_TRUE(sim.setup(8.0f, 12.0f));
    const Entity guard = sim.spawn(8.0f, 4.0f);
    bool         noticed = false;
    for (int i = 0; i < 80 && !noticed; ++i)
    {
        sim.tick(0.05f);
        noticed = sim.world.get<AiAgentComponent>(guard)->aware.alertness != AI::Alertness::Calm;
    }
    EXPECT_TRUE(noticed);
    EXPECT_EQ(sim.world.get<AiAgentComponent>(guard)->targetId, sim.player.id());
}

TEST(HunterTickPhases, DeadGuardOnlyFallsAndSensesNothing)
{
    ClockWorld sim;
    ASSERT_TRUE(sim.setup(8.0f, 12.0f));
    const Entity guard = sim.spawn(8.0f, 4.0f);
    sim.world.get<HealthComponent>(guard)->health.restore(0.0f, 0.0f);
    const Vector3f before = sim.world.get<TransformComponent>(guard)->position;
    for (int i = 0; i < 40; ++i)
        sim.tick(0.05f);
    const AiAgentComponent* ai = sim.world.get<AiAgentComponent>(guard);
    EXPECT_EQ(ai->aware.alertness, AI::Alertness::Calm);
    EXPECT_EQ(ai->planarVelocity.x, 0.0f);
    EXPECT_EQ(ai->planarVelocity.z, 0.0f);
    const Vector3f after = sim.world.get<TransformComponent>(guard)->position;
    EXPECT_EQ(after.x, before.x);
    EXPECT_EQ(after.z, before.z);
    EXPECT_LE(after.y, before.y);
}

TEST(HunterTickPhases, DeadTokenHolderLosesThePackToken)
{
    ClockWorld sim;
    ASSERT_TRUE(sim.setup());
    const Entity holder = sim.spawn(8.0f, 4.0f);
    sim.world.get<HealthComponent>(holder)->health.restore(0.0f, 0.0f);
    sim.ai.setJumpAttackToken(holder);
    sim.tick(kFrame);
    EXPECT_FALSE(sim.ai.jumpAttackToken().valid());
}

TEST(HunterTickPhases, NoisesAreConsumedByOneTick)
{
    ClockWorld sim;
    ASSERT_TRUE(sim.setup());
    sim.spawn(8.0f, 4.0f);
    sim.ai.addNoise(Vector3f{ 8.0f, 0.0f, 8.0f }, 10.0f);
    ASSERT_EQ(sim.ai.noiseCount(), 1);
    sim.tick(kFrame);
    EXPECT_EQ(sim.ai.noiseCount(), 0);
}
