#include <gtest/gtest.h>

#include <cmath>

#include "Game/CamouflageCopyRect.h"
#include "Math/AABox3f.h"
#include "Math/Matrix4f.h"
#include "Math/Vector3f.h"

using Dark::CamouflageBodyBounds;
using Dark::CamouflageCopyKind;
using Dark::CamouflageCopyRect;
using Dark::camouflageBodyCopyRect;
using Dark::camouflageCopyRect;
using Dark::camouflageSamplePadPixels;
using Dark::Math::AABox3f;
using Dark::Math::Matrix4f;
using Dark::Math::Vector3f;

namespace
{

    Matrix4f viewProjLookingDownZ()
    {
        const Matrix4f view = Matrix4f::LookAtLHMatrix(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 1.0f), Vector3f(0.0f, 1.0f, 0.0f));
        const Matrix4f proj = Matrix4f::PerspectiveFovLHMatrix(1.0f, 1.0f, 1.0f, 100.0f);
        return view * proj;
    }

    CamouflageBodyBounds boxBody(const Vector3f& min, const Vector3f& max, const Matrix4f& world = Matrix4f())
    {
        return { AABox3f(min, max), world };
    }

    CamouflageCopyRect rectOf(const CamouflageBodyBounds* bodies, uint32_t count, const Matrix4f& viewProj, uint32_t w = 1000, uint32_t h = 1000)
    {
        return camouflageCopyRect(bodies, count, viewProj, w, h);
    }

} // namespace

TEST(CamouflageCopyRect, ShaderConstantsMatchThePipelineAndTheHlsl)
{
    EXPECT_EQ(Dark::kCamouflageDistort, 0.028f);
    EXPECT_EQ(Dark::kCamouflageWobble, 0.0035f);
    EXPECT_EQ(Dark::kCamouflageDistortScale, 1.2f);
    EXPECT_EQ(Dark::kCamouflageRefractMaxScale, 1.12f);
}

TEST(CamouflageCopyRect, SamplePadIsTheShadersMaxOffsetPlusOneTexel)
{
    const float uv = (0.028f * 1.2f + 0.0035f) * 1.12f;
    EXPECT_EQ(camouflageSamplePadPixels(1000), static_cast<uint32_t>(ceilf(uv * 1000.0f)) + 1u);
    EXPECT_EQ(camouflageSamplePadPixels(1920), static_cast<uint32_t>(ceilf(uv * 1920.0f)) + 1u);
    EXPECT_EQ(camouflageSamplePadPixels(1080), static_cast<uint32_t>(ceilf(uv * 1080.0f)) + 1u);
    EXPECT_EQ(camouflageSamplePadPixels(0), 1u);
}

TEST(CamouflageCopyRect, PadIsAppliedOnEverySideOfAProjectedBox)
{
    // Identity view-projection: world xy in [-1, 1] maps onto the viewport.
    const CamouflageBodyBounds body = boxBody(Vector3f(-0.25f, -0.25f, 0.0f), Vector3f(0.25f, 0.25f, 0.0f));
    const CamouflageCopyRect   r    = rectOf(&body, 1, Matrix4f(), 1000, 1000);
    ASSERT_EQ(r.kind, CamouflageCopyKind::Region);
    const uint32_t pad = camouflageSamplePadPixels(1000);
    EXPECT_EQ(r.x, 375u - pad);
    EXPECT_EQ(r.y, 375u - pad);
    EXPECT_EQ(r.width, 250u + 2u * pad);
    EXPECT_EQ(r.height, 250u + 2u * pad);
}

TEST(CamouflageCopyRect, UnionCoversEveryBody)
{
    const CamouflageBodyBounds bodies[] = {
        boxBody(Vector3f(-0.50f, -0.10f, 0.0f), Vector3f(-0.30f, 0.10f, 0.0f)),
        boxBody(Vector3f(0.30f, -0.10f, 0.0f), Vector3f(0.50f, 0.10f, 0.0f)),
    };
    const CamouflageCopyRect left  = rectOf(&bodies[0], 1, Matrix4f(), 1000, 1000);
    const CamouflageCopyRect right = rectOf(&bodies[1], 1, Matrix4f(), 1000, 1000);
    const CamouflageCopyRect both  = rectOf(bodies, 2, Matrix4f(), 1000, 1000);
    ASSERT_EQ(left.kind, CamouflageCopyKind::Region);
    ASSERT_EQ(right.kind, CamouflageCopyKind::Region);
    ASSERT_EQ(both.kind, CamouflageCopyKind::Region);
    EXPECT_EQ(both.x, left.x);
    EXPECT_EQ(both.y, left.y < right.y ? left.y : right.y);
    EXPECT_EQ(both.x + both.width, right.x + right.width);
    EXPECT_GT(both.width, left.width);
    EXPECT_GT(both.width, right.width);
}

TEST(CamouflageCopyRect, ClampKeepsTheRectInsideTheViewport)
{
    // The box covers the whole NDC square, then pad would step outside the viewport.
    const CamouflageBodyBounds body = boxBody(Vector3f(-1.0f, -1.0f, 0.0f), Vector3f(1.0f, 1.0f, 0.0f));
    const CamouflageCopyRect   r    = rectOf(&body, 1, Matrix4f(), 1000, 1000);
    ASSERT_EQ(r.kind, CamouflageCopyKind::Region);
    EXPECT_EQ(r.x, 0u);
    EXPECT_EQ(r.y, 0u);
    EXPECT_EQ(r.width, 1000u);
    EXPECT_EQ(r.height, 1000u);
}

TEST(CamouflageCopyRect, OffscreenBodyIsEmpty)
{
    const CamouflageBodyBounds body = boxBody(Vector3f(2.0f, -0.10f, 0.0f), Vector3f(3.0f, 0.10f, 0.0f));
    const CamouflageCopyRect   r    = rectOf(&body, 1, Matrix4f(), 1000, 1000);
    EXPECT_EQ(r.kind, CamouflageCopyKind::Empty);
    EXPECT_EQ(r.width, 0u);
    EXPECT_EQ(r.height, 0u);
}

TEST(CamouflageCopyRect, NoBodiesIsEmpty)
{
    const CamouflageCopyRect r = camouflageCopyRect(nullptr, 0, Matrix4f(), 1000, 1000);
    EXPECT_EQ(r.kind, CamouflageCopyKind::Empty);
}

TEST(CamouflageCopyRect, BehindTheCameraFallsBackToAFullCopy)
{
    const CamouflageBodyBounds body = boxBody(Vector3f(-0.5f, -0.5f, -6.0f), Vector3f(0.5f, 0.5f, -4.0f));
    const CamouflageCopyRect   r    = rectOf(&body, 1, viewProjLookingDownZ());
    EXPECT_EQ(r.kind, CamouflageCopyKind::Full);
}

TEST(CamouflageCopyRect, CrossingTheNearPlaneFallsBackToAFullCopy)
{
    // Eye at the origin, near = 1. The box has corners behind the camera and in front of the near plane.
    const CamouflageBodyBounds body = boxBody(Vector3f(-0.5f, -0.5f, -0.5f), Vector3f(0.5f, 0.5f, 4.0f));
    const CamouflageCopyRect   r    = rectOf(&body, 1, viewProjLookingDownZ());
    EXPECT_EQ(r.kind, CamouflageCopyKind::Full);
}

TEST(CamouflageCopyRect, ABodyInFrontOfTheNearPlaneIsAPaddedRegion)
{
    const CamouflageBodyBounds body = boxBody(Vector3f(-0.5f, -0.5f, 4.0f), Vector3f(0.5f, 0.5f, 5.0f));
    const CamouflageCopyRect   r    = rectOf(&body, 1, viewProjLookingDownZ());
    ASSERT_EQ(r.kind, CamouflageCopyKind::Region);
    EXPECT_GT(r.width, 0u);
    EXPECT_GT(r.height, 0u);
    EXPECT_LE(r.x + r.width, 1000u);
    EXPECT_LE(r.y + r.height, 1000u);
}

TEST(CamouflageCopyRect, OneBodyCrossingTheNearPlaneMakesTheUnionFull)
{
    const CamouflageBodyBounds bodies[] = {
        boxBody(Vector3f(-0.5f, -0.5f, 4.0f), Vector3f(0.5f, 0.5f, 5.0f)),
        boxBody(Vector3f(-0.5f, -0.5f, -0.5f), Vector3f(0.5f, 0.5f, 4.0f)),
    };
    const CamouflageCopyRect r = rectOf(bodies, 2, viewProjLookingDownZ());
    EXPECT_EQ(r.kind, CamouflageCopyKind::Full);
}

TEST(CamouflageCopyRect, InvalidBoundsOrAZeroViewportFallBackToAFullCopy)
{
    const CamouflageBodyBounds bad = boxBody(Vector3f(1.0f, 1.0f, 1.0f), Vector3f(-1.0f, -1.0f, -1.0f));
    EXPECT_EQ(rectOf(&bad, 1, Matrix4f()).kind, CamouflageCopyKind::Full);
    const CamouflageBodyBounds ok = boxBody(Vector3f(-0.1f, -0.1f, 0.0f), Vector3f(0.1f, 0.1f, 0.0f));
    EXPECT_EQ(camouflageCopyRect(&ok, 1, Matrix4f(), 0, 1000).kind, CamouflageCopyKind::Full);
    EXPECT_EQ(camouflageCopyRect(&ok, 1, Matrix4f(), 1000, 0).kind, CamouflageCopyKind::Full);
}

TEST(CamouflageCopyRect, ADefaultViewProjIsNotTheCameraProjection)
{
    // Sandbox's viewProj is identity until the G-buffer execute writes the camera. Identity
    // treats world XY as NDC, so a body outside the unit cube is Empty or the wrong region.
    const CamouflageBodyBounds body = boxBody(Vector3f(-0.5f, -0.5f, 4.0f), Vector3f(0.5f, 0.5f, 5.0f));
    Matrix4f                   viewProj;
    const CamouflageCopyRect   tooEarly = rectOf(&body, 1, viewProj);
    viewProj                              = viewProjLookingDownZ();
    const CamouflageCopyRect atExecute    = rectOf(&body, 1, viewProj);
    ASSERT_EQ(atExecute.kind, CamouflageCopyKind::Region);
    EXPECT_TRUE(tooEarly.kind != atExecute.kind || tooEarly.x != atExecute.x || tooEarly.y != atExecute.y || tooEarly.width != atExecute.width || tooEarly.height != atExecute.height);
}

TEST(CamouflageCopyRect, ASkinnedBodyFallsBackToAFullCopy)
{
    // The bind AABB (inflated 1.25x on load) can still miss a pose. Until posed bounds are
    // available, a skinned body copies the whole target. A rigid body with the same box does not.
    const CamouflageBodyBounds body = boxBody(Vector3f(-0.5f, -0.5f, 4.0f), Vector3f(0.5f, 0.5f, 5.0f));
    const Matrix4f             vp   = viewProjLookingDownZ();
    const CamouflageCopyRect   bind = camouflageCopyRect(&body, 1, vp, 1000, 1000);
    ASSERT_EQ(bind.kind, CamouflageCopyKind::Region);
    const CamouflageCopyRect skinned = camouflageBodyCopyRect(&body, 1, true, vp, 1000, 1000);
    EXPECT_EQ(skinned.kind, CamouflageCopyKind::Full);
    const CamouflageCopyRect rigid = camouflageBodyCopyRect(&body, 1, false, vp, 1000, 1000);
    EXPECT_EQ(rigid.kind, bind.kind);
    EXPECT_EQ(rigid.x, bind.x);
    EXPECT_EQ(rigid.y, bind.y);
    EXPECT_EQ(rigid.width, bind.width);
    EXPECT_EQ(rigid.height, bind.height);
}

