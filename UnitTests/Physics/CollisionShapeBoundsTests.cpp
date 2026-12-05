#include <gtest/gtest.h>

#include "Math/MathHelper.h"
#include "Math/Quaternion.h"
#include "Physics/CollisionShape.h"

using Dark::Math::NearEqual;
using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
using Dark::Physics::CollisionGeom;
using Dark::Physics::CollisionPart;
using Dark::Physics::CollisionShape;

TEST(CollisionShapeBounds, AxisAlignedBoxMatchesExtents)
{
    CollisionShape shape;
    CollisionPart  part;
    part.geom        = CollisionGeom::Box;
    part.localPos    = Vector3f(1.0f, 2.0f, 3.0f);
    part.halfExtents = Vector3f(0.5f, 1.0f, 1.5f);
    shape.addPart(part);
    EXPECT_NEAR(shape.bounds().Min.x, 0.5f, 1.0e-5f);
    EXPECT_NEAR(shape.bounds().Max.x, 1.5f, 1.0e-5f);
    EXPECT_NEAR(shape.bounds().Min.y, 1.0f, 1.0e-5f);
    EXPECT_NEAR(shape.bounds().Max.y, 3.0f, 1.0e-5f);
}

TEST(CollisionShapeBounds, RotatedBoxIncludesRotatedCorners)
{
    CollisionShape shape;
    CollisionPart  part;
    part.geom        = CollisionGeom::Box;
    part.localPos    = Vector3f(0.0f, 0.0f, 0.0f);
    part.halfExtents = Vector3f(1.0f, 0.1f, 0.1f);
    // 90 degrees about Z: the long axis lies on Y, so the AABB y-extent is ~1, not 0.1.
    part.localRot    = Quaternion::FromAxisAngle(Vector3f(0.0f, 0.0f, 1.0f), 3.14159265f * 0.5f);
    shape.addPart(part);
    EXPECT_NEAR(shape.bounds().Max.y, 1.0f, 0.05f);
    EXPECT_NEAR(shape.bounds().Min.y, -1.0f, 0.05f);
    EXPECT_LT(shape.bounds().Max.x, 0.2f);
}

TEST(CollisionShapeBounds, RotatedCapsuleIncludesRotatedEnds)
{
    CollisionShape shape;
    CollisionPart  part;
    part.geom     = CollisionGeom::Capsule;
    part.radius   = 0.1f;
    part.capsuleA = Vector3f(0.0f, -1.0f, 0.0f);
    part.capsuleB = Vector3f(0.0f, 1.0f, 0.0f);
    part.localRot = Quaternion::FromAxisAngle(Vector3f(0.0f, 0.0f, 1.0f), 3.14159265f * 0.5f);
    shape.addPart(part);
    EXPECT_NEAR(shape.bounds().Max.x, 1.1f, 0.05f);
    EXPECT_NEAR(shape.bounds().Min.x, -1.1f, 0.05f);
    EXPECT_LT(shape.bounds().Max.y, 0.2f);
}
