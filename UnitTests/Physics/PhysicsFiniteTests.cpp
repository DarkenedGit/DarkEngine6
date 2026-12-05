#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Physics/CollisionShape.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsWorld.h"

#include <limits>
#include <vector>

using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
using Dark::Entity;
using Dark::PhysicsBodyMode;
using Dark::PhysicsComponent;
using Dark::PhysicsShapeKind;
using Dark::TransformComponent;
using Dark::World;
using Dark::Physics::CollisionGeom;
using Dark::Physics::CollisionPart;
using Dark::Physics::CollisionShape;
using Dark::Physics::PhysicsBodyDesc;
using Dark::Physics::PhysicsBodyId;
using Dark::Physics::PhysicsBoxDesc;
using Dark::Physics::PhysicsHeightFieldDesc;
using Dark::Physics::PhysicsWorld;
using Dark::Physics::PhysicsWorldDesc;
using Dark::Physics::kNullPhysicsBody;

namespace
{
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();

    PhysicsWorldDesc enabledDesc()
    {
        PhysicsWorldDesc desc;
        desc.enabled = true;
        return desc;
    }

    PhysicsBodyId makeBox(PhysicsWorld& phys, const Vector3f& pos, bool dynamic)
    {
        PhysicsBoxDesc box;
        box.position    = pos;
        box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
        box.dynamic     = dynamic;
        return phys.createBox(box);
    }

    CollisionPart boxPart(const Vector3f& pos)
    {
        CollisionPart part;
        part.geom        = CollisionGeom::Box;
        part.localPos    = pos;
        part.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
        return part;
    }

    Entity makeEntity(World& ecs, const Vector3f& pos)
    {
        Entity            e = ecs.createEntity();
        TransformComponent xf;
        xf.position = pos;
        ecs.emplace<TransformComponent>(e, xf);
        return e;
    }

    // A ray down onto `target` still hits after one step: the broadphase was not poisoned.
    void expectBroadphaseHealthy(PhysicsWorld& phys, PhysicsBodyId target)
    {
        ASSERT_TRUE(phys.step(1.0f / 60.0f));
        PhysicsWorld::RayQuery ray;
        ray.origin      = Vector3f(5.0f, 10.0f, 0.0f);
        ray.direction   = Vector3f(0.0f, -1.0f, 0.0f);
        ray.maxDistance = 20.0f;
        PhysicsWorld::RayHit hit;
        ASSERT_TRUE(phys.castRay(ray, hit));
        Vector3f   pos;
        Quaternion rot;
        ASSERT_TRUE(phys.getBodyPose(target, pos, rot));
        EXPECT_NEAR(hit.point.y, pos.y + 0.5f, 0.05f);
    }

    float bodyY(const PhysicsWorld& phys, PhysicsBodyId id)
    {
        Vector3f   pos;
        Quaternion rot;
        return phys.getBodyPose(id, pos, rot) ? pos.y : kNan;
    }
} // namespace

TEST(PhysicsFinite, NanPoseRejectedAndOtherBodiesStillHit)
{
    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    const PhysicsBodyId a = makeBox(phys, Vector3f(0.0f, 0.5f, 0.0f), true);
    const PhysicsBodyId b = makeBox(phys, Vector3f(5.0f, 0.5f, 0.0f), true);
    ASSERT_NE(a, kNullPhysicsBody);
    ASSERT_NE(b, kNullPhysicsBody);

    EXPECT_FALSE(phys.setBodyPose(a, Vector3f(kNan, 0.5f, 0.0f), Quaternion(1.0f, 0.0f, 0.0f, 0.0f)));
    EXPECT_FALSE(phys.setBodyPose(a, Vector3f(0.0f, 0.5f, 0.0f), Quaternion(kNan, 0.0f, 0.0f, 0.0f)));
    ASSERT_TRUE(phys.step(1.0f / 60.0f));

    PhysicsWorld::RayQuery ray;
    ray.origin      = Vector3f(5.0f, 10.0f, 0.0f);
    ray.direction   = Vector3f(0.0f, -1.0f, 0.0f);
    ray.maxDistance = 20.0f;
    PhysicsWorld::RayHit hit;
    EXPECT_TRUE(phys.castRay(ray, hit));
    EXPECT_NEAR(hit.point.y, bodyY(phys, b) + 0.5f, 0.05f);
}

TEST(PhysicsFinite, NonFiniteVelocityAndKinematicTargetRejected)
{
    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    const PhysicsBodyId box = makeBox(phys, Vector3f(0.0f, 0.5f, 0.0f), true);
    ASSERT_NE(box, kNullPhysicsBody);
    EXPECT_FALSE(phys.setBodyVelocity(box, Vector3f(kInf, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f)));
    EXPECT_FALSE(phys.setBodyVelocity(box, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, kNan, 0.0f)));
}

TEST(PhysicsFinite, NanKinematicTargetRejectedAndPoseUnchanged)
{
    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    World  ecs;
    Entity e = makeEntity(ecs, Vector3f(0.0f, 0.5f, 0.0f));
    PhysicsComponent settings;
    settings.mode  = PhysicsBodyMode::Kinematic;
    settings.shape = PhysicsShapeKind::Capsule;
    ecs.emplace<PhysicsComponent>(e, settings);
    ASSERT_TRUE(Dark::Physics::bindPhysicsEntity(phys, ecs, e));
    const PhysicsBodyId body = phys.bodyOf(e);
    ASSERT_NE(body, kNullPhysicsBody);

    const Quaternion identity(1.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_FALSE(phys.moveKinematicTo(body, Vector3f(kNan, 0.0f, 0.0f), identity, 1.0f / 60.0f));
    EXPECT_FALSE(phys.moveKinematicTo(body, Vector3f(0.0f, 0.5f, 0.0f), Quaternion(kNan, 0.0f, 0.0f, 0.0f), 1.0f / 60.0f));
    ASSERT_TRUE(phys.step(1.0f / 60.0f));
    Vector3f   pos;
    Quaternion rot;
    ASSERT_TRUE(phys.getBodyPose(body, pos, rot));
    EXPECT_NEAR(pos.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(pos.y, 0.5f, 1.0e-4f);
    // A finite target still moves it.
    EXPECT_TRUE(phys.moveKinematicTo(body, Vector3f(0.5f, 0.5f, 0.0f), identity, 1.0f / 60.0f));
}

TEST(PhysicsFinite, NanPartGeometryRejectedAndBroadphaseSurvives)
{
    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    const PhysicsBodyId other = makeBox(phys, Vector3f(5.0f, 0.5f, 0.0f), true);
    ASSERT_NE(other, kNullPhysicsBody);

    World ecs;
    // Every kind of non-finite part, alone: the body is refused.
    CollisionPart badPos = boxPart(Vector3f(kNan, 0.0f, 0.0f));
    CollisionPart badExt = boxPart(Vector3f(0.0f, 0.0f, 0.0f));
    badExt.halfExtents.y = kNan;
    CollisionPart badRad;
    badRad.geom   = CollisionGeom::Sphere;
    badRad.radius = kNan;
    CollisionPart badCap;
    badCap.geom     = CollisionGeom::Capsule;
    badCap.capsuleB = Vector3f(0.0f, kInf, 0.0f);
    CollisionPart badHull;
    badHull.geom       = CollisionGeom::Hull;
    badHull.hullPoints = { Vector3f(0, 0, 0), Vector3f(1, 0, 0), Vector3f(0, 1, 0), Vector3f(0, 0, kNan) };
    for (const CollisionPart& part : { badPos, badExt, badRad, badCap, badHull })
    {
        CollisionShape shape;
        shape.addPart(part);
        PhysicsBodyDesc desc;
        desc.mode  = PhysicsBodyMode::Dynamic;
        desc.shape = &shape;
        EXPECT_FALSE(phys.createBody(ecs, makeEntity(ecs, Vector3f(0.0f, 2.0f, 0.0f)), desc));
    }

    // A bad part next to a good one is skipped; the good one stays.
    CollisionShape mixed;
    mixed.addPart(boxPart(Vector3f(0.0f, 0.0f, 0.0f)));
    mixed.addPart(badPos);
    PhysicsBodyDesc desc;
    desc.mode  = PhysicsBodyMode::Dynamic;
    desc.shape = &mixed;
    EXPECT_TRUE(phys.createBody(ecs, makeEntity(ecs, Vector3f(0.0f, 2.0f, 0.0f)), desc));
    expectBroadphaseHealthy(phys, other);
}

TEST(PhysicsFinite, NonFiniteMaterialAndDampingRejected)
{
    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    const PhysicsBodyId other = makeBox(phys, Vector3f(5.0f, 0.5f, 0.0f), true);
    ASSERT_NE(other, kNullPhysicsBody);

    PhysicsBoxDesc box;
    box.dynamic = true;
    box.density = kNan;
    EXPECT_EQ(phys.createBox(box), kNullPhysicsBody);
    box.density  = 1.0f;
    box.friction = kInf;
    EXPECT_EQ(phys.createBox(box), kNullPhysicsBody);

    std::vector<float> heights(16, 0.0f);
    PhysicsHeightFieldDesc hf;
    hf.heights  = heights.data();
    hf.countX   = 4;
    hf.countZ   = 4;
    hf.friction = kNan;
    EXPECT_EQ(phys.createHeightField(hf), kNullPhysicsBody);

    World          ecs;
    CollisionShape shape;
    shape.addPart(boxPart(Vector3f(0.0f, 0.0f, 0.0f)));
    float PhysicsBodyDesc::* const fields[] = { &PhysicsBodyDesc::density,       &PhysicsBodyDesc::friction,       &PhysicsBodyDesc::restitution,
                                                &PhysicsBodyDesc::linearDamping, &PhysicsBodyDesc::angularDamping, &PhysicsBodyDesc::gravityScale };
    for (auto field : fields)
    {
        PhysicsBodyDesc desc;
        desc.mode  = PhysicsBodyMode::Dynamic;
        desc.shape = &shape;
        desc.*field = kNan;
        Entity e    = makeEntity(ecs, Vector3f(0.0f, 2.0f, 0.0f));
        EXPECT_FALSE(phys.createBody(ecs, e, desc));
        EXPECT_FALSE(phys.isBound(e));
    }
    expectBroadphaseHealthy(phys, other);
}

TEST(PhysicsFinite, NonFiniteWorldAndBoxDescsRejected)
{
    PhysicsWorldDesc desc = enabledDesc();
    desc.gravity          = kNan;
    PhysicsWorld bad;
    EXPECT_FALSE(bad.create(desc));
    desc          = enabledDesc();
    desc.timeStep = kNan;
    EXPECT_FALSE(bad.create(desc));

    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    EXPECT_EQ(makeBox(phys, Vector3f(kNan, 0.0f, 0.0f), true), kNullPhysicsBody);
    PhysicsBoxDesc box;
    box.halfExtents = Vector3f(0.5f, kNan, 0.5f);
    EXPECT_EQ(phys.createBox(box), kNullPhysicsBody);
}

TEST(PhysicsFinite, NanHeightSampleDoesNotDropProps)
{
    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    std::vector<float> heights(16 * 16, 0.0f);
    heights[0] = kNan; // first sample seeds the min/max scan
    PhysicsHeightFieldDesc hf;
    hf.heights  = heights.data();
    hf.countX   = 16;
    hf.countZ   = 16;
    hf.cellSize = 1.0f;
    hf.origin   = Vector3f(-8.0f, 0.0f, -8.0f);
    ASSERT_NE(phys.createHeightField(hf), kNullPhysicsBody);

    const PhysicsBodyId box    = makeBox(phys, Vector3f(0.0f, 2.0f, 0.0f), true);
    const PhysicsBodyId onBad  = makeBox(phys, Vector3f(-7.4f, 2.0f, -7.4f), true);
    ASSERT_NE(box, kNullPhysicsBody);
    ASSERT_NE(onBad, kNullPhysicsBody);
    for (int i = 0; i < 120; ++i)
        ASSERT_TRUE(phys.step(1.0f / 60.0f));
    EXPECT_NEAR(bodyY(phys, box), 0.5f, 0.1f);
    // Over the NaN cell, which now holds the lowest finite height (0).
    EXPECT_NEAR(bodyY(phys, onBad), 0.5f, 0.1f);
}

TEST(PhysicsFinite, AllNanHeightFieldRejected)
{
    PhysicsWorld phys;
    ASSERT_TRUE(phys.create(enabledDesc()));
    std::vector<float> heights(4, kNan);
    PhysicsHeightFieldDesc hf;
    hf.heights = heights.data();
    hf.countX  = 2;
    hf.countZ  = 2;
    EXPECT_EQ(phys.createHeightField(hf), kNullPhysicsBody);
}
