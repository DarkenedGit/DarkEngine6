#include <gtest/gtest.h>

#include "Math/AABox3f.h"
#include "Math/Vector3f.h"
#include "Physics/CollisionCook.h"

#include <cmath>
#include <vector>

using Dark::Math::AABox3f;
using Dark::Math::Vector3f;
using Dark::Physics::cookHullPoints;

namespace
{
    // UV sphere in ring order, so the first 32 to 64 points are one cap.
    std::vector<Vector3f> uvSphere(int rings, int segments, float radius)
    {
        std::vector<Vector3f> pts;
        for (int r = 0; r <= rings; ++r)
        {
            const float phi = 3.14159265f * static_cast<float>(r) / static_cast<float>(rings);
            for (int s = 0; s < segments; ++s)
            {
                const float theta = 6.28318531f * static_cast<float>(s) / static_cast<float>(segments);
                pts.emplace_back(radius * std::sin(phi) * std::cos(theta), radius * std::sin(phi) * std::sin(theta), radius * std::cos(phi));
            }
        }
        return pts;
    }

    AABox3f boundsOf(const std::vector<Vector3f>& pts)
    {
        AABox3f box = AABox3f::Empty();
        for (const Vector3f& p : pts)
            box.ExpandToInclude(p);
        return box;
    }
} // namespace

TEST(CollisionHull, HullSpansWholeMesh)
{
    const std::vector<Vector3f> mesh = uvSphere(10, 20, 1.0f);
    ASSERT_GT(mesh.size(), 200u);
    for (int maxVerts : {32, 64})
    {
        const std::vector<Vector3f> hull = cookHullPoints(mesh, maxVerts);
        ASSERT_GE(hull.size(), 4u);
        EXPECT_LE(hull.size(), static_cast<size_t>(maxVerts));
        const AABox3f box = boundsOf(hull);
        EXPECT_LT(box.Min.z, -0.9f) << maxVerts;
        EXPECT_GT(box.Max.z, 0.9f) << maxVerts;
        EXPECT_LT(box.Min.x, -0.8f) << maxVerts;
        EXPECT_GT(box.Max.x, 0.8f) << maxVerts;
    }
}

TEST(CollisionHull, HullAboveSampleCapKeepsExtremes)
{
    // 10,000 points: above the 4,096 sample cap. The far tip is the last point.
    std::vector<Vector3f> pts = uvSphere(99, 100, 1.0f);
    pts.emplace_back(0.0f, 0.0f, 3.0f);
    const std::vector<Vector3f> hull = cookHullPoints(pts, 64);
    ASSERT_GE(hull.size(), 4u);
    const AABox3f box = boundsOf(hull);
    EXPECT_NEAR(box.Max.z, 3.0f, 1.0e-4f);
    EXPECT_LT(box.Min.z, -0.9f);
}

TEST(CollisionHull, DuplicatesAndFlatInputAreDegenerate)
{
    const std::vector<Vector3f> dup(100, Vector3f(1.0f, 2.0f, 3.0f));
    EXPECT_TRUE(cookHullPoints(dup, 32).empty());
    const std::vector<Vector3f> flat = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0.5f, 0.5f, 0}};
    EXPECT_TRUE(cookHullPoints(flat, 32).empty());
}

TEST(CollisionHull, TetrahedronKeepsAllCorners)
{
    const std::vector<Vector3f> tet = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
    EXPECT_EQ(cookHullPoints(tet, 32).size(), 4u);
}
