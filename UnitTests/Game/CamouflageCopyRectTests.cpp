#include <gtest/gtest.h>

#include <cmath>
#include <initializer_list>

#include "Animation/Pose.h"
#include "Assets/MeshData.h"
#include "Assets/Model.h"
#include "Game/CamouflageCopyRect.h"
#include "Math/AABox3f.h"
#include "Math/Matrix4f.h"
#include "Math/Vector3f.h"
#include "Math/Vector4f.h"

using Dark::AnimPose;
using Dark::CamouflageBodyBounds;
using Dark::CamouflageCopyKind;
using Dark::CamouflageCopyRect;
using Dark::MeshData;
using Dark::Model;
using Dark::camouflageBodyCopyRect;
using Dark::camouflageCopyRect;
using Dark::camouflagePosedBodyBounds;
using Dark::camouflageSamplePadPixels;
using Dark::camouflageSkinnedBounds;
using Dark::Math::AABox3f;
using Dark::Math::Matrix4f;
using Dark::Math::Vector3f;
using Dark::Math::Vector4f;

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

    uint32_t packJoints(uint32_t j0, uint32_t j1 = 0, uint32_t j2 = 0, uint32_t j3 = 0)
    {
        return (j0 & 255u) | ((j1 & 255u) << 8) | ((j2 & 255u) << 16) | ((j3 & 255u) << 24);
    }

    MeshData skinMesh(std::initializer_list<Vector3f> positions, std::initializer_list<uint32_t> packed, std::initializer_list<Vector4f> weights)
    {
        MeshData mesh;
        mesh.positions.assign(positions.begin(), positions.end());
        mesh.jointPacked.assign(packed.begin(), packed.end());
        mesh.weights.assign(weights.begin(), weights.end());
        return mesh;
    }

    void expectBoxNear(const AABox3f& box, const Vector3f& min, const Vector3f& max)
    {
        EXPECT_NEAR(box.Min.x, min.x, 1.0e-4f);
        EXPECT_NEAR(box.Min.y, min.y, 1.0e-4f);
        EXPECT_NEAR(box.Min.z, min.z, 1.0e-4f);
        EXPECT_NEAR(box.Max.x, max.x, 1.0e-4f);
        EXPECT_NEAR(box.Max.y, max.y, 1.0e-4f);
        EXPECT_NEAR(box.Max.z, max.z, 1.0e-4f);
    }

    AABox3f bindBoxForJoint(const MeshData& mesh, uint32_t joint)
    {
        AABox3f box = AABox3f::Empty();
        for (size_t i = 0; i < mesh.positions.size(); ++i)
        {
            const Vector4f weight = mesh.weights[i];
            const float    w[4]   = { weight.x, weight.y, weight.z, weight.w };
            const uint32_t packed = mesh.jointPacked[i];
            for (uint32_t k = 0; k < 4u; ++k)
            {
                if (!(w[k] > 0.0f))
                    continue;
                if (((packed >> (k * 8u)) & 255u) != joint)
                    continue;
                box.ExpandToInclude(mesh.positions[i]);
            }
        }
        return box;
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

TEST(CamouflageCopyRect, IdentityPaletteMatchesTheBindPoints)
{
    const MeshData mesh = skinMesh(
        { Vector3f(0.0f, 1.0f, 2.0f), Vector3f(3.0f, 0.0f, 2.0f), Vector3f(3.0f, 4.0f, -1.0f) },
        { packJoints(0), packJoints(0), packJoints(0) },
        { Vector4f(1.0f, 0.0f, 0.0f, 0.0f), Vector4f(1.0f, 0.0f, 0.0f, 0.0f), Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    AnimPose pose;
    pose.boneCount = 1;
    AABox3f box;
    ASSERT_TRUE(camouflageSkinnedBounds(mesh, &pose, Matrix4f(), box));
    expectBoxNear(box, Vector3f(0.0f, 0.0f, -1.0f), Vector3f(3.0f, 4.0f, 2.0f));
}

TEST(CamouflageCopyRect, ATranslatedJointMovesTheBox)
{
    const MeshData mesh = skinMesh(
        { Vector3f(1.0f, 2.0f, 3.0f), Vector3f(4.0f, 2.0f, 3.0f) },
        { packJoints(0), packJoints(0) },
        { Vector4f(1.0f, 0.0f, 0.0f, 0.0f), Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    AnimPose pose;
    pose.boneCount     = 1;
    pose.palette[0]    = Matrix4f::TranslationMatrix(4.0f, -2.0f, 7.0f);
    AABox3f box;
    ASSERT_TRUE(camouflageSkinnedBounds(mesh, &pose, Matrix4f(), box));
    expectBoxNear(box, Vector3f(5.0f, 0.0f, 10.0f), Vector3f(8.0f, 0.0f, 10.0f));

    // Same mesh again: the cache must keep bind boxes, not the posed result, and localToRoot follows the palette.
    pose.palette[0] = Matrix4f();
    const Matrix4f root = Matrix4f::TranslationMatrix(0.0f, 5.0f, 0.0f);
    ASSERT_TRUE(camouflageSkinnedBounds(mesh, &pose, root, box));
    expectBoxNear(box, Vector3f(1.0f, 7.0f, 3.0f), Vector3f(4.0f, 7.0f, 3.0f));
}

TEST(CamouflageCopyRect, LocalToRootIsAppliedAfterThePalette)
{
    const MeshData mesh = skinMesh({ Vector3f(1.0f, 0.0f, 0.0f) }, { packJoints(0) }, { Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    AnimPose       pose;
    pose.boneCount  = 1;
    pose.palette[0] = Matrix4f::RotationMatrixZ(1.57079637f);
    const Matrix4f root = Matrix4f::TranslationMatrix(10.0f, 0.0f, 0.0f);
    AABox3f        box;
    ASSERT_TRUE(camouflageSkinnedBounds(mesh, &pose, root, box));
    const Vector4f expected = root * (pose.palette[0] * Vector4f(Vector3f(1.0f, 0.0f, 0.0f), 1.0f));
    expectBoxNear(box, expected.xyz(), expected.xyz());
    EXPECT_NEAR(expected.x, 10.0f, 1.0e-4f);
    EXPECT_NEAR(expected.y, 1.0f, 1.0e-4f);
}

TEST(CamouflageCopyRect, ABlendedVertexStaysInsideTheJointBoxes)
{
    const Vector4f both(0.25f, 0.75f, 0.0f, 0.0f);
    const Vector4f only(1.0f, 0.0f, 0.0f, 0.0f);
    const MeshData mesh = skinMesh(
        { Vector3f(0.0f, 0.0f, 0.0f), Vector3f(2.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 4.0f, 0.0f), Vector3f(1.0f, 1.0f, 1.0f) },
        { packJoints(0), packJoints(0), packJoints(1), packJoints(1), packJoints(0, 1) },
        { only, only, only, only, both });
    AnimPose pose;
    pose.boneCount  = 2;
    pose.palette[0] = Matrix4f::TranslationMatrix(0.0f, 10.0f, 0.0f);
    pose.palette[1] = Matrix4f::TranslationMatrix(6.0f, 0.0f, 0.0f);
    const Matrix4f root;
    AABox3f        box;
    ASSERT_TRUE(camouflageSkinnedBounds(mesh, &pose, root, box));

    AABox3f expected = bindBoxForJoint(mesh, 0).Transformed(pose.palette[0] * root);
    expected.ExpandToInclude(bindBoxForJoint(mesh, 1).Transformed(pose.palette[1] * root));
    expectBoxNear(box, expected.Min, expected.Max);

    const Vector3f p(1.0f, 1.0f, 1.0f);
    const Vector4f blended = root * ((pose.palette[0] * Vector4f(p, 1.0f)) * 0.25f + (pose.palette[1] * Vector4f(p, 1.0f)) * 0.75f);
    EXPECT_TRUE(box.Contains(blended.xyz()));
}

TEST(CamouflageCopyRect, MissingPoseOrBadJointsReturnFalse)
{
    const MeshData points = skinMesh({ Vector3f(4.0f, 5.0f, 6.0f) }, { packJoints(0) }, { Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    AnimPose       pose;
    pose.boneCount = 1;
    AABox3f box    = AABox3f(Vector3f(1.0f, 1.0f, 1.0f), Vector3f(2.0f, 2.0f, 2.0f));
    EXPECT_FALSE(camouflageSkinnedBounds(points, nullptr, Matrix4f(), box));

    pose.boneCount = 0;
    EXPECT_FALSE(camouflageSkinnedBounds(points, &pose, Matrix4f(), box));

    MeshData emptyJoints = points;
    emptyJoints.jointPacked.clear();
    pose.boneCount = 1;
    EXPECT_FALSE(camouflageSkinnedBounds(emptyJoints, &pose, Matrix4f(), box));

    MeshData emptyWeights = points;
    emptyWeights.weights.clear();
    EXPECT_FALSE(camouflageSkinnedBounds(emptyWeights, &pose, Matrix4f(), box));

    MeshData noPositions;
    EXPECT_FALSE(camouflageSkinnedBounds(noPositions, &pose, Matrix4f(), box));

    const MeshData noWeight = skinMesh({ Vector3f(9.0f, 9.0f, 9.0f) }, { packJoints(0) }, { Vector4f(0.0f, 0.0f, 0.0f, 0.0f) });
    EXPECT_FALSE(camouflageSkinnedBounds(noWeight, &pose, Matrix4f(), box));

    // A zero weight does not name its joint, so an out-of-range unused influence is ignored.
    const MeshData unused = skinMesh({ Vector3f(6.0f, 7.0f, 8.0f) }, { packJoints(0, 200) }, { Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    ASSERT_TRUE(camouflageSkinnedBounds(unused, &pose, Matrix4f(), box));
    expectBoxNear(box, Vector3f(6.0f, 7.0f, 8.0f), Vector3f(6.0f, 7.0f, 8.0f));

    const MeshData over = skinMesh({ Vector3f(4.0f, 5.0f, 6.0f) }, { packJoints(2) }, { Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    pose.boneCount = 2;
    EXPECT_FALSE(camouflageSkinnedBounds(over, &pose, Matrix4f(), box));
    pose.boneCount = 3;
    ASSERT_TRUE(camouflageSkinnedBounds(over, &pose, Matrix4f(), box));
    expectBoxNear(box, Vector3f(4.0f, 5.0f, 6.0f), Vector3f(4.0f, 5.0f, 6.0f));

    const MeshData pastPalette = skinMesh({ Vector3f(8.0f, 8.0f, 8.0f) }, { packJoints(AnimPose::kMaxBones) }, { Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    pose.boneCount = AnimPose::kMaxBones;
    EXPECT_FALSE(camouflageSkinnedBounds(pastPalette, &pose, Matrix4f(), box));
    pose.boneCount = 255;
    EXPECT_FALSE(camouflageSkinnedBounds(pastPalette, &pose, Matrix4f(), box));
}

TEST(CamouflageCopyRect, TwoMeshesDoNotShareACachedBox)
{
    const MeshData a = skinMesh(
        { Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 2.0f, 0.0f) },
        { packJoints(0), packJoints(0) },
        { Vector4f(1.0f, 0.0f, 0.0f, 0.0f), Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    const MeshData b = skinMesh(
        { Vector3f(10.0f, 10.0f, 10.0f), Vector3f(12.0f, 14.0f, 11.0f) },
        { packJoints(0), packJoints(0) },
        { Vector4f(1.0f, 0.0f, 0.0f, 0.0f), Vector4f(1.0f, 0.0f, 0.0f, 0.0f) });
    AnimPose pose;
    pose.boneCount = 1;
    AABox3f box;
    ASSERT_TRUE(camouflageSkinnedBounds(a, &pose, Matrix4f(), box));
    expectBoxNear(box, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 2.0f, 0.0f));
    ASSERT_TRUE(camouflageSkinnedBounds(b, &pose, Matrix4f(), box));
    expectBoxNear(box, Vector3f(10.0f, 10.0f, 10.0f), Vector3f(12.0f, 14.0f, 11.0f));
    ASSERT_TRUE(camouflageSkinnedBounds(a, &pose, Matrix4f(), box));
    expectBoxNear(box, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 2.0f, 0.0f));
}

TEST(CamouflageCopyRect, AMixedModelUnionsRigidAndPosedParts)
{
    Model::Part rigid;
    rigid.name             = "Rigid";
    rigid.skinned          = false;
    rigid.mesh.positions   = { Vector3f(0.0f, -2.0f, 0.0f) };
    rigid.mesh.jointPacked = { packJoints(0) };
    rigid.mesh.weights     = { Vector4f(1.0f, 0.0f, 0.0f, 0.0f) };
    rigid.mesh.indices     = { 0 };

    Model::Part unbound;
    unbound.name           = "Unbound";
    unbound.skinned        = true;
    unbound.localToRoot    = Matrix4f::TranslationMatrix(0.0f, 0.0f, 1.0f);
    unbound.mesh.positions = { Vector3f(0.0f, 0.0f, 2.0f) };
    unbound.mesh.indices   = { 0 };

    Model::Part glass;
    glass.name           = "Glass";
    glass.translucent    = true;
    glass.mesh.positions = { Vector3f(0.0f, 0.0f, -4.0f) };
    glass.mesh.indices   = { 0 };

    Model::Part skinned;
    skinned.name             = "Skinned";
    skinned.skinned          = true;
    skinned.mesh.positions   = { Vector3f(1.0f, 0.0f, 0.0f) };
    skinned.mesh.jointPacked = { packJoints(0) };
    skinned.mesh.weights     = { Vector4f(1.0f, 0.0f, 0.0f, 0.0f) };
    skinned.mesh.indices     = { 0 };

    Model model;
    ASSERT_TRUE(model.createFromParts({ rigid, unbound, glass, skinned }));
    AnimPose pose;
    pose.boneCount = 1;
    AABox3f box;
    ASSERT_TRUE(camouflagePosedBodyBounds(model, &pose, box));
    expectBoxNear(box, Vector3f(0.0f, -2.0f, -4.0f), Vector3f(1.0f, 0.0f, 3.0f));

    pose.palette[0] = Matrix4f::TranslationMatrix(0.0f, 5.0f, 0.0f);
    ASSERT_TRUE(camouflagePosedBodyBounds(model, &pose, box));
    expectBoxNear(box, Vector3f(0.0f, -2.0f, -4.0f), Vector3f(1.0f, 5.0f, 3.0f));
    EXPECT_FALSE(camouflagePosedBodyBounds(model, nullptr, box));

    skinned.mesh.jointPacked = { packJoints(4) };
    Model bad;
    ASSERT_TRUE(bad.createFromParts({ rigid, skinned }));
    EXPECT_FALSE(camouflagePosedBodyBounds(bad, &pose, box));
}

