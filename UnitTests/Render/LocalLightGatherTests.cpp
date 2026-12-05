#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/MathHelper.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Math/Vector4f.h"
#include "Render/Camera3D.h"
#include "Render/Frustum3f.h"
#include "Render/LocalLightGather.h"
#include "Render/LocalShadowSystem.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>

using namespace Dark;
using namespace Dark::Math;

namespace
{
    float spotCosTheta(const Vector3f& lightPos, const Vector3f& worldPos, const Vector3f& spotDirTowardBase)
    {
        Vector3f toLight = lightPos - worldPos;
        const float d = toLight.Magnitude();
        if (d <= 1.0e-4f)
            return 1.0f;
        toLight *= 1.0f / d;
        return (-toLight).Dot(spotDirTowardBase);
    }

    void makeView(Camera3D& cam, Matrix4f& viewProj, Frustum3f& frustum)
    {
        cam.SetPosition(Vector3f(0.0f, 0.0f, 0.0f));
        cam.LookAt(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 1.0f), Vector3f(0.0f, 1.0f, 0.0f));
        cam.SetLens(DegreesToRadians(60.0f), 2560.0f / 1600.0f, 0.18f, 2000.0f);
        viewProj = cam.GetViewProj();
        frustum  = Frustum3f(cam.GetCullViewProj());
    }

    LocalLightCullInput makeInput(const Frustum3f& frustum, const Matrix4f& viewProj)
    {
        LocalLightCullInput in{};
        in.frustum    = &frustum;
        in.viewProj   = &viewProj;
        in.cameraPos  = Vector3f(0.0f, 0.0f, 0.0f);
        in.cameraLook = Vector3f(0.0f, 0.0f, 1.0f);
        in.nearZ      = 0.18f;
        in.maxOut     = kMaxLocalLights;
        in.maxRange   = 80.0f;
        in.viewportW  = 2560;
        in.viewportH  = 1600;
        return in;
    }

    Entity addLight(World& world, const Vector3f& pos, LocalLightType type, float intensity, float range, const Quaternion& rot = Quaternion::IDENTITY)
    {
        Entity e = world.createEntity();
        auto& xf = world.emplace<TransformComponent>(e);
        xf.position = pos;
        xf.rotation = rot;
        auto& light = world.emplace<LocalLightComponent>(e);
        light.type      = type;
        light.intensity = intensity;
        light.range     = range;
        light.enabled   = true;
        return e;
    }
} // namespace

TEST(LocalLightGather, MissingFrustumOrViewProjReturnsFalse)
{
    World world;
    LocalLightDrawLists out{};
    LocalLightCullInput in{};
    EXPECT_FALSE(gatherLocalLights(world, in, out));

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    in.frustum = &frustum;
    EXPECT_FALSE(gatherLocalLights(world, in, out));

    in.viewProj = &viewProj;
    in.frustum  = nullptr;
    EXPECT_FALSE(gatherLocalLights(world, in, out));
}

TEST(LocalLightGather, PointsUseFullscreenScissor)
{
    World world;
    addLight(world, Vector3f(0.0f, 0.0f, 0.0f), LocalLightType::Point, 600.0f, 8.0f);
    addLight(world, Vector3f(0.0f, 0.0f, 100.0f), LocalLightType::Point, 600.0f, 8.0f);
    addLight(world, Vector3f(0.0f, 0.0f, 10.0f), LocalLightType::Point, 600.0f, 9.9f);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    const LocalLightCullInput in = makeInput(frustum, viewProj);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    EXPECT_EQ(out.count, 3u);
    EXPECT_EQ(out.pointOutCount, 0u);
    EXPECT_EQ(out.spotOutCount, 0u);
    EXPECT_EQ(out.insideCount, 3u);
    EXPECT_EQ(out.pointOutCount + out.spotOutCount + out.insideCount, out.count);

    EXPECT_NEAR(out.lights[0].pos[2], 0.0f, 1.0e-3f);
    EXPECT_NEAR(out.lights[1].pos[2], 100.0f, 1.0e-3f);
    EXPECT_NEAR(out.lights[2].pos[2], 10.0f, 1.0e-3f);
    for (uint32_t i = 0; i < out.insideCount; ++i)
    {
        EXPECT_LT(out.insideScissor[i].left, out.insideScissor[i].right);
        EXPECT_LT(out.insideScissor[i].top, out.insideScissor[i].bottom);
    }
}

TEST(LocalLightGather, InsideAndOutsideAreDisjoint)
{
    World world;
    addLight(world, Vector3f(0.0f, 0.0f, 0.0f), LocalLightType::Point, 400.0f, 8.0f);
    addLight(world, Vector3f(2.0f, 0.0f, 40.0f), LocalLightType::Point, 500.0f, 8.0f);
    addLight(world, Vector3f(-2.0f, 0.0f, 40.0f), LocalLightType::Spot, 800.0f, 16.0f);
    addLight(world, Vector3f(0.0f, 0.0f, 0.2f), LocalLightType::Spot, 500.0f, 22.0f);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    const LocalLightCullInput in = makeInput(frustum, viewProj);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.pointOutCount + out.spotOutCount + out.insideCount, out.count);

    std::unordered_set<uint32_t> seen;
    auto keyOf = [](const GpuLocalLight& l) {
        return static_cast<uint32_t>(l.pos[0] * 1000.0f + 50.0f) ^ (static_cast<uint32_t>(l.pos[2] * 1000.0f) << 8);
    };
    for (uint32_t i = 0; i < out.count; ++i)
    {
        EXPECT_TRUE(seen.insert(keyOf(out.lights[i])).second) << "light packed twice at index " << i;
    }

    for (uint32_t i = 0; i < out.insideCount; ++i)
    {
        const uint32_t gpu = out.pointOutCount + out.spotOutCount + i;
        EXPECT_LT(gpu, out.count);
        EXPECT_LT(out.insideScissor[i].left, out.insideScissor[i].right);
        EXPECT_LT(out.insideScissor[i].top, out.insideScissor[i].bottom);
        (void)out.lights[gpu];
    }
}

TEST(LocalLightGather, WaterIndexUsesCompactedTopScores)
{
    World world;
    for (int i = 1; i <= 10; ++i)
    {
        addLight(world, Vector3f(static_cast<float>(i) * 0.1f, 0.0f, 50.0f), LocalLightType::Point, static_cast<float>(i) * 100.0f, 8.0f);
    }

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    const LocalLightCullInput in = makeInput(frustum, viewProj);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 10u);
    EXPECT_EQ(out.pointOutCount, 0u);
    EXPECT_EQ(out.insideCount, 10u);
    ASSERT_EQ(out.waterCount, kWaterLocalLightMax);

    std::unordered_set<uint32_t> waterSlots;
    float minWater = 1.0e9f;
    for (uint32_t i = 0; i < out.waterCount; ++i)
    {
        const uint32_t idx = out.waterIndex[i];
        EXPECT_LT(idx, out.count);
        EXPECT_TRUE(waterSlots.insert(idx).second);
        minWater = Min(minWater, out.lights[idx].color[0]);
    }
    EXPECT_GE(minWater, 300.0f - 1.0e-3f);

    uint32_t below = 0;
    for (uint32_t i = 0; i < out.count; ++i)
    {
        if (out.lights[i].color[0] < 300.0f - 1.0e-3f)
            ++below;
    }
    EXPECT_EQ(below, 2u);
}

TEST(LocalLightGather, SpotVolumeMapsUnitZToPosPlusDirRange)
{
    World world;
    const Vector3f pos(1.0f, 2.0f, 3.0f);
    const float    range = 10.0f;
    addLight(world, pos, LocalLightType::Spot, 800.0f, range, Quaternion::IDENTITY);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    const LocalLightCullInput in = makeInput(frustum, viewProj);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_GE(out.count, 1u);

    uint32_t spot = 0;
    for (uint32_t i = 0; i < out.count; ++i)
    {
        if (out.lights[i].type > 0.5f)
            spot = i;
    }
    EXPECT_NEAR(out.lights[spot].type, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.lights[spot].dir[2], 1.0f, 1.0e-4f);

    const Vector4f mapped = out.volumeWorld[spot] * Vector4f(0.0f, 0.0f, 1.0f, 1.0f);
    EXPECT_NEAR(mapped.x, pos.x, 1.0e-3f);
    EXPECT_NEAR(mapped.y, pos.y, 1.0e-3f);
    EXPECT_NEAR(mapped.z, pos.z + range, 1.0e-3f);

    const Vector3f lightPos(out.lights[spot].pos[0], out.lights[spot].pos[1], out.lights[spot].pos[2]);
    const Vector3f dir(out.lights[spot].dir[0], out.lights[spot].dir[1], out.lights[spot].dir[2]);
    const Vector3f onAxis = lightPos + dir * (range * 0.5f);
    EXPECT_NEAR(spotCosTheta(lightPos, onAxis, dir), 1.0f, 1.0e-4f);
}

TEST(LocalLightGather, DegenerateOuterTreatedAsPoint)
{
    World world;
    Entity e = addLight(world, Vector3f(0.0f, 0.0f, 40.0f), LocalLightType::Spot, 400.0f, 8.0f);
    world.get<LocalLightComponent>(e)->outerConeDeg = 0.0f;

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, makeInput(frustum, viewProj), out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_EQ(out.pointOutCount, 0u);
    EXPECT_EQ(out.spotOutCount, 0u);
    EXPECT_EQ(out.insideCount, 1u);
    EXPECT_NEAR(out.lights[0].type, 0.0f, 1.0e-5f);
    EXPECT_NEAR(out.lights[0].dir[0], 0.0f, 1.0e-5f);
    EXPECT_NEAR(out.lights[0].dir[1], 0.0f, 1.0e-5f);
    EXPECT_NEAR(out.lights[0].dir[2], 0.0f, 1.0e-5f);
}

TEST(LocalLightGather, OutsidePointUsesFullscreenScissor)
{
    World world;
    addLight(world, Vector3f(0.0f, 0.0f, 40.0f), LocalLightType::Point, 800.0f, 16.0f);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, makeInput(frustum, viewProj), out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_EQ(out.pointOutCount, 0u);
    EXPECT_EQ(out.spotOutCount, 0u);
    EXPECT_EQ(out.insideCount, 1u);
    EXPECT_LT(out.insideScissor[0].left, out.insideScissor[0].right);
    EXPECT_LT(out.insideScissor[0].top, out.insideScissor[0].bottom);
    EXPECT_NEAR(out.lights[0].type, 0.0f, 1.0e-5f);
}

TEST(LocalLightGather, OutsideSpotUsesFullscreenScissor)
{
    World world;
    addLight(world, Vector3f(0.0f, 0.0f, 40.0f), LocalLightType::Spot, 800.0f, 16.0f);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, makeInput(frustum, viewProj), out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_EQ(out.pointOutCount, 0u);
    EXPECT_EQ(out.spotOutCount, 0u);
    EXPECT_EQ(out.insideCount, 1u);
    EXPECT_LT(out.insideScissor[0].left, out.insideScissor[0].right);
    EXPECT_LT(out.insideScissor[0].top, out.insideScissor[0].bottom);
    EXPECT_NEAR(out.lights[0].type, 1.0f, 1.0e-5f);
}

TEST(LocalLightGather, MaxOutKeepsHighestScores)
{
    World world;
    for (int i = 1; i <= 6; ++i)
    {
        addLight(world, Vector3f(static_cast<float>(i) * 0.2f, 0.0f, 50.0f), LocalLightType::Point, static_cast<float>(i) * 100.0f, 8.0f);
    }

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.maxOut              = 4;

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 4u);

    std::unordered_set<int> kept;
    for (uint32_t i = 0; i < out.count; ++i)
        kept.insert(static_cast<int>(out.lights[i].color[0] + 0.5f));
    EXPECT_EQ(kept.size(), 4u);
    EXPECT_TRUE(kept.contains(300));
    EXPECT_TRUE(kept.contains(400));
    EXPECT_TRUE(kept.contains(500));
    EXPECT_TRUE(kept.contains(600));
    EXPECT_FALSE(kept.contains(100));
    EXPECT_FALSE(kept.contains(200));
}

TEST(LocalLightGather, WaterIndexRemapsAcrossInsideShuffle)
{
    World world;
    for (int i = 1; i <= 6; ++i)
        addLight(world, Vector3f(static_cast<float>(i) * 0.2f, 0.0f, 50.0f), LocalLightType::Point, static_cast<float>(i) * 100.0f, 8.0f);
    for (int i = 0; i < 4; ++i)
        addLight(world, Vector3f(static_cast<float>(i) * 0.15f, 0.0f, 0.0f), LocalLightType::Point, 1000.0f + static_cast<float>(i) * 100.0f, 8.0f);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, makeInput(frustum, viewProj), out));
    ASSERT_EQ(out.count, 10u);
    EXPECT_EQ(out.pointOutCount, 0u);
    EXPECT_EQ(out.insideCount, 10u);
    ASSERT_EQ(out.waterCount, kWaterLocalLightMax);

    const uint32_t insideBase = out.pointOutCount + out.spotOutCount;
    std::unordered_set<int> waterCd;
    uint32_t insideHits = 0;
    for (uint32_t i = 0; i < out.waterCount; ++i)
    {
        const uint32_t idx = out.waterIndex[i];
        EXPECT_LT(idx, out.count);
        const int cd = static_cast<int>(out.lights[idx].color[0] + 0.5f);
        EXPECT_TRUE(waterCd.insert(cd).second);
        if (cd >= 1000)
        {
            EXPECT_GE(idx, insideBase);
            ++insideHits;
        }
    }
    EXPECT_EQ(insideHits, 4u);
    EXPECT_TRUE(waterCd.contains(300));
    EXPECT_TRUE(waterCd.contains(400));
    EXPECT_TRUE(waterCd.contains(500));
    EXPECT_TRUE(waterCd.contains(600));
    EXPECT_TRUE(waterCd.contains(1000));
    EXPECT_TRUE(waterCd.contains(1100));
    EXPECT_TRUE(waterCd.contains(1200));
    EXPECT_TRUE(waterCd.contains(1300));
    EXPECT_FALSE(waterCd.contains(100));
    EXPECT_FALSE(waterCd.contains(200));
}

TEST(LocalLightGather, FailedScissorInsideStillInWaterIndex)
{
    World world;
    addLight(world, Vector3f(0.0f, 0.0f, 50.0f), LocalLightType::Point, 200.0f, 8.0f);
    addLight(world, Vector3f(0.0f, 0.0f, 0.0f), LocalLightType::Point, 900.0f, 8.0f);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.viewportW           = 0;
    in.viewportH           = 0;

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    EXPECT_EQ(out.pointOutCount, 0u);
    EXPECT_EQ(out.insideCount, 0u);
    ASSERT_EQ(out.count, 2u);
    ASSERT_EQ(out.waterCount, 2u);

    bool sawBrightInside = false;
    for (uint32_t i = 0; i < out.waterCount; ++i)
    {
        const uint32_t idx = out.waterIndex[i];
        EXPECT_LT(idx, out.count);
        if (out.lights[idx].color[0] > 800.0f)
        {
            sawBrightInside = true;
            EXPECT_GE(idx, out.pointOutCount + out.spotOutCount);
        }
    }
    EXPECT_TRUE(sawBrightInside);
}

TEST(LocalLightGather, SkipsDisabledAndMissingTransform)
{
    World world;
    Entity disabled = addLight(world, Vector3f(0.0f, 0.0f, 20.0f), LocalLightType::Point, 600.0f, 8.0f);
    world.get<LocalLightComponent>(disabled)->enabled = false;

    Entity noXf = world.createEntity();
    world.emplace<LocalLightComponent>(noXf);

    addLight(world, Vector3f(0.0f, 0.0f, 30.0f), LocalLightType::Point, 600.0f, 8.0f);

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, makeInput(frustum, viewProj), out));
    EXPECT_EQ(out.count, 1u);
    EXPECT_NEAR(out.lights[0].pos[2], 30.0f, 1.0e-3f);
}

TEST(LocalLightGather, LocalShadowPadEvenOddAndNull)
{
    World world;
    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    Entity spot = addLight(world, Vector3f(0.0f, 1.0f, 5.0f), LocalLightType::Spot, 100.0f, 8.0f);
    world.get<LocalLightComponent>(spot)->castShadow = true;

    LocalShadowSystem shadows;
    const auto srvs = shadows.cpuSrvs();
    shadows.update(world, cam, frustum, 0, true);
    EXPECT_EQ(shadows.recordFor(spot), 0);
    EXPECT_EQ(shadows.cpuSrvs().arraySrv.ptr, srvs.arraySrv.ptr);
    EXPECT_EQ(shadows.cpuSrvs().recordsSrv.ptr, srvs.recordsSrv.ptr);

    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.localShadows = &shadows;
    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_FLOAT_EQ(out.lights[0].pad, 0.0f);

    shadows.update(world, cam, frustum, 1, true);
    EXPECT_EQ(shadows.recordFor(spot), 4);
    EXPECT_EQ(shadows.cpuSrvs().arraySrv.ptr, srvs.arraySrv.ptr);
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    EXPECT_FLOAT_EQ(out.lights[0].pad, 4.0f);

    in.localShadows = nullptr;
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    EXPECT_FLOAT_EQ(out.lights[0].pad, -1.0f);
}

TEST(LocalLightGather, LocalShadowOverBudgetPad)
{
    World world;
    const float intensities[] = { 50.0f, 40.0f, 30.0f, 20.0f, 10.0f };
    for (float intensity : intensities)
    {
        Entity e = addLight(world, Vector3f(0.0f, 1.0f, 5.0f), LocalLightType::Spot, intensity, 8.0f);
        world.get<LocalLightComponent>(e)->castShadow = true;
    }

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);

    LocalShadowSystem shadows;
    shadows.update(world, cam, frustum, 2, true);
    EXPECT_EQ(shadows.faceCountThisFrame(), 4);

    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.localShadows = &shadows;
    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 5u);

    bool sawMiss = false;
    int kept = 0;
    for (uint32_t i = 0; i < out.count; ++i)
    {
        if (out.lights[i].color[0] == 10.0f)
        {
            EXPECT_FLOAT_EQ(out.lights[i].pad, -1.0f);
            sawMiss = true;
        }
        else if (out.lights[i].pad >= 0.0f)
            ++kept;
    }
    EXPECT_TRUE(sawMiss);
    EXPECT_EQ(kept, 4);
}

TEST(LocalLightGather, CreateNullDevicePadStaysMinusOne)
{
    World world;
    Entity spot = addLight(world, Vector3f(0.0f, 1.0f, 5.0f), LocalLightType::Spot, 80.0f, 8.0f);
    world.get<LocalLightComponent>(spot)->castShadow = true;

    LocalShadowSystem shadows;
    EXPECT_FALSE(shadows.create(nullptr));
    EXPECT_FALSE(shadows.isValid());

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    shadows.update(world, cam, frustum, 0, true);
    EXPECT_EQ(shadows.recordFor(spot), -1);
    EXPECT_EQ(shadows.faceCountThisFrame(), 0);

    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.localShadows = &shadows;
    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_FLOAT_EQ(out.lights[0].pad, -1.0f);
}

TEST(FogOccluders, BoxBetweenBlocksAndANearFaceDoesNot)
{
    const AABox3f wall = AABox3f::FromCenterExtents(Vector3f(0.0f, 1.0f, 2.0f), Vector3f(1.0f, 1.0f, 0.1f));
    EXPECT_TRUE(fogBoxBlocks(wall, Vector3f(0.0f, 1.0f, 0.0f), Vector3f(0.0f, 1.0f, 5.0f)));
    EXPECT_FALSE(fogBoxBlocks(wall, Vector3f(0.0f, 1.0f, 0.0f), Vector3f(0.0f, 1.0f, 1.0f)));
    EXPECT_FALSE(fogBoxBlocks(wall, Vector3f(0.0f, 1.0f, 0.0f), Vector3f(0.0f, 1.0f, 1.9f)));
    EXPECT_TRUE(fogBoxBlocks(wall, Vector3f(0.0f, 1.0f, 0.0f), Vector3f(0.0f, 1.0f, 2.2f)));
    const AABox3f skin = AABox3f::FromCenterExtents(Vector3f(0.0f, 1.0f, 0.01f), Vector3f(1.0f, 1.0f, 0.005f));
    EXPECT_FALSE(fogBoxBlocks(skin, Vector3f(0.0f, 1.0f, 0.0f), Vector3f(0.0f, 1.0f, 5.0f)));
}

TEST(LocalLightGather, UnshadowedSpotKeepsTheNearestForwardBoxes)
{
    World world;
    addLight(world, Vector3f(0.0f, 1.0f, 0.0f), LocalLightType::Spot, 100.0f, 30.0f);

    AABox3f boxes[10];
    boxes[0] = AABox3f::FromCenterExtents(Vector3f(0.0f, 1.0f, -4.0f), Vector3f(1.0f, 1.0f, 0.15f));
    for (int i = 1; i <= 9; ++i)
        boxes[i] = AABox3f::FromCenterExtents(Vector3f(0.0f, 1.0f, static_cast<float>(i) + 1.0f), Vector3f(1.0f, 1.0f, 0.15f));

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.fogBoxes            = boxes;
    in.fogBoxCount         = 10;
    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_FLOAT_EQ(out.lights[0].pad, -1.0f);
    EXPECT_FLOAT_EQ(out.lights[0].occluderCount, static_cast<float>(kMaxFogOccluders));
    EXPECT_NEAR(out.lights[0].occluders[0].bmin[2], 1.85f, 1.0e-3f);
    EXPECT_LT(out.lights[0].occluders[kMaxFogOccluders - 1].bmin[2], 9.0f);
}

TEST(LocalLightGather, ShadowedLightStillKeepsTheDoor)
{
    World world;
    Entity spot = addLight(world, Vector3f(0.0f, 1.0f, 0.0f), LocalLightType::Spot, 100.0f, 30.0f);
    world.get<LocalLightComponent>(spot)->castShadow = true;
    const AABox3f wall = AABox3f::FromCenterExtents(Vector3f(0.0f, 1.0f, 3.0f), Vector3f(1.0f, 1.0f, 0.15f));

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    LocalShadowSystem shadows;
    shadows.update(world, cam, frustum, 0, true);
    EXPECT_GE(shadows.recordFor(spot), 0);

    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.localShadows        = &shadows;
    in.fogBoxes            = &wall;
    in.fogBoxCount         = 1;
    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_GE(out.lights[0].pad, 0.0f);
    EXPECT_FLOAT_EQ(out.lights[0].occluderCount, 1.0f);
    EXPECT_NEAR(out.lights[0].occluders[0].bmin[2], 2.85f, 1.0e-3f);
}

TEST(LocalLightGather, SpotKeepsTheDoorAheadOfANearSideWall)
{
    World world;
    Entity spot = addLight(world, Vector3f(0.0f, 1.0f, 0.0f), LocalLightType::Spot, 100.0f, 30.0f);
    world.get<LocalLightComponent>(spot)->outerConeDeg = 22.0f;

    AABox3f boxes[2];
    boxes[0] = AABox3f::FromCenterExtents(Vector3f(2.0f, 1.0f, 1.0f), Vector3f(0.3f, 1.0f, 0.3f));
    boxes[1] = AABox3f::FromCenterExtents(Vector3f(0.0f, 1.0f, 4.0f), Vector3f(2.0f, 1.3f, 0.09f));

    Camera3D cam;
    Matrix4f viewProj;
    Frustum3f frustum;
    makeView(cam, viewProj, frustum);
    LocalLightCullInput in = makeInput(frustum, viewProj);
    in.fogBoxes            = boxes;
    in.fogBoxCount         = 2;
    LocalLightDrawLists out{};
    ASSERT_TRUE(gatherLocalLights(world, in, out));
    ASSERT_EQ(out.count, 1u);
    EXPECT_FLOAT_EQ(out.lights[0].occluderCount, 1.0f);
    EXPECT_NEAR(out.lights[0].occluders[0].bmin[2], 3.91f, 1.0e-3f);
}

namespace
{
    // Text after "<name> =" on the shader line that declares it, or empty.
    std::string shaderConstant(const std::string& source, const std::string& name)
    {
        const size_t at = source.find(" " + name + " =");
        if (at == std::string::npos)
            return {};
        const size_t start = source.find('=', at) + 1;
        const size_t end   = source.find(';', start);
        if (end == std::string::npos)
            return {};
        return source.substr(start, end - start);
    }
} // namespace

TEST(LocalLightGather, FogOccluderConstantsMatchTheShader)
{
    const std::filesystem::path hlsl = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "content" / "shaders" / "LocalLightVolume.hlsl";
    std::ifstream               in(hlsl);
    ASSERT_TRUE(in.good()) << hlsl.string();
    std::stringstream text;
    text << in.rdbuf();
    const std::string source = text.str();

    const std::string maxOccluders = shaderConstant(source, "kMaxFogOccluders");
    const std::string skin         = shaderConstant(source, "kFogOccluderSkin");
    ASSERT_FALSE(maxOccluders.empty()) << "LocalLightVolume.hlsl must declare kMaxFogOccluders";
    ASSERT_FALSE(skin.empty()) << "LocalLightVolume.hlsl must declare kFogOccluderSkin";
    EXPECT_EQ(std::atoi(maxOccluders.c_str()), kMaxFogOccluders);
    EXPECT_FLOAT_EQ(static_cast<float>(std::atof(skin.c_str())), kFogOccluderSkin);
}
