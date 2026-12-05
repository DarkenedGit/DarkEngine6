#include <gtest/gtest.h>

#include "Collision/SweptCollision.h"
#include "Math/AABox2f.h"
#include "Math/AABox3f.h"
#include "Math/Box3f.h"
#include "Math/Capsule2f.h"
#include "Math/Capsule3f.h"
#include "Math/Sphere2f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"

#include <cmath>
#include <limits>

using namespace Dark::Math;
using namespace Dark::Collision;

namespace
{
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();

    const AABox3f kBox(Vector3f(-1.0f, -1.0f, -1.0f), Vector3f(1.0f, 1.0f, 1.0f));
}

// ---- point vs AABB ---------------------------------------------------------------------------

TEST(SweptBasic, PointAabbHitMissGrazeCornerPassThrough)
{
    // Straight hit on the -x face at x = -1.
    SweptHit3D hit = SweptIntersects(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(10.0f, 0.0f, 0.0f), kBox);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.4f, 1.0e-4f);
    EXPECT_NEAR(hit.normal.x, -1.0f, 1.0e-4f);

    // Short of the box.
    EXPECT_FALSE(SweptIntersects(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(3.0f, 0.0f, 0.0f), kBox).hit);
    // Passes beside it.
    EXPECT_FALSE(SweptIntersects(Vector3f(-5.0f, 1.5f, 0.0f), Vector3f(10.0f, 0.0f, 0.0f), kBox).hit);
    // Grazes the top edge exactly: a touch counts as a hit or a miss, but never a bad t.
    const SweptHit3D graze = SweptIntersects(Vector3f(-5.0f, 1.0f, 0.0f), Vector3f(10.0f, 0.0f, 0.0f), kBox);
    if (graze.hit)
    {
        EXPECT_GE(graze.t, 0.0f);
        EXPECT_LE(graze.t, 1.0f);
    }
    // Corner entry along the diagonal.
    hit = SweptIntersects(Vector3f(-3.0f, -3.0f, -3.0f), Vector3f(4.0f, 4.0f, 4.0f), kBox);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.5f, 1.0e-4f);
    // Passes completely through: still reports the first contact.
    hit = SweptIntersects(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(100.0f, 0.0f, 0.0f), kBox);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.04f, 1.0e-4f);
}

TEST(SweptBasic, PointAabbStartInsideAndZeroDelta)
{
    SweptHit3D hit = SweptIntersects(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(5.0f, 0.0f, 0.0f), kBox);
    ASSERT_TRUE(hit.hit);
    EXPECT_FLOAT_EQ(hit.t, 0.0f);
    hit = SweptIntersects(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), kBox);
    EXPECT_TRUE(hit.hit);
    EXPECT_FALSE(SweptIntersects(Vector3f(5.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), kBox).hit);
}

// ---- sphere vs sphere and AABB vs AABB -------------------------------------------------------

TEST(SweptBasic, SphereSphereHitMissAndStartInside)
{
    const Sphere3f target(Vector3f(0.0f, 0.0f, 0.0f), 1.0f);
    SweptHit3D     hit = SweptIntersects(Sphere3f(Vector3f(-5.0f, 0.0f, 0.0f), 0.5f), Vector3f(10.0f, 0.0f, 0.0f), target);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.35f, 1.0e-4f); // centers 1.5 apart at contact
    EXPECT_FALSE(SweptIntersects(Sphere3f(Vector3f(-5.0f, 3.0f, 0.0f), 0.5f), Vector3f(10.0f, 0.0f, 0.0f), target).hit);
    hit = SweptIntersects(Sphere3f(Vector3f(0.5f, 0.0f, 0.0f), 0.5f), Vector3f(10.0f, 0.0f, 0.0f), target);
    ASSERT_TRUE(hit.hit);
    EXPECT_FLOAT_EQ(hit.t, 0.0f);
    // Moving away from an overlap is still an overlap at t = 0.
    hit = SweptIntersects(Sphere3f(Vector3f(0.5f, 0.0f, 0.0f), 0.5f), Vector3f(-10.0f, 0.0f, 0.0f), target);
    ASSERT_TRUE(hit.hit);
    EXPECT_FLOAT_EQ(hit.t, 0.0f);
}

TEST(SweptBasic, SphereSphereRelativeMotion)
{
    const Sphere3f a(Vector3f(-5.0f, 0.0f, 0.0f), 0.5f);
    const Sphere3f b(Vector3f(5.0f, 0.0f, 0.0f), 0.5f);
    // Relative closing speed 12, gap 9 (centers 10 apart, radii 0.5+0.5), contact at t = 0.75.
    const SweptHit3D hit = SweptIntersects(a, Vector3f(6.0f, 0.0f, 0.0f), b, Vector3f(-6.0f, 0.0f, 0.0f));
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.75f, 1.0e-3f);
    // Same velocity: the gap never closes.
    EXPECT_FALSE(SweptIntersects(a, Vector3f(4.0f, 0.0f, 0.0f), b, Vector3f(4.0f, 0.0f, 0.0f)).hit);
}

TEST(SweptBasic, AabbAabbHitMissCornerAndStartInside)
{
    const AABox3f mover(Vector3f(-6.0f, -0.5f, -0.5f), Vector3f(-5.0f, 0.5f, 0.5f));
    SweptHit3D    hit = SweptIntersects(mover, Vector3f(10.0f, 0.0f, 0.0f), kBox);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.4f, 1.0e-4f);
    EXPECT_FALSE(SweptIntersects(mover, Vector3f(10.0f, 5.0f, 0.0f), kBox).hit);
    // Corner to corner.
    const AABox3f diag(Vector3f(-4.0f, -4.0f, -4.0f), Vector3f(-3.0f, -3.0f, -3.0f));
    hit = SweptIntersects(diag, Vector3f(4.0f, 4.0f, 4.0f), kBox);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.5f, 1.0e-3f);
    // Start inside.
    hit = SweptIntersects(AABox3f(Vector3f(-0.5f, -0.5f, -0.5f), Vector3f(0.5f, 0.5f, 0.5f)), Vector3f(3.0f, 0.0f, 0.0f), kBox);
    ASSERT_TRUE(hit.hit);
    EXPECT_FLOAT_EQ(hit.t, 0.0f);
}

TEST(SweptBasic, ThinAabbIsNotTunnelled)
{
    const AABox3f wall(Vector3f(10.0f, -5.0f, -5.0f), Vector3f(10.001f, 5.0f, 5.0f));
    const SweptHit3D hit = SweptIntersects(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(50.0f, 0.0f, 0.0f), wall);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.2f, 1.0e-4f);
    const SweptHit3D sphere = SweptIntersects(Sphere3f(Vector3f(0.0f, 0.0f, 0.0f), 0.1f), Vector3f(50.0f, 0.0f, 0.0f), wall);
    ASSERT_TRUE(sphere.hit);
    EXPECT_NEAR(sphere.t, (10.0f - 0.1f) / 50.0f, 1.0e-3f);
}

// ---- 2D ---------------------------------------------------------------------------------------

TEST(SweptBasic, PointAabb2DHitMissAndStartInside)
{
    const AABox2f box(Vector2f(-1.0f, -1.0f), Vector2f(1.0f, 1.0f));
    SweptHit2D    hit = SweptIntersects(Vector2f(-5.0f, 0.0f), Vector2f(10.0f, 0.0f), box);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.4f, 1.0e-4f);
    EXPECT_FALSE(SweptIntersects(Vector2f(-5.0f, 2.0f), Vector2f(10.0f, 0.0f), box).hit);
    hit = SweptIntersects(Vector2f(0.0f, 0.0f), Vector2f(10.0f, 0.0f), box);
    ASSERT_TRUE(hit.hit);
    EXPECT_FLOAT_EQ(hit.t, 0.0f);
}

TEST(SweptBasic, CircleCircle2DHitMissAndStartInside)
{
    const Sphere2f target(Vector2f(0.0f, 0.0f), 1.0f);
    SweptHit2D     hit = SweptIntersects(Sphere2f(Vector2f(-5.0f, 0.0f), 0.5f), Vector2f(10.0f, 0.0f), target);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, 0.35f, 1.0e-4f);
    EXPECT_FALSE(SweptIntersects(Sphere2f(Vector2f(-5.0f, 3.0f), 0.5f), Vector2f(10.0f, 0.0f), target).hit);
    hit = SweptIntersects(Sphere2f(Vector2f(0.5f, 0.0f), 0.5f), Vector2f(10.0f, 0.0f), target);
    ASSERT_TRUE(hit.hit);
    EXPECT_FLOAT_EQ(hit.t, 0.0f);
}

// ---- degenerate input -------------------------------------------------------------------------

TEST(SweptBasic, NonFiniteInputIsAMiss)
{
    const SweptHit3D cases[] = {
        SweptIntersects(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(kNan, 0.0f, 0.0f), kBox),
        SweptIntersects(Vector3f(kNan, 0.0f, 0.0f), Vector3f(10.0f, 0.0f, 0.0f), kBox),
        SweptIntersects(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(kInf, 0.0f, 0.0f), kBox),
        SweptIntersects(Sphere3f(Vector3f(-5.0f, 0.0f, 0.0f), kNan), Vector3f(10.0f, 0.0f, 0.0f), Sphere3f(Vector3f(0.0f, 0.0f, 0.0f), 1.0f)),
        SweptIntersects(Sphere3f(Vector3f(-5.0f, 0.0f, 0.0f), 0.5f), Vector3f(kNan, 0.0f, 0.0f), Sphere3f(Vector3f(0.0f, 0.0f, 0.0f), 1.0f)),
        // Capsule overloads: a zero-delta +Inf radius was "inside" at t = 0; a degenerate
        // capsule plus a NaN delta stored hit == true with a NaN t.
        SweptIntersects(Vector3f(10.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), Capsule3f(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f), kInf)),
        SweptIntersects(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(kNan, 0.0f, 0.0f), Capsule3f(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), 1.0f)),
    };
    for (const SweptHit3D& hit : cases)
        EXPECT_FALSE(hit.hit);
}

TEST(SweptBasic, NonFiniteCapsuleInputIsAMiss)
{
    const Vector3f  from(-5.0f, 0.0f, 0.0f);
    const Vector3f  ahead(10.0f, 0.0f, 0.0f);
    const Vector3f  zero(0.0f, 0.0f, 0.0f);
    const Vector3f  badVec(kNan, 0.0f, 0.0f);
    const Capsule3f upright(Vector3f(0.0f, -1.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f), 0.5f);
    const Capsule3f infRadius(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f), kInf);
    const Capsule3f degenerate(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), 1.0f);
    const Capsule3f badPoint(Vector3f(kNan, 0.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f), 0.5f);
    const Sphere3f  mover(from, 0.5f);
    const Sphere3f  target(Vector3f(0.0f, 0.0f, 0.0f), 1.0f);

    EXPECT_FALSE(SweptIntersects(from, zero, infRadius).hit);
    EXPECT_FALSE(SweptIntersects(mover, zero, infRadius).hit);
    EXPECT_FALSE(SweptIntersects(infRadius, zero, target).hit);
    EXPECT_FALSE(SweptIntersects(from, badVec, degenerate).hit);
    EXPECT_FALSE(SweptIntersects(mover, badVec, degenerate).hit);
    EXPECT_FALSE(SweptIntersects(degenerate, badVec, target).hit);
    EXPECT_FALSE(SweptIntersects(badPoint, ahead, upright).hit);
    EXPECT_FALSE(SweptIntersects(upright, ahead, badPoint).hit);
    EXPECT_FALSE(SweptIntersects(badPoint, ahead, kBox).hit);
    EXPECT_FALSE(SweptIntersects(badPoint, ahead, Box3f::FromCenterExtents(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 1.0f, 1.0f))).hit);
    EXPECT_TRUE(SweptIntersects(from, ahead, upright).hit);
    EXPECT_TRUE(SweptIntersects(mover, ahead, upright).hit);

    const Vector2f   from2(-5.0f, 0.0f);
    const Vector2f   ahead2(10.0f, 0.0f);
    const Vector2f   zero2(0.0f, 0.0f);
    const Vector2f   bad2(kNan, 0.0f);
    const Capsule2f  upright2(Vector2f(0.0f, -1.0f), Vector2f(0.0f, 1.0f), 0.5f);
    const Capsule2f  infRadius2(Vector2f(0.0f, 0.0f), Vector2f(0.0f, 1.0f), kInf);
    const Capsule2f  degenerate2(Vector2f(0.0f, 0.0f), Vector2f(0.0f, 0.0f), 1.0f);
    const Sphere2f   mover2(from2, 0.5f);
    EXPECT_FALSE(SweptIntersects(from2, zero2, infRadius2).hit);
    EXPECT_FALSE(SweptIntersects(mover2, zero2, infRadius2).hit);
    EXPECT_FALSE(SweptIntersects(from2, bad2, degenerate2).hit);
    EXPECT_FALSE(SweptIntersects(mover2, bad2, degenerate2).hit);
    EXPECT_TRUE(SweptIntersects(from2, ahead2, upright2).hit);
}

TEST(SweptBasic, ZeroSizeShapesDoNotCrash)
{
    const AABox3f flat(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f));
    const SweptHit3D point = SweptIntersects(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(10.0f, 0.0f, 0.0f), flat);
    if (point.hit)
    {
        EXPECT_GE(point.t, 0.0f);
        EXPECT_LE(point.t, 1.0f);
    }
    const SweptHit3D zeroRadius = SweptIntersects(Sphere3f(Vector3f(-5.0f, 0.0f, 0.0f), 0.0f), Vector3f(10.0f, 0.0f, 0.0f), Sphere3f(Vector3f(0.0f, 0.0f, 0.0f), 0.0f));
    if (zeroRadius.hit)
    {
        EXPECT_GE(zeroRadius.t, 0.0f);
        EXPECT_LE(zeroRadius.t, 1.0f);
    }
}

TEST(SweptBasic, NonFiniteInputIsAMissAcrossShapePairs)
{
    const Vector3f  ahead(10.0f, 0.0f, 0.0f);
    const Vector3f  from(-5.0f, 0.0f, 0.0f);
    const Vector3f  badVec(kNan, 0.0f, 0.0f);
    const Sphere3f  sphere(Vector3f(0.0f, 0.0f, 0.0f), 1.0f);
    const Box3f     obb = Box3f::FromCenterExtents(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 1.0f, 1.0f));
    const Box3f     badObb = Box3f::FromCenterExtents(Vector3f(kNan, 0.0f, 0.0f), Vector3f(1.0f, 1.0f, 1.0f));
    const AABox3f   badBox(Vector3f(kNan, -1.0f, -1.0f), Vector3f(1.0f, 1.0f, 1.0f));
    const Sphere3f  mover(from, 0.5f);

    EXPECT_FALSE(SweptIntersects(from, ahead, badBox).hit);
    EXPECT_FALSE(SweptIntersects(from, badVec, sphere).hit);
    EXPECT_FALSE(SweptIntersects(from, ahead, badObb).hit);
    EXPECT_FALSE(SweptIntersects(from, badVec, obb).hit);
    EXPECT_FALSE(SweptIntersects(mover, ahead, badBox).hit);
    EXPECT_FALSE(SweptIntersects(mover, badVec, kBox).hit);
    EXPECT_FALSE(SweptIntersects(mover, ahead, badObb).hit);
    EXPECT_FALSE(SweptIntersects(mover, badVec, obb).hit);
    EXPECT_FALSE(SweptIntersects(kBox, badVec, kBox).hit);
    EXPECT_FALSE(SweptIntersects(badBox, ahead, kBox).hit);
    EXPECT_FALSE(SweptIntersects(obb, badVec, obb).hit);
    EXPECT_FALSE(SweptIntersects(obb, ahead, badObb).hit);
    // The same shapes with finite values do hit, so the guards are not what makes these misses.
    EXPECT_TRUE(SweptIntersects(from, ahead, kBox).hit);
    EXPECT_TRUE(SweptIntersects(mover, ahead, obb).hit);
    EXPECT_TRUE(SweptIntersects(obb, Vector3f(-10.0f, 0.0f, 0.0f), Box3f::FromCenterExtents(Vector3f(-5.0f, 0.0f, 0.0f), Vector3f(1.0f, 1.0f, 1.0f))).hit);
}

TEST(SweptBasic, NonFiniteInput2DIsAMiss)
{
    const Vector2f   from(-5.0f, 0.0f);
    const Vector2f   ahead(10.0f, 0.0f);
    const Vector2f   badVec(kNan, 0.0f);
    const AABox2f    box(Vector2f(-1.0f, -1.0f), Vector2f(1.0f, 1.0f));
    const AABox2f    badBox(Vector2f(kNan, -1.0f), Vector2f(1.0f, 1.0f));
    const Sphere2f   circle(Vector2f(0.0f, 0.0f), 1.0f);
    const Sphere2f   mover(from, 0.5f);

    EXPECT_FALSE(SweptIntersects(from, badVec, box).hit);
    EXPECT_FALSE(SweptIntersects(from, ahead, badBox).hit);
    EXPECT_FALSE(SweptIntersects(from, badVec, circle).hit);
    EXPECT_FALSE(SweptIntersects(mover, badVec, circle).hit);
    EXPECT_FALSE(SweptIntersects(mover, badVec, box).hit);
    EXPECT_FALSE(SweptIntersects(mover, ahead, badBox).hit);
    EXPECT_FALSE(SweptIntersects(box, badVec, box).hit);
    EXPECT_FALSE(SweptIntersects(badBox, ahead, box).hit);
    EXPECT_TRUE(SweptIntersects(from, ahead, box).hit);
    EXPECT_TRUE(SweptIntersects(mover, ahead, circle).hit);
}
