#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsBodyComponent.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsWorld.h"
#include "Play/PlayBody.h"
#include "Play/ReplicatedProps.h"

using namespace Dark;
using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
using Dark::Physics::PhysicsWorld;

namespace
{
    constexpr float kDt = 1.0f / 60.0f;

    PhysicsWorld makeWorld()
    {
        PhysicsWorld                phys;
        Physics::PhysicsWorldDesc desc;
        desc.enabled = true;
        EXPECT_TRUE(phys.create(desc));
        Physics::PhysicsBoxDesc floor;
        floor.position    = Vector3f(0.0f, -1.0f, 0.0f);
        floor.halfExtents = Vector3f(30.0f, 1.0f, 30.0f);
        EXPECT_NE(phys.createBox(floor), Physics::kNullPhysicsBody);
        return phys;
    }

    Entity makeBody(PhysicsWorld& phys, World& ecs, const Vector3f& pos, PhysicsBodyMode mode, uint16_t archetypeIndex)
    {
        Entity             e = ecs.createEntity();
        TransformComponent xf;
        xf.position = pos;
        ecs.emplace<TransformComponent>(e, xf);
        NetworkedComponent nc;
        nc.archetypeIndex = archetypeIndex;
        ecs.emplace<NetworkedComponent>(e, nc);
        PhysicsComponent settings;
        settings.mode = mode;
        ecs.emplace<PhysicsComponent>(e, settings);
        EXPECT_TRUE(Physics::bindPhysicsEntity(phys, ecs, e));
        return e;
    }

    NetPhysicsState stateAt(const Vector3f& pos, const Vector3f& vel = Vector3f(0.0f, 0.0f, 0.0f), bool rest = false)
    {
        NetPhysicsState s;
        s.position       = pos;
        s.linearVelocity = vel;
        s.rest           = rest;
        return s;
    }

    void stepClient(PhysicsWorld& phys, World& ecs, ReplicatedPropDriver& driver, int frames)
    {
        for (int i = 0; i < frames; ++i)
        {
            driver.drive(ecs, kDt);
            stepPossessedBody(phys, ecs, Entity{}, kDt);
        }
    }

    Vector3f bodyPos(const PhysicsWorld& phys, World& ecs, Entity e)
    {
        Vector3f   p;
        Quaternion q;
        EXPECT_TRUE(phys.getBodyPose(ecs.get<PhysicsBodyComponent>(e)->body, p, q));
        return p;
    }
} // namespace

TEST(ReplicatedProps, HostSamplesOnlyDynamicReplicatedProps)
{
    PhysicsWorld phys = makeWorld();
    World        ecs;
    const Entity prop     = makeBody(phys, ecs, Vector3f(0.0f, 3.0f, 0.0f), PhysicsBodyMode::Dynamic, 1);
    const Entity legacy   = makeBody(phys, ecs, Vector3f(3.0f, 3.0f, 0.0f), PhysicsBodyMode::Dynamic, 0);
    const Entity platform = makeBody(phys, ecs, Vector3f(6.0f, 3.0f, 0.0f), PhysicsBodyMode::Kinematic, 1);
    NetPhysicsSample s;
    EXPECT_FALSE(sampleReplicatedProp(phys, ecs, legacy, s));
    EXPECT_FALSE(sampleReplicatedProp(phys, ecs, platform, s));
    for (int i = 0; i < 10; ++i)
        phys.step(kDt);
    ASSERT_TRUE(sampleReplicatedProp(phys, ecs, prop, s));
    EXPECT_TRUE(s.awake);
    EXPECT_LT(s.linearVelocity.y, -0.5f);
    EXPECT_LT(s.position.y, 3.0f);
    for (int i = 0; i < 400; ++i)
        phys.step(kDt);
    ASSERT_TRUE(sampleReplicatedProp(phys, ecs, prop, s));
    EXPECT_FALSE(s.awake);
    EXPECT_NEAR(s.position.y, 0.5f, 0.05f);
}

TEST(ReplicatedProps, ClientBodyFollowsHostPose)
{
    PhysicsWorld         phys = makeWorld();
    World                ecs;
    ReplicatedPropDriver driver;
    const Entity         prop = makeBody(phys, ecs, Vector3f(0.0f, 0.5f, 0.0f), PhysicsBodyMode::Kinematic, 1);
    ASSERT_TRUE(driver.setTarget(phys, ecs, prop, stateAt(Vector3f(1.0f, 0.5f, 0.0f))));
    stepClient(phys, ecs, driver, 60);
    EXPECT_NEAR(ecs.get<TransformComponent>(prop)->position.x, 1.0f, 0.01f);
    EXPECT_NEAR(bodyPos(phys, ecs, prop).x, 1.0f, 0.02f);
}

TEST(ReplicatedProps, ExtrapolationIsCapped)
{
    PhysicsWorld         phys = makeWorld();
    World                ecs;
    ReplicatedPropDriver driver;
    const Entity         prop = makeBody(phys, ecs, Vector3f(0.0f, 0.5f, 0.0f), PhysicsBodyMode::Kinematic, 1);
    ASSERT_TRUE(driver.setTarget(phys, ecs, prop, stateAt(Vector3f(0.0f, 0.5f, 0.0f), Vector3f(2.0f, 0.0f, 0.0f))));
    stepClient(phys, ecs, driver, 120); // two seconds with no new state
    EXPECT_NEAR(ecs.get<TransformComponent>(prop)->position.x, 2.0f * ReplicatedPropDriver::kMaxExtrapolateSec, 0.02f);
}

TEST(ReplicatedProps, RestPoseAndFarJumpSnap)
{
    PhysicsWorld         phys = makeWorld();
    World                ecs;
    ReplicatedPropDriver driver;
    const Entity         prop = makeBody(phys, ecs, Vector3f(0.0f, 0.5f, 0.0f), PhysicsBodyMode::Kinematic, 1);
    ASSERT_TRUE(driver.setTarget(phys, ecs, prop, stateAt(Vector3f(10.0f, 0.5f, 0.0f), Vector3f(5.0f, 0.0f, 0.0f), true)));
    stepClient(phys, ecs, driver, 1);
    EXPECT_FLOAT_EQ(ecs.get<TransformComponent>(prop)->position.x, 10.0f); // snapped, rest ignores velocity
    stepClient(phys, ecs, driver, 30);
    EXPECT_NEAR(bodyPos(phys, ecs, prop).x, 10.0f, 0.02f);
}

TEST(ReplicatedProps, DrivenPropPushesLocalDynamicBody)
{
    PhysicsWorld         phys = makeWorld();
    World                ecs;
    ReplicatedPropDriver driver;
    const Entity         prop = makeBody(phys, ecs, Vector3f(0.0f, 0.5f, 0.0f), PhysicsBodyMode::Kinematic, 1);
    Physics::PhysicsBoxDesc box;
    box.position    = Vector3f(1.6f, 0.5f, 0.0f);
    box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    box.dynamic     = true;
    const auto boxId = phys.createBox(box);
    ASSERT_NE(boxId, Physics::kNullPhysicsBody);
    for (int i = 0; i < 60; ++i)
    {
        ASSERT_TRUE(driver.setTarget(phys, ecs, prop, stateAt(Vector3f(0.05f * static_cast<float>(i), 0.5f, 0.0f), Vector3f(3.0f, 0.0f, 0.0f))));
        stepClient(phys, ecs, driver, 1);
    }
    Vector3f   p;
    Quaternion q;
    ASSERT_TRUE(phys.getBodyPose(boxId, p, q));
    EXPECT_GT(p.x, 2.0f);
}

TEST(ReplicatedProps, NoKinematicBodyMeansNotDriven)
{
    PhysicsWorld         phys = makeWorld();
    World                ecs;
    ReplicatedPropDriver driver;
    const Entity dynamicProp = makeBody(phys, ecs, Vector3f(0.0f, 0.5f, 0.0f), PhysicsBodyMode::Dynamic, 1);
    Entity       bare        = ecs.createEntity();
    ecs.emplace<TransformComponent>(bare, TransformComponent{});
    EXPECT_FALSE(driver.setTarget(phys, ecs, dynamicProp, stateAt(Vector3f(1.0f, 0.5f, 0.0f))));
    EXPECT_FALSE(driver.setTarget(phys, ecs, bare, stateAt(Vector3f(1.0f, 0.5f, 0.0f))));
    EXPECT_EQ(driver.count(), 0u);
}

TEST(ReplicatedProps, DestroyedEntityLeavesTheDriver)
{
    PhysicsWorld         phys = makeWorld();
    World                ecs;
    ReplicatedPropDriver driver;
    const Entity         prop = makeBody(phys, ecs, Vector3f(0.0f, 0.5f, 0.0f), PhysicsBodyMode::Kinematic, 1);
    ASSERT_TRUE(driver.setTarget(phys, ecs, prop, stateAt(Vector3f(1.0f, 0.5f, 0.0f))));
    phys.destroyBody(ecs, prop);
    ecs.destroyEntity(prop);
    stepClient(phys, ecs, driver, 1);
    EXPECT_EQ(driver.count(), 0u);
}
