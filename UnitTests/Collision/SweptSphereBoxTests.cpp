#include <gtest/gtest.h>

#include "Collision/SweptCollision.h"
#include "Math/AABox3f.h"
#include "Math/Box3f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector3f.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

using namespace Dark::Math;
using namespace Dark::Collision;

namespace
{
    // Brute-force time of first contact: dense samples, then bisection. -1 for a miss.
    float referenceToi(const Vector3f& p0, const Vector3f& d, const Vector3f& bmin, const Vector3f& bmax, float r, float& minGap)
    {
        auto gap = [&](float t) {
            const Vector3f p = p0 + d * t;
            const Vector3f q(std::clamp(p.x, bmin.x, bmax.x), std::clamp(p.y, bmin.y, bmax.y), std::clamp(p.z, bmin.z, bmax.z));
            return (p - q).Magnitude() - r;
        };
        minGap         = gap(0.0f);
        float  prev    = 0.0f;
        const int kN   = 4096;
        if (minGap <= 0.0f)
            return 0.0f;
        for (int i = 1; i <= kN; ++i)
        {
            const float t = static_cast<float>(i) / kN;
            const float g = gap(t);
            minGap        = std::min(minGap, g);
            if (g <= 0.0f)
            {
                float lo = prev;
                float hi = t;
                for (int k = 0; k < 30; ++k)
                {
                    const float mid = 0.5f * (lo + hi);
                    (gap(mid) <= 0.0f ? hi : lo) = mid;
                }
                return hi;
            }
            prev = t;
        }
        return -1.0f;
    }

    struct Lcg
    {
        uint32_t state = 12345u;
        float next(float lo, float hi)
        {
            state = state * 1664525u + 1013904223u;
            return lo + (hi - lo) * static_cast<float>(state >> 8) / static_cast<float>(1u << 24);
        }
    };

    const Vector3f kMin(-1.0f, -0.5f, -2.0f);
    const Vector3f kMax(1.0f, 0.5f, 2.0f);
} // namespace

TEST(SweptSphereBox, AabbPassByEdgeIsMiss)
{
    // Path along z at x = y offset 0.4 past the edge: 0.566 from the edge, more than r = 0.45,
    // but inside the square-expanded box.
    const Sphere3f   s(Vector3f(1.4f, 0.9f, -5.0f), 0.45f);
    const SweptHit3D hit = SweptIntersects(s, Vector3f(0.0f, 0.0f, 10.0f), AABox3f(kMin, kMax));
    EXPECT_FALSE(hit.hit);
}

TEST(SweptSphereBox, AabbCornerHitIsOnTheRoundedCorner)
{
    // Aimed at the corner along the diagonal: contact when the center is r from the corner.
    const float      r = 0.45f;
    const Vector3f   dir = Vector3f(1.0f, 1.0f, 1.0f) * (1.0f / std::sqrt(3.0f));
    const Vector3f   p0  = kMax + dir * 3.0f;
    const SweptHit3D hit = SweptIntersects(Sphere3f(p0, r), dir * -3.0f, AABox3f(kMin, kMax));
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.t, (3.0f - r) / 3.0f, 1.0e-4f);
    EXPECT_NEAR(hit.normal.Dot(dir), 1.0f, 1.0e-4f);
}

TEST(SweptSphereBox, AabbMatchesBruteForce)
{
    Lcg rng;
    int checked = 0;
    for (int i = 0; i < 4000; ++i)
    {
        const float    r  = rng.next(0.05f, 0.8f);
        const Vector3f p0(rng.next(-4.0f, 4.0f), rng.next(-4.0f, 4.0f), rng.next(-5.0f, 5.0f));
        const Vector3f p1(rng.next(-4.0f, 4.0f), rng.next(-4.0f, 4.0f), rng.next(-5.0f, 5.0f));
        const Vector3f d = p1 - p0;
        float          minGap = 0.0f;
        const float    ref    = referenceToi(p0, d, kMin, kMax, r, minGap);
        if (std::fabs(minGap) < 2.0e-3f)
            continue; // grazing: either answer is fine
        const SweptHit3D hit = SweptIntersects(Sphere3f(p0, r), d, AABox3f(kMin, kMax));
        ASSERT_EQ(hit.hit, ref >= 0.0f) << "case " << i;
        if (hit.hit)
        {
            EXPECT_NEAR(hit.t, ref, 2.0e-3f) << "case " << i;
        }
        ++checked;
    }
    EXPECT_GT(checked, 2500);
}

TEST(SweptSphereBox, ObbCleanMissIsMiss)
{
    // 45 degrees about Y; the path passes 0.3 beyond the rotated corner.
    const float      c = std::sqrt(0.5f);
    const Box3f      box(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(c, 0.0f, -c), Vector3f(0.0f, 1.0f, 0.0f), Vector3f(c, 0.0f, c), 1.0f, 1.0f, 1.0f);
    const float      reach = std::sqrt(2.0f) + 0.5f + 0.3f;
    const Sphere3f   s(Vector3f(reach, 0.0f, -4.0f), 0.5f);
    const SweptHit3D hit = SweptIntersects(s, Vector3f(0.0f, 0.0f, 8.0f), box);
    EXPECT_FALSE(hit.hit);
}

TEST(SweptSphereBox, ObbPassThroughReportsFirstContact)
{
    const float      c = std::sqrt(0.5f);
    const Box3f      box(Vector3f(2.0f, 0.0f, 0.0f), Vector3f(c, 0.0f, -c), Vector3f(0.0f, 1.0f, 0.0f), Vector3f(c, 0.0f, c), 1.0f, 1.0f, 1.0f);
    // Straight through the center along x: the rotated corner sits at x = 2 - sqrt(2).
    const Sphere3f   s(Vector3f(-2.0f, 0.0f, 0.0f), 0.25f);
    const SweptHit3D hit = SweptIntersects(s, Vector3f(8.0f, 0.0f, 0.0f), box);
    ASSERT_TRUE(hit.hit);
    const float expected = (2.0f - std::sqrt(2.0f) - 0.25f + 2.0f) / 8.0f;
    EXPECT_NEAR(hit.t, expected, 1.0e-4f);
    EXPECT_NEAR(hit.normal.x, -1.0f, 1.0e-4f);
}

TEST(SweptSphereBox, ObbMatchesRotatedAabbBruteForce)
{
    // Rotate the AABB cases by a fixed rotation and compare against the box-space reference.
    const Vector3f a0 = Vector3f(0.36f, 0.48f, -0.8f);
    const Vector3f a1 = Vector3f(-0.8f, 0.6f, 0.0f);
    const Vector3f a2 = a0.Cross(a1);
    const Vector3f center(3.0f, -1.0f, 0.5f);
    const Box3f    box(center, a0, a1, a2, kMax.x, kMax.y, kMax.z);
    auto toWorld = [&](const Vector3f& l) { return center + a0 * l.x + a1 * l.y + a2 * l.z; };

    Lcg rng;
    rng.state   = 777u;
    int checked = 0;
    for (int i = 0; i < 2000; ++i)
    {
        const float    r = rng.next(0.05f, 0.8f);
        const Vector3f l0(rng.next(-4.0f, 4.0f), rng.next(-4.0f, 4.0f), rng.next(-5.0f, 5.0f));
        const Vector3f l1(rng.next(-4.0f, 4.0f), rng.next(-4.0f, 4.0f), rng.next(-5.0f, 5.0f));
        float          minGap = 0.0f;
        const float    ref    = referenceToi(l0, l1 - l0, kMin, kMax, r, minGap);
        if (std::fabs(minGap) < 2.0e-3f)
            continue;
        const Vector3f   w0  = toWorld(l0);
        const SweptHit3D hit = SweptIntersects(Sphere3f(w0, r), toWorld(l1) - w0, box);
        ASSERT_EQ(hit.hit, ref >= 0.0f) << "case " << i;
        if (hit.hit)
        {
            EXPECT_NEAR(hit.t, ref, 2.0e-3f) << "case " << i;
            if (hit.t > 0.0f)
            {
                EXPECT_NEAR(hit.normal.Magnitude(), 1.0f, 1.0e-3f) << "case " << i;
            }
        }
        ++checked;
    }
    EXPECT_GT(checked, 1200);
}
