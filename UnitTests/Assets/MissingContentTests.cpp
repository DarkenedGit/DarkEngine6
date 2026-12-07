#include <gtest/gtest.h>

#include "Assets/GltfLoader.h"
#include "Assets/MissingContent.h"

#include <cmath>

using namespace Dark;

TEST(MissingContent, ReportsEachKindAndPathOnce)
{
    resetMissingContentLog();
    EXPECT_TRUE(reportMissingContent(MissingContentKind::Model, "models/AnimatedAnimals/Fox.gltf"));
    EXPECT_FALSE(reportMissingContent(MissingContentKind::Model, "models/AnimatedAnimals/Fox.gltf"));
    EXPECT_TRUE(reportMissingContent(MissingContentKind::Texture, "models/AnimatedAnimals/Fox.gltf"));
    EXPECT_TRUE(reportMissingContent(MissingContentKind::Audio, "audio/wolf/effort/wolf_effort_growl_01.wav"));
    EXPECT_EQ(missingContentCount(), 3u);
    resetMissingContentLog();
    EXPECT_EQ(missingContentCount(), 0u);
    EXPECT_TRUE(reportMissingContent(MissingContentKind::Model, "models/AnimatedAnimals/Fox.gltf"));
    resetMissingContentLog();
}

TEST(MissingContent, TextureIsAMagentaAndBlackChecker)
{
    const std::vector<uint8_t> rgba = makeMissingTexturePixels();
    ASSERT_EQ(rgba.size(), static_cast<size_t>(kMissingTextureSize) * kMissingTextureSize * 4);
    const auto px = [&](uint32_t x, uint32_t y) { return &rgba[(static_cast<size_t>(y) * kMissingTextureSize + x) * 4]; };
    // Top-left cell magenta, its neighbours black, diagonal magenta again.
    EXPECT_EQ(px(0, 0)[0], 255);
    EXPECT_EQ(px(0, 0)[1], 0);
    EXPECT_EQ(px(0, 0)[2], 255);
    EXPECT_EQ(px(kMissingTextureCell, 0)[0], 0);
    EXPECT_EQ(px(0, kMissingTextureCell)[2], 0);
    EXPECT_EQ(px(kMissingTextureCell, kMissingTextureCell)[0], 255);
    EXPECT_EQ(px(kMissingTextureCell - 1, kMissingTextureCell - 1)[2], 255);
    for (size_t i = 3; i < rgba.size(); i += 4)
        ASSERT_EQ(rgba[i], 255);
}

TEST(MissingContent, ModelIsAClosedUnitCubeFacingOutward)
{
    GltfCpuModel cpu;
    makeMissingModelCpu(cpu);
    ASSERT_EQ(cpu.primitives.size(), 1u);
    EXPECT_TRUE(cpu.skeleton.joints.empty());
    EXPECT_TRUE(cpu.clips.empty());
    const GltfCpuPrimitive& prim = cpu.primitives[0];
    EXPECT_FLOAT_EQ(prim.baseColor[0], 1.0f);
    EXPECT_FLOAT_EQ(prim.baseColor[1], 0.0f);
    EXPECT_FLOAT_EQ(prim.baseColor[2], 1.0f);
    // Foliage instances this cube when a species file is missing: one opaque, unskinned part.
    EXPECT_FALSE(prim.skinned);
    EXPECT_FALSE(prim.translucent);

    const MeshData& m = prim.mesh;
    ASSERT_EQ(m.positions.size(), 24u);
    ASSERT_EQ(m.normals.size(), 24u);
    ASSERT_EQ(m.uvs.size(), 24u);
    ASSERT_EQ(m.indices.size(), 36u);
    for (const Math::Vector3f& p : m.positions)
    {
        EXPECT_FLOAT_EQ(std::fabs(p.x), 0.5f);
        EXPECT_FLOAT_EQ(std::fabs(p.y), 0.5f);
        EXPECT_FLOAT_EQ(std::fabs(p.z), 0.5f);
    }
    for (const Math::Vector2f& uv : m.uvs)
    {
        EXPECT_TRUE(uv.x == 0.0f || uv.x == 1.0f);
        EXPECT_TRUE(uv.y == 0.0f || uv.y == 1.0f);
    }
    for (size_t t = 0; t < m.indices.size(); t += 3)
    {
        const Math::Vector3f& a = m.positions[m.indices[t]];
        const Math::Vector3f& b = m.positions[m.indices[t + 1]];
        const Math::Vector3f& c = m.positions[m.indices[t + 2]];
        const Math::Vector3f& n = m.normals[m.indices[t]];
        const float e1x = b.x - a.x, e1y = b.y - a.y, e1z = b.z - a.z;
        const float e2x = c.x - a.x, e2y = c.y - a.y, e2z = c.z - a.z;
        const float cx = e1y * e2z - e1z * e2y;
        const float cy = e1z * e2x - e1x * e2z;
        const float cz = e1x * e2y - e1y * e2x;
        // Engine fronts: the cross product opposes the outward normal (MeshGen::addBoxFace).
        EXPECT_LT(cx * n.x + cy * n.y + cz * n.z, 0.0f) << "triangle " << t / 3;
        // The stored face normal still points away from the centre.
        EXPECT_GT(a.x * n.x + a.y * n.y + a.z * n.z, 0.0f);
    }
}
