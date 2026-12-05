#include <gtest/gtest.h>

#include "Character/PlayerMotorComponent.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsWorld.h"
#include "Play/PlayBody.h"

using Dark::Entity;
using Dark::PhysicsBodyMode;
using Dark::PhysicsComponent;
using Dark::PhysicsShapeKind;
using Dark::PlayerMotorComponent;
using Dark::TransformComponent;
using Dark::World;
using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
using Dark::Physics::PhysicsBodyId;
using Dark::Physics::PhysicsBoxDesc;
using Dark::Physics::PhysicsWorld;
using Dark::Physics::PhysicsWorldDesc;
using Dark::Physics::kNullPhysicsBody;

namespace
{
    struct PlayerVsProp
    {
        PhysicsWorld  phys;
        World         ecs;
        Entity        player;
        PhysicsBodyId box = kNullPhysicsBody;

        bool build(float boxX)
        {
            PhysicsWorldDesc desc;
            desc.enabled = true;
            if (!phys.create(desc))
                return false;

            PhysicsBoxDesc floor;
            floor.position    = Vector3f(0.0f, -1.0f, 0.0f);
            floor.halfExtents = Vector3f(20.0f, 1.0f, 20.0f);
            if (phys.createBox(floor) == kNullPhysicsBody)
                return false;

            PhysicsBoxDesc prop;
            prop.position    = Vector3f(boxX, 0.5f, 0.0f);
            prop.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
            prop.dynamic     = true;
            prop.density     = 1.0f;
            prop.friction    = 0.2f;
            box              = phys.createBox(prop);
            if (box == kNullPhysicsBody)
                return false;

            player = ecs.createEntity();
            TransformComponent xf;
            xf.position = Vector3f(0.0f, 0.5f, 0.0f);
            ecs.emplace<TransformComponent>(player, xf);
            ecs.emplace<PlayerMotorComponent>(player, PlayerMotorComponent{});
            PhysicsComponent settings;
            settings.enabled       = true;
            settings.mode          = PhysicsBodyMode::Kinematic;
            settings.shape         = PhysicsShapeKind::Capsule;
            settings.fixedRotation = true;
            ecs.emplace<PhysicsComponent>(player, settings);
            if (!Dark::Physics::bindPhysicsEntity(phys, ecs, player))
                return false;
            // Let the prop settle and sleep, as placed props do before the player reaches them.
            for (int i = 0; i < 180; ++i)
                Dark::stepPossessedBody(phys, ecs, player, 1.0f / 60.0f);
            return true;
        }

        // The motor moves the Transform; the host then calls stepPossessedBody.
        void walk(float speed, float dt, int frames)
        {
            for (int i = 0; i < frames; ++i)
            {
                ecs.get<TransformComponent>(player)->position.x += speed * dt;
                Dark::stepPossessedBody(phys, ecs, player, dt);
            }
        }

        float boxX() const
        {
            Vector3f   pos;
            Quaternion rot;
            return phys.getBodyPose(box, pos, rot) ? pos.x : 0.0f;
        }
    };
} // namespace

TEST(PlayBody, PossessedPlayerPushesDynamicProp)
{
    PlayerVsProp s;
    ASSERT_TRUE(s.build(1.2f));
    s.walk(4.8f, 1.0f / 60.0f, 20);
    // Walked 1.6 m: the prop ends against the capsule, near 1.6 + radius + half extent.
    EXPECT_GT(s.boxX(), 2.4f);
}

TEST(PlayBody, PossessedPlayerPushesPropAboveFixedRate)
{
    // Most 240 Hz frames run no fixed step; the push must still happen on the ones that do.
    PlayerVsProp s;
    ASSERT_TRUE(s.build(1.2f));
    s.walk(4.8f, 1.0f / 240.0f, 80);
    // Walked 1.6 m: the prop ends against the capsule, near 1.6 + radius + half extent.
    EXPECT_GT(s.boxX(), 2.4f);
}

TEST(PlayBody, PossessedBodyEndsOnMotorPose)
{
    PlayerVsProp s;
    ASSERT_TRUE(s.build(10.0f));
    s.walk(3.0f, 1.0f / 60.0f, 30);
    Vector3f   pos;
    Quaternion rot;
    ASSERT_TRUE(s.phys.getBodyPose(s.phys.bodyOf(s.player), pos, rot));
    EXPECT_NEAR(pos.x, s.ecs.get<TransformComponent>(s.player)->position.x, 1.0e-3f);
}

TEST(PlayBody, LargeJumpTeleportsWithoutVelocity)
{
    PlayerVsProp s;
    ASSERT_TRUE(s.build(10.0f));
    s.walk(3.0f, 1.0f / 60.0f, 6);
    s.ecs.get<TransformComponent>(s.player)->position = Vector3f(-30.0f, 0.5f, 5.0f);
    Dark::stepPossessedBody(s.phys, s.ecs, s.player, 1.0f / 60.0f);

    const PhysicsBodyId body = s.phys.bodyOf(s.player);
    Vector3f            pos;
    Quaternion          rot;
    ASSERT_TRUE(s.phys.getBodyPose(body, pos, rot));
    EXPECT_NEAR(pos.x, -30.0f, 1.0e-3f);
    EXPECT_NEAR(pos.z, 5.0f, 1.0e-3f);
    Vector3f lin;
    Vector3f ang;
    ASSERT_TRUE(s.phys.getBodyVelocity(body, lin, ang));
    EXPECT_LT(lin.x * lin.x + lin.y * lin.y + lin.z * lin.z, 1.0e-6f);
}
