#include <gtest/gtest.h>

#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Physics/PhysicsWorld.h"

#include <limits>
#include <vector>

using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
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
    EXPECT_FALSE(phys.moveKinematicTo(box, Vector3f(kNan, 0.0f, 0.0f), Quaternion(1.0f, 0.0f, 0.0f, 0.0f), 1.0f / 60.0f));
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
