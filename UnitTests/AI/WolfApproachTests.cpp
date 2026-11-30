#include <gtest/gtest.h>

#include "AI/AiSystem.h"
#include "AI/WolfApproach.h"
#include "Assets/AssetManager.h"
#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Combat/JumpAttack.h"
#include "Combat/JumpAttackComponent.h"
#include "Core/AssetPinTable.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGrid.h"

#include <cstring>

using namespace Dark::AI;

namespace
{
    WolfNotice farNotice(uint32_t salt)
    {
        WolfNotice notice;
        notice.wolf          = { 0.0f, 0.0f, 20.0f };
        notice.player        = { 0.0f, 0.0f, 0.0f };
        notice.playerForward = { 0.0f, 0.0f, 1.0f };
        notice.horizDistance = 20.0f;
        notice.packCount     = 1;
        notice.salt          = salt;
        return notice;
    }
}

TEST(WolfApproach, LoneFarPicksLeftRightOrBehind)
{
    const WolfApproachPlan left = planWolfApproach(farNotice(0));
    EXPECT_FALSE(left.direct);
    EXPECT_EQ(left.side, WolfApproachSide::Left);
    EXPECT_NEAR(left.staging.x, -kWolfStageRadius, 1.0e-4f);
    EXPECT_NEAR(left.staging.z, 0.0f, 1.0e-4f);
    EXPECT_NEAR(left.backOff.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(left.backOff.z, 20.0f + kWolfBackOffDistance, 1.0e-4f);

    const WolfApproachPlan right = planWolfApproach(farNotice(1));
    EXPECT_FALSE(right.direct);
    EXPECT_EQ(right.side, WolfApproachSide::Right);
    EXPECT_NEAR(right.staging.x, kWolfStageRadius, 1.0e-4f);
    EXPECT_NEAR(right.staging.z, 0.0f, 1.0e-4f);

    const WolfApproachPlan behind = planWolfApproach(farNotice(2));
    EXPECT_FALSE(behind.direct);
    EXPECT_EQ(behind.side, WolfApproachSide::Behind);
    EXPECT_NEAR(behind.staging.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(behind.staging.z, -kWolfStageRadius, 1.0e-4f);

    EXPECT_EQ(planWolfApproach(farNotice(3)).side, WolfApproachSide::Left);
}

TEST(WolfApproach, SideFollowsPlayerLook)
{
    WolfNotice notice     = farNotice(0);
    notice.playerForward  = { 1.0f, 0.0f, 0.0f };
    const WolfApproachPlan left = planWolfApproach(notice);
    EXPECT_EQ(left.side, WolfApproachSide::Left);
    EXPECT_NEAR(left.staging.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(left.staging.z, kWolfStageRadius, 1.0e-4f);

    notice.salt = 1;
    const WolfApproachPlan right = planWolfApproach(notice);
    EXPECT_EQ(right.side, WolfApproachSide::Right);
    EXPECT_NEAR(right.staging.z, -kWolfStageRadius, 1.0e-4f);

    notice.salt = 2;
    const WolfApproachPlan behind = planWolfApproach(notice);
    EXPECT_EQ(behind.side, WolfApproachSide::Behind);
    EXPECT_NEAR(behind.staging.x, -kWolfStageRadius, 1.0e-4f);
    EXPECT_NEAR(behind.staging.z, 0.0f, 1.0e-4f);
}

TEST(WolfApproach, CloseOrPackClosesFromTheFront)
{
    WolfNotice close = farNotice(0);
    close.wolf       = { 0.0f, 0.0f, 3.0f };
    close.horizDistance = 3.0f;
    EXPECT_TRUE(planWolfApproach(close).direct);

    WolfNotice edge = farNotice(1);
    edge.horizDistance = kWolfCloseNotice;
    EXPECT_TRUE(planWolfApproach(edge).direct);

    WolfNotice justFar = farNotice(2);
    justFar.horizDistance = kWolfCloseNotice + 0.05f;
    EXPECT_FALSE(planWolfApproach(justFar).direct);

    WolfNotice pack = farNotice(0);
    pack.packCount  = 2;
    EXPECT_TRUE(planWolfApproach(pack).direct);
}

TEST(WolfApproach, CoincidentOrZeroLookStaysDefined)
{
    WolfNotice stacked = farNotice(0);
    stacked.wolf       = { 4.0f, 1.0f, 2.0f };
    stacked.player     = stacked.wolf;
    stacked.horizDistance = 12.0f;
    const WolfApproachPlan back = planWolfApproach(stacked);
    EXPECT_FALSE(back.direct);
    EXPECT_NEAR(back.backOff.x, 4.0f, 1.0e-4f);
    EXPECT_NEAR(back.backOff.z, 2.0f - kWolfBackOffDistance, 1.0e-4f);

    WolfNotice blind    = farNotice(2);
    blind.playerForward = { 0.0f, 0.0f, 0.0f };
    const WolfApproachPlan behind = planWolfApproach(blind);
    EXPECT_EQ(behind.side, WolfApproachSide::Behind);
    EXPECT_NEAR(behind.staging.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(behind.staging.z, -kWolfStageRadius, 1.0e-4f);
    EXPECT_NEAR(wolfPlanarForward(blind.playerForward).z, 1.0f, 1.0e-4f);
}

namespace
{
    struct CueCount
    {
        int growl = 0;
        int bark  = 0;
        int grunt = 0;
    };

    void countCue(void* user, Dark::Entity, const char* cue)
    {
        auto* count = static_cast<CueCount*>(user);
        if (!cue)
            return;
        if (std::strcmp(cue, "growl") == 0)
            ++count->growl;
        else if (std::strcmp(cue, "bark") == 0)
            ++count->bark;
        else if (std::strcmp(cue, "grunt") == 0)
            ++count->grunt;
    }

    Dark::Terrain::HeightMap flatMap()
    {
        Dark::Terrain::HeightMap hm;
        EXPECT_TRUE(hm.create(17, 17, 1.0f, 1.0f));
        hm.setOrigin(Dark::Math::Vector3f{ 0.0f, 0.0f, 0.0f });
        for (int z = 0; z < 17; ++z)
        {
            for (int x = 0; x < 17; ++x)
                hm.setHeight(x, z, 0.0f);
        }
        return hm;
    }

    struct WolfWorld
    {
        Dark::World                       world;
        Dark::AssetManager                assets;
        Dark::AssetPinTable               pins;
        Dark::AiSystem                    ai;
        Dark::Terrain::TerrainGrid        terrain;
        Dark::Entity                      player{};
        CueCount                          cues;

        bool setup()
        {
            if (!terrain.createFromHeightMap(flatMap(), 16))
                return false;
            Dark::AI::WalkabilityDesc walk;
            walk.heightMap   = &terrain.coarse();
            walk.waterLevel  = -100.0f;
            walk.agentRadius = 0.8f;
            if (!ai.bake(walk))
                return false;
            ai.setHunterCue(&countCue, &cues);
            player = world.createEntity();
            Dark::TransformComponent xf{};
            xf.position = { 8.0f, 1.0f, 8.0f };
            xf.rotation = Dark::Math::Quaternion::IDENTITY;
            world.emplace<Dark::TransformComponent>(player, xf);
            Dark::HealthComponent hc{};
            hc.health = Dark::Health{};
            world.emplace<Dark::HealthComponent>(player, std::move(hc));
            return player.valid();
        }

        Dark::Entity spawnWolf(float x, float z)
        {
            Dark::TransformComponent xf{};
            xf.position = { x, 1.0f, z };
            Dark::Entity e = ai.spawnHunter(world, pins, assets, xf);
            if (!e.valid())
                return {};
            if (Dark::TagComponent* tag = world.get<Dark::TagComponent>(e))
                tag->name = "Wolf";
            if (Dark::AiAgentComponent* agent = world.get<Dark::AiAgentComponent>(e))
            {
                Dark::Math::Vector3f look{ 8.0f - x, 0.0f, 8.0f - z };
                if (look.MagnitudeSqrd() > 1.0e-6f)
                    look.Normalize();
                agent->forward = look;
            }
            return e;
        }
    };
}

TEST(WolfApproach, LoneWolfGrowlsAndBacksOffInsteadOfPouncing)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    const Dark::Entity wolf = sim.spawnWolf(8.0f, 2.0f);
    ASSERT_TRUE(wolf.valid());

    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);

    const Dark::AiAgentComponent* agent = sim.world.get<Dark::AiAgentComponent>(wolf);
    ASSERT_NE(agent, nullptr);
    EXPECT_EQ(agent->stalk, WolfStalk::BackOff);
    EXPECT_EQ(sim.cues.growl, 1);
    EXPECT_EQ(sim.cues.bark, 0);
    EXPECT_EQ(sim.cues.grunt, 0);
    const Dark::JumpAttackComponent* jump = sim.world.get<Dark::JumpAttackComponent>(wolf);
    ASSERT_NE(jump, nullptr);
    EXPECT_EQ(jump->jump.phase(), Dark::Combat::JumpAttackPhase::Idle);

    const Dark::PathAgentComponent* path = sim.world.get<Dark::PathAgentComponent>(wolf);
    ASSERT_NE(path, nullptr);
    ASSERT_FALSE(path->path.points.empty());
    const Dark::Math::Vector3f& end = path->path.points.back();
    const float away = (end.x - 8.0f) * (end.x - 8.0f) + (end.z - 8.0f) * (end.z - 8.0f);
    EXPECT_GT(away, 16.0f);

    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);
    EXPECT_EQ(agent->stalk, WolfStalk::BackOff);
    EXPECT_EQ(sim.cues.growl, 1);
    EXPECT_EQ(sim.cues.bark, 0);
    EXPECT_EQ(sim.cues.grunt, 0);

    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f, sim.player);
    EXPECT_EQ(agent->stalk, WolfStalk::Flank);
    EXPECT_EQ(sim.cues.growl, 1);
    EXPECT_EQ(sim.cues.bark, 0);
    EXPECT_EQ(sim.cues.grunt, 0);
    ASSERT_FALSE(path->path.points.empty());
    const Dark::Math::Vector3f stage = wolfStagePoint(Dark::Math::Vector3f{ 8.0f, 0.0f, 8.0f }, Dark::Math::Vector3f{ 0.0f, 0.0f, 1.0f }, agent->stalkSide);
    const Dark::Math::Vector3f& flankEnd = path->path.points.back();
    const float stageMiss = (flankEnd.x - stage.x) * (flankEnd.x - stage.x) + (flankEnd.z - stage.z) * (flankEnd.z - stage.z);
    EXPECT_LT(stageMiss, 4.0f);
    const float fromPlayer = (flankEnd.x - 8.0f) * (flankEnd.x - 8.0f) + (flankEnd.z - 8.0f) * (flankEnd.z - 8.0f);
    EXPECT_GT(fromPlayer, 9.0f);
}

TEST(WolfApproach, CloseNoticeAndPackCloseFromTheFront)
{
    WolfWorld closeSim;
    ASSERT_TRUE(closeSim.setup());
    const Dark::Entity closeWolf = closeSim.spawnWolf(8.0f, 6.0f);
    ASSERT_TRUE(closeWolf.valid());
    closeSim.ai.tickHunters(closeSim.world, closeSim.terrain, false, 1.0f / 60.0f, closeSim.player);
    const Dark::AiAgentComponent* closeAgent = closeSim.world.get<Dark::AiAgentComponent>(closeWolf);
    ASSERT_NE(closeAgent, nullptr);
    EXPECT_EQ(closeAgent->stalk, WolfStalk::Commit);
    EXPECT_EQ(closeSim.cues.growl, 0);
    EXPECT_EQ(closeSim.cues.bark, 1);

    WolfWorld packSim;
    ASSERT_TRUE(packSim.setup());
    const Dark::Entity a = packSim.spawnWolf(8.0f, 2.0f);
    const Dark::Entity b = packSim.spawnWolf(10.0f, 2.0f);
    ASSERT_TRUE(a.valid());
    ASSERT_TRUE(b.valid());
    packSim.ai.tickHunters(packSim.world, packSim.terrain, false, 1.0f / 60.0f, packSim.player);
    const Dark::AiAgentComponent* agentA = packSim.world.get<Dark::AiAgentComponent>(a);
    const Dark::AiAgentComponent* agentB = packSim.world.get<Dark::AiAgentComponent>(b);
    ASSERT_NE(agentA, nullptr);
    ASSERT_NE(agentB, nullptr);
    EXPECT_EQ(agentA->stalk, WolfStalk::Commit);
    EXPECT_EQ(agentB->stalk, WolfStalk::Commit);
    EXPECT_EQ(packSim.cues.growl, 0);
    EXPECT_EQ(packSim.cues.bark, 2);
}

namespace
{
    Dark::Math::AABox3f cubeWall()
    {
        return Dark::Math::AABox3f::FromCenterExtents(Dark::Math::Vector3f{ 8.0f, 1.5f, 5.0f }, Dark::Math::Vector3f{ 3.0f, 2.0f, 0.5f });
    }

    Dark::AI::Leaf brainLeaf(Dark::World& world, Dark::Entity e)
    {
        const Dark::BrainComponent* brain = world.get<Dark::BrainComponent>(e);
        if (!brain || !brain->brain)
            return Dark::AI::Leaf::Wander;
        return brain->brain->leaf();
    }
}

TEST(WolfApproach, WolfSeesAndHearsThroughACube)
{
    const Dark::Math::AABox3f wall = cubeWall();

    WolfWorld seen;
    ASSERT_TRUE(seen.setup());
    const Dark::Entity wolf = seen.spawnWolf(8.0f, 2.0f);
    ASSERT_TRUE(wolf.valid());
    seen.ai.tickHunters(seen.world, seen.terrain, false, 1.0f / 60.0f, seen.player, &wall, 1);
    const Dark::AiAgentComponent* seenAgent = seen.world.get<Dark::AiAgentComponent>(wolf);
    ASSERT_NE(seenAgent, nullptr);
    EXPECT_TRUE(seenAgent->hasLastSeen);
    EXPECT_EQ(seenAgent->stalk, WolfStalk::BackOff);
    EXPECT_EQ(seen.cues.growl, 1);
    EXPECT_EQ(brainLeaf(seen.world, wolf), Leaf::Chase);

    WolfWorld heard;
    ASSERT_TRUE(heard.setup());
    Dark::TransformComponent* playerXf = heard.world.get<Dark::TransformComponent>(heard.player);
    ASSERT_NE(playerXf, nullptr);
    playerXf->position = { 8.0f, 1.0f, 14.0f };
    const Dark::Entity listener = heard.spawnWolf(8.0f, 2.0f);
    ASSERT_TRUE(listener.valid());
    if (Dark::AiAgentComponent* agent = heard.world.get<Dark::AiAgentComponent>(listener))
        agent->forward = { 0.0f, 0.0f, -1.0f };
    Dark::PreySense sense{};
    sense.hearRange    = 16.0f;
    sense.standoff     = 1.0f;
    sense.targetHeight = 0.5f;
    heard.ai.setPreySense(sense);
    heard.ai.tickHunters(heard.world, heard.terrain, false, 1.0f / 60.0f, heard.player, &wall, 1);
    const Dark::AiAgentComponent* heardAgent = heard.world.get<Dark::AiAgentComponent>(listener);
    ASSERT_NE(heardAgent, nullptr);
    EXPECT_TRUE(heardAgent->hasLastSeen);
    EXPECT_EQ(heardAgent->stalk, WolfStalk::BackOff);
    EXPECT_EQ(brainLeaf(heard.world, listener), Leaf::Chase);
}

TEST(WolfApproach, OpenHunterSeesThroughACubeAndAGuardDoesNot)
{
    const Dark::Math::AABox3f wall = cubeWall();

    WolfWorld open;
    ASSERT_TRUE(open.setup());
    Dark::TransformComponent xf{};
    xf.position = { 8.0f, 1.0f, 2.0f };
    const Dark::Entity hunter = open.ai.spawnHunter(open.world, open.pins, open.assets, xf);
    ASSERT_TRUE(hunter.valid());
    if (Dark::AiAgentComponent* agent = open.world.get<Dark::AiAgentComponent>(hunter))
    {
        agent->forward = { 0.0f, 0.0f, 1.0f };
    }
    open.ai.tickHunters(open.world, open.terrain, false, 1.0f / 60.0f, open.player, &wall, 1);
    const Dark::AiAgentComponent* openAgent = open.world.get<Dark::AiAgentComponent>(hunter);
    ASSERT_NE(openAgent, nullptr);
    EXPECT_TRUE(openAgent->hasLastSeen);
    EXPECT_EQ(brainLeaf(open.world, hunter), Leaf::Chase);

    WolfWorld guard;
    ASSERT_TRUE(guard.setup());
    guard.ai.setAwarenessEnabled(true);
    const Dark::Entity guarded = guard.ai.spawnHunter(guard.world, guard.pins, guard.assets, xf);
    ASSERT_TRUE(guarded.valid());
    if (Dark::AiAgentComponent* agent = guard.world.get<Dark::AiAgentComponent>(guarded))
        agent->forward = { 0.0f, 0.0f, 1.0f };
    guard.ai.tickHunters(guard.world, guard.terrain, false, 1.0f / 60.0f, guard.player, &wall, 1);
    const Dark::AiAgentComponent* guardAgent = guard.world.get<Dark::AiAgentComponent>(guarded);
    ASSERT_NE(guardAgent, nullptr);
    EXPECT_FALSE(guardAgent->hasLastSeen);
    EXPECT_EQ(guardAgent->aware.alertness, Alertness::Calm);
    EXPECT_EQ(brainLeaf(guard.world, guarded), Leaf::Wander);
}

namespace
{
    void placeAt(Dark::World& world, Dark::Entity e, float z)
    {
        if (Dark::TransformComponent* xf = world.get<Dark::TransformComponent>(e))
            xf->position = { 8.0f, 1.0f, z };
    }

    void calmAgent(Dark::World& world, Dark::Entity e)
    {
        if (Dark::AiAgentComponent* agent = world.get<Dark::AiAgentComponent>(e))
            agent->aware = {};
    }

    Dark::Entity spawnOpenHunter(WolfWorld& sim, float z)
    {
        Dark::TransformComponent xf{};
        xf.position = { 8.0f, 1.0f, z };
        return sim.ai.spawnHunter(sim.world, sim.pins, sim.assets, xf);
    }
}

TEST(WolfApproach, AlertShareRadiusComesFromSettings)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    Dark::TransformComponent* playerXf = sim.world.get<Dark::TransformComponent>(sim.player);
    ASSERT_NE(playerXf, nullptr);
    playerXf->position = { 80.0f, 1.0f, 80.0f };

    const Dark::Entity source = spawnOpenHunter(sim, 2.0f);
    const Dark::Entity other  = spawnOpenHunter(sim, 8.0f);
    const Dark::Entity wolf   = sim.spawnWolf(8.0f, 5.0f);
    ASSERT_TRUE(source.valid());
    ASSERT_TRUE(other.valid());
    ASSERT_TRUE(wolf.valid());

    AwarenessSettings share{};
    share.alertShareRadius = 0.0f;
    sim.ai.setAwarenessSettings(share);
    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);

    placeAt(sim.world, source, 8.0f);
    placeAt(sim.world, other, 8.0f);
    sim.ai.forceAlert(sim.world, source, { 8.0f, 1.0f, 8.0f });
    const Dark::AiAgentComponent* sourceAgent = sim.world.get<Dark::AiAgentComponent>(source);
    const Dark::AiAgentComponent* otherAgent  = sim.world.get<Dark::AiAgentComponent>(other);
    const Dark::AiAgentComponent* wolfAgent   = sim.world.get<Dark::AiAgentComponent>(wolf);
    ASSERT_NE(sourceAgent, nullptr);
    ASSERT_NE(otherAgent, nullptr);
    ASSERT_NE(wolfAgent, nullptr);
    EXPECT_EQ(sourceAgent->aware.alertness, Alertness::Alert);
    EXPECT_EQ(otherAgent->aware.alertness, Alertness::Calm);
    EXPECT_EQ(wolfAgent->aware.alertness, Alertness::Calm);

    calmAgent(sim.world, source);
    share.alertShareRadius = 1.0f;
    sim.ai.setAwarenessSettings(share);
    placeAt(sim.world, source, 2.0f);
    placeAt(sim.world, other, 8.0f);
    sim.ai.forceAlert(sim.world, source, { 8.0f, 1.0f, 8.0f });
    EXPECT_EQ(otherAgent->aware.alertness, Alertness::Calm);

    calmAgent(sim.world, source);
    share.alertShareRadius = 12.0f;
    sim.ai.setAwarenessSettings(share);
    sim.ai.forceAlert(sim.world, source, { 8.0f, 1.0f, 8.0f });
    EXPECT_EQ(otherAgent->aware.alertness, Alertness::Alert);
    EXPECT_EQ(wolfAgent->aware.alertness, Alertness::Calm);

    calmAgent(sim.world, source);
    calmAgent(sim.world, other);
    placeAt(sim.world, other, 14.0f);
    sim.ai.forceAlert(sim.world, source, { 8.0f, 1.0f, 8.0f });
    EXPECT_EQ(otherAgent->aware.alertness, Alertness::Alert);

    calmAgent(sim.world, source);
    calmAgent(sim.world, other);
    placeAt(sim.world, other, 14.5f);
    sim.ai.forceAlert(sim.world, source, { 8.0f, 1.0f, 8.0f });
    EXPECT_EQ(otherAgent->aware.alertness, Alertness::Calm);

    calmAgent(sim.world, source);
    share.alertShareRadius = -4.0f;
    sim.ai.setAwarenessSettings(share);
    EXPECT_FLOAT_EQ(sim.ai.awarenessSettings().alertShareRadius, 0.0f);
    placeAt(sim.world, source, 8.0f);
    placeAt(sim.world, other, 8.0f);
    sim.ai.forceAlert(sim.world, source, { 8.0f, 1.0f, 8.0f });
    EXPECT_EQ(otherAgent->aware.alertness, Alertness::Calm);
}

TEST(WolfApproach, GuardNoiseWallAndReactUseSettings)
{
    const Dark::Math::AABox3f wall = cubeWall();

    WolfWorld open;
    ASSERT_TRUE(open.setup());
    Dark::TransformComponent* playerXf = open.world.get<Dark::TransformComponent>(open.player);
    ASSERT_NE(playerXf, nullptr);
    playerXf->position = { 80.0f, 1.0f, 80.0f };
    open.ai.setAwarenessEnabled(true);
    AwarenessSettings aware{};
    aware.maxRange     = 5.0f;
    aware.noiseBase    = 0.3f;
    aware.noiseFalloff = 0.5f;
    aware.reactMeter   = 0.9f;
    aware.wallScale    = 0.5f;
    open.ai.setAwarenessSettings(aware);
    const Dark::Entity guard = spawnOpenHunter(open, 2.0f);
    ASSERT_TRUE(guard.valid());
    open.ai.addNoise({ 8.0f, 1.0f, 10.0f }, 10.0f);
    open.ai.tickHunters(open.world, open.terrain, false, 1.0f / 60.0f, open.player);
    const Dark::AiAgentComponent* agent = open.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_NEAR(agent->aware.meter, 0.4f, 1.0e-3f);
    EXPECT_FALSE(agent->reacting);

    aware.reactMeter = 0.2f;
    open.ai.setAwarenessSettings(aware);
    open.ai.tickHunters(open.world, open.terrain, false, 1.0f / 60.0f, open.player);
    EXPECT_TRUE(agent->reacting);

    WolfWorld blocked;
    ASSERT_TRUE(blocked.setup());
    Dark::TransformComponent* blockedPlayer = blocked.world.get<Dark::TransformComponent>(blocked.player);
    ASSERT_NE(blockedPlayer, nullptr);
    blockedPlayer->position = { 80.0f, 1.0f, 80.0f };
    blocked.ai.setAwarenessEnabled(true);
    blocked.ai.setAwarenessSettings(aware);
    const Dark::Entity walled = spawnOpenHunter(blocked, 2.0f);
    ASSERT_TRUE(walled.valid());
    blocked.ai.addNoise({ 8.0f, 1.0f, 10.0f }, 10.0f);
    blocked.ai.tickHunters(blocked.world, blocked.terrain, false, 1.0f / 60.0f, blocked.player, &wall, 1);
    const Dark::AiAgentComponent* walledAgent = blocked.world.get<Dark::AiAgentComponent>(walled);
    ASSERT_NE(walledAgent, nullptr);
    EXPECT_NEAR(walledAgent->aware.meter, 0.0f, 1.0e-3f);
}

TEST(WolfApproach, SquadMatesShareAlertAtAnyDistance)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    Dark::TransformComponent* playerXf = sim.world.get<Dark::TransformComponent>(sim.player);
    ASSERT_NE(playerXf, nullptr);
    playerXf->position = { 80.0f, 1.0f, 80.0f };

    const Dark::Entity caller   = spawnOpenHunter(sim, 2.0f);
    const Dark::Entity mate     = spawnOpenHunter(sim, 42.0f);
    const Dark::Entity stranger = spawnOpenHunter(sim, 44.0f);
    ASSERT_TRUE(caller.valid() && mate.valid() && stranger.valid());
    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);
    sim.world.get<Dark::AiAgentComponent>(caller)->squad = 7u;
    sim.world.get<Dark::AiAgentComponent>(mate)->squad   = 7u;

    AwarenessSettings share{};
    share.alertShareRadius = 12.0f;
    sim.ai.setAwarenessSettings(share);
    sim.ai.forceAlert(sim.world, caller, { 8.0f, 1.0f, 8.0f });
    EXPECT_EQ(sim.world.get<Dark::AiAgentComponent>(mate)->aware.alertness, Alertness::Alert);
    EXPECT_EQ(sim.world.get<Dark::AiAgentComponent>(stranger)->aware.alertness, Alertness::Calm);
}

TEST(WolfApproach, SquadRadioSendsTheFirstSpotOnce)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    sim.ai.setAwarenessEnabled(true);
    AwarenessSettings aware{};
    aware.instantRange     = 20.0f;
    aware.instantExposure  = 0.2f;
    aware.maxRange         = 30.0f;
    aware.focusHalfDeg     = 8.0f;
    aware.sideRange        = 0.0f;
    aware.alertShareRadius = 3.0f;
    aware.alertLoseSeconds = 2.0f;
    sim.ai.setAwarenessSettings(aware);

    // 3 m keeps the caller inside the jump minimum for the whole check.
    const Dark::Entity caller = spawnOpenHunter(sim, 6.0f);
    Dark::TransformComponent mateXf{};
    mateXf.position = { 1.0f, 1.0f, 8.0f };
    const Dark::Entity mate = sim.ai.spawnHunter(sim.world, sim.pins, sim.assets, mateXf);
    Dark::TransformComponent strangerXf{};
    strangerXf.position = { 1.0f, 1.0f, 2.0f };
    const Dark::Entity stranger = sim.ai.spawnHunter(sim.world, sim.pins, sim.assets, strangerXf);
    ASSERT_TRUE(caller.valid() && mate.valid() && stranger.valid());
    sim.world.get<Dark::AiAgentComponent>(caller)->squad     = 7u;
    sim.world.get<Dark::AiAgentComponent>(caller)->forward   = { 0.0f, 0.0f, -1.0f };
    sim.world.get<Dark::AiAgentComponent>(caller)->attackGap = 30.0f;
    sim.world.get<Dark::AiAgentComponent>(mate)->squad       = 7u;
    sim.world.get<Dark::AiAgentComponent>(mate)->forward     = { -1.0f, 0.0f, 0.0f };
    sim.world.get<Dark::AiAgentComponent>(mate)->attackGap   = 30.0f;
    sim.world.get<Dark::AiAgentComponent>(stranger)->forward = { -1.0f, 0.0f, 0.0f };

    // Spawning hunters grows the transform pool. Take the player pointer after that.
    Dark::TransformComponent* playerXf = sim.world.get<Dark::TransformComponent>(sim.player);
    ASSERT_NE(playerXf, nullptr);
    playerXf->position = { 8.0f, 1.0f, 3.0f };

    // Keeps the mate from seeing the player. The caller and the player are on the other side.
    const Dark::Math::AABox3f wall = Dark::Math::AABox3f::FromCenterExtents({ 4.0f, 1.5f, 8.0f }, { 0.4f, 2.0f, 8.0f });

    auto tick = [&](int frames) {
        for (int i = 0; i < frames; ++i)
            sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player, &wall, 1);
    };

    tick(1);
    EXPECT_EQ(sim.world.get<Dark::AiAgentComponent>(caller)->aware.alertness, Alertness::Alert);
    EXPECT_TRUE(sim.world.get<Dark::AiAgentComponent>(caller)->spotCalled);
    EXPECT_EQ(sim.world.get<Dark::AiAgentComponent>(mate)->aware.alertness, Alertness::Calm);

    playerXf->position = { 8.0f, 1.0f, 3.4f };
    tick(34);
    EXPECT_EQ(sim.world.get<Dark::AiAgentComponent>(mate)->aware.alertness, Alertness::Calm);

    tick(2);
    const Dark::AiAgentComponent* mateAgent = sim.world.get<Dark::AiAgentComponent>(mate);
    ASSERT_NE(mateAgent, nullptr);
    EXPECT_EQ(mateAgent->aware.alertness, Alertness::Alert);
    EXPECT_NEAR(mateAgent->aware.noticePos.x, 8.0f, 1.0e-3f);
    EXPECT_NEAR(mateAgent->aware.noticePos.z, 3.0f, 1.0e-3f);
    EXPECT_FALSE(mateAgent->aware.seesNow);
    EXPECT_EQ(sim.world.get<Dark::AiAgentComponent>(stranger)->aware.alertness, Alertness::Calm);

    tick(8);
    mateAgent = sim.world.get<Dark::AiAgentComponent>(mate);
    ASSERT_NE(mateAgent, nullptr);
    EXPECT_NEAR(mateAgent->aware.noticePos.x, 8.0f, 1.0e-3f);
    EXPECT_NEAR(mateAgent->aware.noticePos.z, 3.0f, 1.0e-3f);
    EXPECT_FALSE(mateAgent->aware.seesNow);
}

namespace
{
    AwarenessSettings lostSightSettings(float trackSeconds, float catchSeconds)
    {
        AwarenessSettings aware{};
        aware.instantRange      = 20.0f;
        aware.instantExposure   = 0.2f;
        aware.maxRange          = 30.0f;
        aware.focusHalfDeg      = 8.0f;
        aware.sideRange         = 0.0f;
        aware.proximityRange    = 0.0f;
        aware.alertShareRadius  = 0.0f;
        aware.alertLoseSeconds  = 2.0f;
        aware.alertTrackSeconds = trackSeconds;
        aware.alertCatchSeconds = catchSeconds;
        return aware;
    }

    Dark::Entity prepareSpotter(WolfWorld& sim, float trackSeconds, float catchSeconds)
    {
        sim.ai.setAwarenessEnabled(true);
        sim.ai.setAwarenessSettings(lostSightSettings(trackSeconds, catchSeconds));
        const Dark::Entity guard = spawnOpenHunter(sim, 6.0f);
        if (!guard.valid())
            return {};
        sim.world.get<Dark::AiAgentComponent>(guard)->forward   = { 0.0f, 0.0f, -1.0f };
        sim.world.get<Dark::AiAgentComponent>(guard)->attackGap = 30.0f;
        if (Dark::TransformComponent* playerXf = sim.world.get<Dark::TransformComponent>(sim.player))
            playerXf->position = { 8.0f, 1.0f, 3.0f };
        return guard;
    }
}

TEST(WolfApproach, LostSightTraceStopsAndCatchReleasesTheTimer)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    const Dark::Entity guard = prepareSpotter(sim, 0.25f, 0.35f);
    ASSERT_TRUE(guard.valid());
    Dark::TransformComponent* playerXf = sim.world.get<Dark::TransformComponent>(sim.player);
    ASSERT_NE(playerXf, nullptr);

    const Dark::Math::AABox3f wall = Dark::Math::AABox3f::FromCenterExtents({ 8.0f, 1.5f, 4.5f }, { 8.0f, 2.0f, 0.3f });
    auto tick = [&](int frames) {
        for (int i = 0; i < frames; ++i)
            sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player, &wall, 1);
    };

    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);
    Dark::AiAgentComponent* agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_EQ(agent->aware.alertness, Alertness::Alert);
    EXPECT_TRUE(agent->spotCalled);
    EXPECT_TRUE(agent->aware.seesNow);

    // 14 frames at 1/60 stay inside the 0.25 s trace. The 15th frame is the first one past it.
    playerXf->position = { 8.0f, 1.0f, 1.0f };
    tick(14);
    agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_FALSE(agent->aware.seesNow);
    EXPECT_EQ(agent->aware.alertness, Alertness::Alert);
    EXPECT_NEAR(agent->aware.noticePos.z, 1.0f, 1.0e-3f);
    EXPECT_NEAR(agent->aware.stateTime, 0.0f, 1.0e-4f);
    EXPECT_LT(agent->lostFor, 0.25f);

    playerXf->position = { 8.0f, 1.0f, 0.2f };
    tick(1);
    agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_NEAR(agent->aware.noticePos.z, 1.0f, 1.0e-3f);
    EXPECT_GE(agent->lostFor, 0.25f);
    EXPECT_NEAR(agent->aware.stateTime, 0.0f, 1.0e-4f);

    tick(5);
    agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_LT(agent->lostFor, 0.35f);
    EXPECT_NEAR(agent->aware.stateTime, 0.0f, 1.0e-4f);
    EXPECT_NEAR(agent->aware.noticePos.z, 1.0f, 1.0e-3f);
    EXPECT_EQ(agent->aware.alertness, Alertness::Alert);

    tick(1);
    agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_GE(agent->lostFor, 0.35f);
    EXPECT_NEAR(agent->aware.stateTime, 1.0f / 60.0f, 1.0e-5f);
    EXPECT_EQ(agent->aware.alertness, Alertness::Alert);
    EXPECT_NEAR(agent->aware.noticePos.z, 1.0f, 1.0e-3f);
    EXPECT_FALSE(agent->aware.seesNow);
}

TEST(WolfApproach, LostSightHoldStopsAtTheLastKnownSpot)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    const Dark::Entity guard = prepareSpotter(sim, 1.0f, 10.0f);
    ASSERT_TRUE(guard.valid());

    const Dark::Math::AABox3f farWall = Dark::Math::AABox3f::FromCenterExtents({ 8.0f, 1.5f, 4.5f }, { 8.0f, 2.0f, 0.3f });
    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);
    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player, &farWall, 1);
    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player, &farWall, 1);

    Dark::AiAgentComponent* agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_EQ(agent->aware.alertness, Alertness::Alert);
    EXPECT_FALSE(agent->aware.seesNow);
    EXPECT_NEAR(agent->aware.noticePos.z, 3.0f, 1.0e-3f);
    EXPECT_NEAR(agent->aware.stateTime, 0.0f, 1.0e-4f);
    EXPECT_LT(agent->lostFor, 10.0f);

    Dark::TransformComponent* guardXf = sim.world.get<Dark::TransformComponent>(guard);
    ASSERT_NE(guardXf, nullptr);
    guardXf->position = { 8.0f, 1.0f, 3.5f };
    const Dark::Math::AABox3f closeWall = Dark::Math::AABox3f::FromCenterExtents({ 8.0f, 1.5f, 3.25f }, { 8.0f, 2.0f, 0.08f });
    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player, &closeWall, 1);

    agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_FALSE(agent->aware.seesNow);
    EXPECT_EQ(agent->aware.alertness, Alertness::Alert);
    EXPECT_NEAR(agent->aware.noticePos.z, 3.0f, 1.0e-3f);
    EXPECT_LT(agent->lostFor, 10.0f);
    EXPECT_NEAR(agent->aware.stateTime, 1.0f / 60.0f, 1.0e-5f);
}

TEST(WolfApproach, LostSightZeroDurationsSkipTraceAndHold)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    const Dark::Entity guard = prepareSpotter(sim, 0.0f, 0.0f);
    ASSERT_TRUE(guard.valid());
    Dark::TransformComponent* playerXf = sim.world.get<Dark::TransformComponent>(sim.player);
    ASSERT_NE(playerXf, nullptr);

    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);
    Dark::AiAgentComponent* agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_TRUE(agent->spotCalled);
    EXPECT_NEAR(agent->aware.noticePos.z, 3.0f, 1.0e-3f);

    playerXf->position = { 8.0f, 1.0f, 1.0f };
    const Dark::Math::AABox3f wall = Dark::Math::AABox3f::FromCenterExtents({ 8.0f, 1.5f, 4.5f }, { 8.0f, 2.0f, 0.3f });
    for (int i = 0; i < 3; ++i)
        sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player, &wall, 1);

    agent = sim.world.get<Dark::AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_EQ(agent->aware.alertness, Alertness::Alert);
    EXPECT_FALSE(agent->aware.seesNow);
    EXPECT_TRUE(agent->spotCalled);
    EXPECT_NEAR(agent->aware.noticePos.z, 3.0f, 1.0e-3f);
    EXPECT_GT(agent->lostFor, 0.0f);
    EXPECT_NEAR(agent->aware.stateTime, 3.0f / 60.0f, 1.0e-5f);
}

TEST(WolfApproach, SquadMateNoticesAMissingGuard)
{
    WolfWorld sim;
    ASSERT_TRUE(sim.setup());
    Dark::TransformComponent* playerXf = sim.world.get<Dark::TransformComponent>(sim.player);
    ASSERT_NE(playerXf, nullptr);
    playerXf->position = { 80.0f, 1.0f, 80.0f };

    const Dark::Entity downed = spawnOpenHunter(sim, 2.0f);
    const Dark::Entity mate   = spawnOpenHunter(sim, 30.0f);
    ASSERT_TRUE(downed.valid() && mate.valid());
    AwarenessSettings aware{};
    sim.ai.setAwarenessSettings(aware);
    sim.ai.setAwarenessEnabled(true);
    sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f / 60.0f, sim.player);
    sim.world.get<Dark::AiAgentComponent>(downed)->squad = 9u;
    sim.world.get<Dark::AiAgentComponent>(mate)->squad   = 9u;
    sim.ai.applyHunterDamage(sim.world, downed, 1.0e6f);

    for (int i = 0; i < 20; ++i)
        sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f, sim.player);
    EXPECT_EQ(sim.world.get<Dark::AiAgentComponent>(mate)->aware.alertness, Alertness::Calm);
    for (int i = 0; i < 15; ++i)
        sim.ai.tickHunters(sim.world, sim.terrain, false, 1.0f, sim.player);
    const Dark::AiAgentComponent* m = sim.world.get<Dark::AiAgentComponent>(mate);
    EXPECT_NE(m->aware.alertness, Alertness::Calm);
    EXPECT_TRUE(m->aware.wary);
    EXPECT_TRUE(sim.world.get<Dark::AiAgentComponent>(downed)->missingReported);
}
