#include <gtest/gtest.h>

#include "Collision/StaticCollision.h"
#include "Collision/SweptCollision.h"
#include "Math/AABox2f.h"
#include "Math/AABox3f.h"
#include "Math/Box2f.h"
#include "Math/Box3f.h"
#include "Math/Capsule2f.h"
#include "Math/Capsule3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"

using namespace Dark::Math;
using namespace Dark::Collision;

// Motion length 16, samples used to be at every 1 m. The wall sits in a 0.6 m gap
// between those samples (capsules occupy 0.2 m around each sample point).

constexpr float kMove = 16.0f;

TEST(SweptThinObstacle, CapsuleVsThinAabb)
{
    const Capsule3f cap{ Vector3f(-2.0f, 0.0f, 0.0f), Vector3f(-2.0f, 1.0f, 0.0f), 0.2f };
    const AABox3f   wall{ Vector3f(2.40f, -1.0f, -1.0f), Vector3f(2.45f, 2.0f, 1.0f) };
    const SweptHit3D hit = SweptIntersects(cap, Vector3f(kMove, 0.0f, 0.0f), wall);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, (2.40f - 0.2f - (-2.0f)) / kMove, 0.01f);
}

TEST(SweptThinObstacle, CapsuleVsThinCapsule)
{
    const Capsule3f mover{ Vector3f(-2.0f, 0.0f, 0.0f), Vector3f(-2.0f, 1.0f, 0.0f), 0.2f };
    const Capsule3f wall{ Vector3f(2.425f, 0.0f, 0.0f), Vector3f(2.425f, 1.0f, 0.0f), 0.02f };
    const SweptHit3D hit = SweptIntersects(mover, Vector3f(kMove, 0.0f, 0.0f), wall, Vector3f::ZERO);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, (2.425f - 0.02f - 0.2f - (-2.0f)) / kMove, 0.01f);
}

TEST(SweptThinObstacle, CapsuleVsThinObb)
{
    const Capsule3f cap{ Vector3f(-2.0f, 0.0f, 0.0f), Vector3f(-2.0f, 1.0f, 0.0f), 0.2f };
    const Box3f     wall = Box3f::FromCenterExtents(Vector3f(2.425f, 0.5f, 0.0f), Vector3f(0.025f, 1.5f, 1.0f));
    const SweptHit3D hit = SweptIntersects(cap, Vector3f(kMove, 0.0f, 0.0f), wall);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, (2.40f - 0.2f - (-2.0f)) / kMove, 0.01f);
}

TEST(SweptThinObstacle, ObbVsThinObb)
{
    const Box3f mover = Box3f::FromCenterExtents(Vector3f(-2.0f, 0.0f, 0.0f), Vector3f(0.2f, 0.5f, 0.2f));
    const Box3f wall  = Box3f::FromCenterExtents(Vector3f(2.425f, 0.0f, 0.0f), Vector3f(0.025f, 1.0f, 1.0f));
    const SweptHit3D hit = SweptIntersects(mover, Vector3f(kMove, 0.0f, 0.0f), wall, Vector3f::ZERO);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, (2.40f - 0.2f - (-2.0f)) / kMove, 0.02f);
}

TEST(SweptThinObstacle, Capsule2DVsThinAabb)
{
    const Capsule2f cap{ Vector2f(-2.0f, 0.0f), Vector2f(-2.0f, 1.0f), 0.2f };
    const AABox2f   wall{ Vector2f(2.40f, -1.0f), Vector2f(2.45f, 2.0f) };
    const SweptHit2D hit = SweptIntersects(cap, Vector2f(kMove, 0.0f), wall);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, (2.40f - 0.2f - (-2.0f)) / kMove, 0.01f);
}

TEST(SweptThinObstacle, Obb2DVsThinObb)
{
    const Box2f mover = Box2f::FromCenterExtents(Vector2f(-2.0f, 0.0f), Vector2f(0.2f, 0.5f));
    const Box2f wall  = Box2f::FromCenterExtents(Vector2f(2.425f, 0.0f), Vector2f(0.025f, 1.0f));
    const SweptHit2D hit = SweptIntersects(mover, Vector2f(kMove, 0.0f), wall, Vector2f::ZERO);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, (2.40f - 0.2f - (-2.0f)) / kMove, 0.02f);
}

// Motion is ~16 m mostly parallel to a thin slab. The normal component enters the
// slab and leaves again before t = 1. A 64-step gap/|delta| loop either misses
// or reports t = 1; the entry time is ~0.15.
constexpr float kGraze = 16.0f;
constexpr float kDrop = 0.06f;
constexpr float tEnter = (0.01f - 0.001f) / kDrop; // 0.15

TEST(SweptThinObstacle, GrazingCapsuleVsThinAabb)
{
    const Capsule3f cap{ Vector3f(0.0f, 0.03f, -0.5f), Vector3f(0.0f, 0.03f, 0.5f), 0.02f };
    const AABox3f   floor{ Vector3f(-100.0f, 0.0f, -100.0f), Vector3f(100.0f, 0.001f, 100.0f) };
    const SweptHit3D hit = SweptIntersects(cap, Vector3f(kGraze, -kDrop, 0.0f), floor);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, tEnter, 0.01f);
    EXPECT_LT(hit.t, 0.99f);
}

TEST(SweptThinObstacle, GrazingCapsule2DVsThinAabb)
{
    const Capsule2f cap{ Vector2f(0.0f, 0.03f), Vector2f(0.0f, 0.03f), 0.02f };
    const AABox2f   floor{ Vector2f(-100.0f, 0.0f), Vector2f(100.0f, 0.001f) };
    const SweptHit2D hit = SweptIntersects(cap, Vector2f(kGraze, -kDrop), floor);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, tEnter, 0.01f);
    EXPECT_LT(hit.t, 0.99f);
}

TEST(SweptThinObstacle, GrazingObbVsThinObb)
{
    const Box3f mover = Box3f::FromCenterExtents(Vector3f(0.0f, 0.03f, 0.0f), Vector3f(0.2f, 0.02f, 0.2f));
    const Box3f wall  = Box3f::FromCenterExtents(Vector3f(0.0f, 0.0005f, 0.0f), Vector3f(40.0f, 0.0005f, 40.0f));
    const SweptHit3D hit = SweptIntersects(mover, Vector3f(kGraze, -kDrop, 0.0f), wall, Vector3f::ZERO);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, tEnter, 0.01f);
    EXPECT_LT(hit.t, 0.99f);
}

TEST(SweptThinObstacle, GrazingObb2DVsThinObb)
{
    const Box2f mover = Box2f::FromCenterExtents(Vector2f(0.0f, 0.03f), Vector2f(0.2f, 0.02f));
    const Box2f wall  = Box2f::FromCenterExtents(Vector2f(0.0f, 0.0005f), Vector2f(40.0f, 0.0005f));
    const SweptHit2D hit = SweptIntersects(mover, Vector2f(kGraze, -kDrop), wall, Vector2f::ZERO);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, tEnter, 0.01f);
    EXPECT_LT(hit.t, 0.99f);
}
