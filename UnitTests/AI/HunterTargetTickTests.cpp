#include <gtest/gtest.h>

#include "AI/AiSystem.h"
#include "AI/Awareness.h"
#include "AI/Brain.h"
#include "Assets/AssetManager.h"
#include "Audio/SoundStimulus.h"
#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Character/PlayerStealth.h"
#include "Core/AssetPinTable.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/AABox3f.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGrid.h"

using namespace Dark::AI;

using Dark::AiAgentComponent;
using Dark::AiSystem;
using Dark::AssetManager;
using Dark::AssetPinTable;
using Dark::BrainComponent;
using Dark::Entity;
using Dark::Health;
using Dark::HealthComponent;
using Dark::TagComponent;
using Dark::TransformComponent;
using Dark::World;
using Dark::Audio::StimulusKind;
using Dark::Math::AABox3f;
using Dark::Math::Vector3f;

namespace
{
    Dark::Terrain::HeightMap flatMap()
    {
        Dark::Terrain::HeightMap hm;
        EXPECT_TRUE(hm.create(17, 17, 1.0f, 1.0f));
        hm.setOrigin(Vector3f{ 0.0f, 0.0f, 0.0f });
        for (int z = 0; z < 17; ++z)
        {
            for (int x = 0; x < 17; ++x)
                hm.setHeight(x, z, 0.0f);
        }
        return hm;
    }

    struct TargetWorld
    {
        World                world;
        AssetManager         assets;
        AssetPinTable        pins;
        AiSystem             ai;
        Dark::Terrain::TerrainGrid terrain;
        Entity               player{};

        bool setup()
        {
            if (!terrain.createFromHeightMap(flatMap(), 16))
                return false;
            WalkabilityDesc walk;
            walk.heightMap   = &terrain.coarse();
            walk.waterLevel  = -100.0f;
            walk.agentRadius = 0.8f;
            if (!ai.bake(walk))
                return false;
            player = world.createEntity();
            TransformComponent xf{};
            xf.position = Vector3f{ 400.0f, 1.0f, 400.0f };
            xf.rotation = Dark::Math::Quaternion::IDENTITY;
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

        AiAgentComponent* agent(Entity e) { return world.get<AiAgentComponent>(e); }

        void tick(float dt, const AABox3f* cubes = nullptr, int cubeCount = 0)
        {
            ai.tickHunters(world, terrain, false, dt, player, cubes, cubeCount);
        }
    };

    Entity addRemotePawn(World& world, float x, float z, float hp = 100.0f)
    {
        const Entity e = world.createEntity();
        TransformComponent xf{};
        xf.position = Vector3f{ x, 1.0f, z };
        xf.rotation = Dark::Math::Quaternion::IDENTITY;
        world.emplace<TransformComponent>(e, xf);
        HealthComponent hc{};
        hc.health = Health{ Dark::HealthSettings{ hp, 0.0f, 99.0f } };
        world.emplace<HealthComponent>(e, std::move(hc));
        return e;
    }

    bool noticedWithin(TargetWorld& sim, Entity guard, const Dark::AiPlayerTarget* targets, int count, int ticks)
    {
        for (int i = 0; i < ticks; ++i)
        {
            sim.ai.tickHunters(sim.world, sim.terrain, 0.05f, targets, count);
            if (sim.agent(guard)->aware.alertness != Alertness::Calm)
                return true;
        }
        return false;
    }
} // namespace

// DE6-112: a guard pursues the nearest player's pawn, not only the simulating peer's own.
TEST(HunterTargetTick, GuardTargetsNearbyRemotePawn)
{
    TargetWorld sim;
    ASSERT_TRUE(sim.setup());
    const Entity guard  = sim.spawn(8.0f, 4.0f);
    const Entity remote = addRemotePawn(sim.world, 8.0f, 12.0f);
    ASSERT_TRUE(guard.valid());

    Dark::AiPlayerTarget targets[2];
    targets[0].e              = sim.player;
    targets[0].useSystemSense = true;
    targets[1].e              = remote;
    EXPECT_TRUE(noticedWithin(sim, guard, targets, 2, 80));
    EXPECT_EQ(sim.agent(guard)->targetId, remote.id());
}

TEST(HunterTargetTick, DeadRemoteFallsBackToHost)
{
    TargetWorld sim;
    ASSERT_TRUE(sim.setup());
    const Entity guard  = sim.spawn(8.0f, 4.0f);
    const Entity remote = addRemotePawn(sim.world, 8.0f, 12.0f);
    sim.world.get<HealthComponent>(remote)->health.restore(0.0f, 0.0f);

    Dark::AiPlayerTarget targets[2];
    targets[0].e              = sim.player;
    targets[0].useSystemSense = true;
    targets[1].e              = remote;
    sim.ai.tickHunters(sim.world, sim.terrain, 0.05f, targets, 2);
    EXPECT_EQ(sim.agent(guard)->targetId, sim.player.id());
}

TEST(HunterTargetTick, SinglePlayerOverloadTargetsLocalPlayer)
{
    TargetWorld sim;
    ASSERT_TRUE(sim.setup());
    const Entity guard = sim.spawn(8.0f, 4.0f);
    sim.tick(0.05f);
    EXPECT_EQ(sim.agent(guard)->targetId, sim.player.id());
}

TEST(HunterTargetTick, RevivedRemoteIsTargetedAgain)
{
    TargetWorld sim;
    ASSERT_TRUE(sim.setup());
    const Entity guard  = sim.spawn(8.0f, 4.0f);
    const Entity remote = addRemotePawn(sim.world, 8.0f, 12.0f);
    sim.world.get<HealthComponent>(remote)->health.restore(0.0f, 0.0f);

    Dark::AiPlayerTarget targets[2];
    targets[0].e              = sim.player;
    targets[0].useSystemSense = true;
    targets[1].e              = remote;
    sim.ai.tickHunters(sim.world, sim.terrain, 0.05f, targets, 2);
    EXPECT_EQ(sim.agent(guard)->targetId, sim.player.id());

    sim.world.get<HealthComponent>(remote)->health.revive(100.0f);
    EXPECT_TRUE(noticedWithin(sim, guard, targets, 2, 80));
    EXPECT_EQ(sim.agent(guard)->targetId, remote.id());
}
