#include <gtest/gtest.h>

#include "Math/AABox3f.h"
#include "Physics/CollisionCook.h"
#include "Physics/CollisionShape.h"

using Dark::Math::AABox3f;
using Dark::Math::Vector3f;
using Dark::Physics::CollisionCookDesc;
using Dark::Physics::CollisionCookKind;
using Dark::Physics::CollisionGeom;
using Dark::Physics::CollisionShape;
using Dark::Physics::cookCollisionShape;
using Dark::Physics::kPawnCapsuleRadius;
using Dark::Physics::kPawnDefaultHeight;

TEST(PawnCapsule, DefaultStandsOnOrigin)
{
    CollisionCookDesc desc;
    desc.kind = CollisionCookKind::Pawn;
    CollisionShape shape;
    ASSERT_TRUE(cookCollisionShape(desc, shape));
    ASSERT_EQ(shape.parts().size(), 1u);
    EXPECT_EQ(shape.parts()[0].geom, CollisionGeom::Capsule);
    EXPECT_NEAR(shape.parts()[0].radius, kPawnCapsuleRadius, 1.0e-5f);
    EXPECT_NEAR(shape.parts()[0].capsuleA.y, kPawnCapsuleRadius, 1.0e-5f);
    EXPECT_NEAR(shape.parts()[0].capsuleB.y, kPawnDefaultHeight - kPawnCapsuleRadius, 1.0e-5f);
}

TEST(PawnCapsule, FollowsModelMinMax)
{
    CollisionCookDesc desc;
    desc.kind   = CollisionCookKind::Pawn;
    desc.bounds = AABox3f(Vector3f(-0.4f, -0.2f, -0.3f), Vector3f(0.4f, 1.6f, 0.3f));
    CollisionShape shape;
    ASSERT_TRUE(cookCollisionShape(desc, shape));
    ASSERT_EQ(shape.parts().size(), 1u);
    EXPECT_NEAR(shape.parts()[0].localPos.x, 0.0f, 1.0e-5f);
    EXPECT_NEAR(shape.parts()[0].localPos.z, 0.0f, 1.0e-5f);
    EXPECT_NEAR(shape.parts()[0].capsuleA.y, -0.2f + kPawnCapsuleRadius, 1.0e-5f);
    EXPECT_NEAR(shape.parts()[0].capsuleB.y, 1.6f - kPawnCapsuleRadius, 1.0e-5f);
}
