#include <gtest/gtest.h>

#include "Assets/GltfLoader.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Terrain/FoliagePrototypes.h"

#include <filesystem>
#include <string>
#include <vector>

using namespace Dark;

namespace
{

    std::filesystem::path findContentFile(const char* relativeUnderContent)
    {
        for (const auto& root : contentRootCandidates())
        {
            std::error_code ec;
            const auto      p = root / relativeUnderContent;
            if (std::filesystem::exists(p, ec) && !ec)
                return p;
        }
        return {};
    }

    std::vector<Model::Part> partsFromFile(const char* relativeUnderContent)
    {
        const std::filesystem::path path = findContentFile(relativeUnderContent);
        EXPECT_FALSE(path.empty()) << relativeUnderContent;
        std::vector<Model::Part> parts;
        if (path.empty())
            return parts;

        GltfCpuModel cpu;
        EXPECT_TRUE(parseGltfFile(path, cpu)) << path.string();
        parts.reserve(cpu.primitives.size());
        for (const GltfCpuPrimitive& prim : cpu.primitives)
        {
            Model::Part part;
            part.mesh        = prim.mesh;
            part.localToRoot = prim.localToRoot;
            part.name        = prim.meshName;
            part.skinned     = prim.skinned;
            part.translucent = prim.translucent;
            parts.push_back(std::move(part));
        }
        return parts;
    }

    void measure(const std::vector<Model::Part>& parts, float& minY, float& maxY, float& spanX, float& spanZ)
    {
        bool any = false;
        float minX = 0.0f;
        float maxX = 0.0f;
        float minZ = 0.0f;
        float maxZ = 0.0f;
        minY = 0.0f;
        maxY = 0.0f;
        for (const Model::Part& part : parts)
        {
            for (const Math::Vector3f& p : part.mesh.positions)
            {
                const Math::Vector4f wp = part.localToRoot * Math::Vector4f(p.x, p.y, p.z, 1.0f);
                if (!any)
                {
                    minX = maxX = wp.x;
                    minY = maxY = wp.y;
                    minZ = maxZ = wp.z;
                    any = true;
                    continue;
                }
                if (wp.x < minX) minX = wp.x;
                if (wp.x > maxX) maxX = wp.x;
                if (wp.y < minY) minY = wp.y;
                if (wp.y > maxY) maxY = wp.y;
                if (wp.z < minZ) minZ = wp.z;
                if (wp.z > maxZ) maxZ = wp.z;
            }
        }
        spanX = maxX - minX;
        spanZ = maxZ - minZ;
    }

    Model::Part boxPart(const char* name, float x, float y0, float y1, float z)
    {
        Model::Part part;
        part.name = name;
        part.mesh.positions.push_back(Math::Vector3f(0.0f, y0, 0.0f));
        part.mesh.positions.push_back(Math::Vector3f(0.05f, y1, 0.0f));
        part.mesh.positions.push_back(Math::Vector3f(0.0f, y1, 0.05f));
        part.mesh.indices = { 0, 1, 2 };
        part.localToRoot  = Math::Matrix4f::TranslationMatrix(x, 0.0f, z);
        return part;
    }

    void expectGrounded(const std::vector<Model::Part>& kept, const char* label)
    {
        for (const Model::Part& part : kept)
        {
            const Math::Vector4f row = part.localToRoot.GetRow(3);
            EXPECT_NEAR(row.x, 0.0f, 1.0e-3f) << label << " " << part.name;
            EXPECT_NEAR(row.z, 0.0f, 1.0e-3f) << label << " " << part.name;
            EXPECT_EQ(part.name.find("LOD1"), std::string::npos) << part.name;
            EXPECT_EQ(part.name.find("LOD2"), std::string::npos) << part.name;
            EXPECT_EQ(part.name.find("LOD3"), std::string::npos) << part.name;
        }
        float minY = 0.0f;
        float maxY = 0.0f;
        float spanX = 0.0f;
        float spanZ = 0.0f;
        measure(kept, minY, maxY, spanX, spanZ);
        DE_LOG_INFO("FoliageShowcase {}: parts {} height {:.2f} span {:.2f} x {:.2f}", label, kept.size(), maxY - minY, spanX, spanZ);
        EXPECT_NEAR(minY, 0.0f, 0.02f) << label;
        EXPECT_GT(maxY, minY) << label;
    }

} // namespace

TEST(FoliageShowcase, BirchKeepsOneLod0Tree)
{
    std::vector<Model::Part> parts;
    if (findContentFile("models/BirchTree/scene.gltf").empty())
    {
        parts.push_back(boxPart("trunk", 0.0f, 0.0f, 5.0f, 0.0f));
        parts.push_back(boxPart("crown", 0.0f, 0.0f, 5.0f, 0.0f));
        parts.push_back(boxPart("LOD1_leaf", 0.0f, 0.0f, 5.0f, 0.0f));
        parts.push_back(boxPart("far", 2.0f, 0.0f, 1.0f, 0.0f));
    }
    else
        parts = partsFromFile("models/BirchTree/scene.gltf");
    ASSERT_GT(parts.size(), 2u);
    std::vector<Model::Part> kept;
    ASSERT_TRUE(makeFoliageShowcaseParts(parts, kept));
    EXPECT_EQ(kept.size(), 2u);
    expectGrounded(kept, "birch");
    float minY = 0.0f;
    float maxY = 0.0f;
    float spanX = 0.0f;
    float spanZ = 0.0f;
    measure(kept, minY, maxY, spanX, spanZ);
    EXPECT_GT(maxY, 4.0f);
    EXPECT_LT(maxY, 40.0f);
}

TEST(FoliageShowcase, DandelionKeepsOriginPlant)
{
    std::vector<Model::Part> parts;
    if (findContentFile("models/Dandelion/dandelion_01_2k.gltf").empty())
    {
        parts.push_back(boxPart("flower", 0.0f, 0.0f, 0.3f, 0.0f));
        parts.push_back(boxPart("far", 2.0f, 0.0f, 0.3f, 0.0f));
    }
    else
        parts = partsFromFile("models/Dandelion/dandelion_01_2k.gltf");
    ASSERT_GT(parts.size(), 1u);
    std::vector<Model::Part> kept;
    ASSERT_TRUE(makeFoliageShowcaseParts(parts, kept));
    EXPECT_EQ(kept.size(), 1u);
    expectGrounded(kept, "dandelion");
    float minY = 0.0f;
    float maxY = 0.0f;
    float spanX = 0.0f;
    float spanZ = 0.0f;
    measure(kept, minY, maxY, spanX, spanZ);
    EXPECT_GT(maxY, 0.05f);
    EXPECT_LT(maxY, 1.0f);
}

TEST(FoliageShowcase, RockKeepsOneBoulder)
{
    std::vector<Model::Part> parts;
    if (findContentFile("models/RockMoss/rock_moss_set_01_2k.gltf").empty())
    {
        parts.push_back(boxPart("boulder", 0.0f, 0.0f, 1.0f, 0.0f));
        parts.push_back(boxPart("far", 2.0f, 0.0f, 1.0f, 0.0f));
    }
    else
        parts = partsFromFile("models/RockMoss/rock_moss_set_01_2k.gltf");
    ASSERT_GT(parts.size(), 1u);
    std::vector<Model::Part> kept;
    ASSERT_TRUE(makeFoliageShowcaseParts(parts, kept));
    EXPECT_EQ(kept.size(), 1u);
    expectGrounded(kept, "rock");
    float minY = 0.0f;
    float maxY = 0.0f;
    float spanX = 0.0f;
    float spanZ = 0.0f;
    measure(kept, minY, maxY, spanX, spanZ);
    EXPECT_GT(maxY, 0.2f);
    EXPECT_LT(spanX, 8.0f);
    EXPECT_LT(spanZ, 8.0f);
}

TEST(FoliageShowcase, ShowcaseExtractsMultipleClusters)
{
    auto plant = [](const char* name, float x, float y, float z) {
        Model::Part part;
        part.name = name;
        part.mesh.positions.push_back(Math::Vector3f(0.0f, 0.0f, 0.0f));
        part.mesh.positions.push_back(Math::Vector3f(0.1f, 0.4f, 0.0f));
        part.mesh.positions.push_back(Math::Vector3f(0.0f, 0.4f, 0.1f));
        part.mesh.indices = { 0, 1, 2 };
        part.localToRoot = Math::Matrix4f::TranslationMatrix(x, y, z);
        return part;
    };

    std::vector<Model::Part> parts;
    parts.push_back(plant("near_a", 0.0f, 1.0f, 0.0f));
    parts.push_back(plant("near_b", 0.05f, 1.2f, 0.0f));
    parts.push_back(plant("LOD1_dropped", 0.0f, 1.0f, 0.0f));
    parts.push_back(plant("far", 2.0f, 0.5f, 0.0f));

    std::vector<std::vector<Model::Part>> clusters;
    ASSERT_TRUE(makeFoliageShowcaseClusters(parts, clusters));
    ASSERT_EQ(clusters.size(), 2u);
    EXPECT_EQ(clusters[0].size(), 2u);
    EXPECT_EQ(clusters[1].size(), 1u);
    for (const std::vector<Model::Part>& cluster : clusters)
    {
        for (const Model::Part& part : cluster)
            EXPECT_EQ(part.name.find("LOD1"), std::string::npos) << part.name;
        float minY = 0.0f;
        float maxY = 0.0f;
        float spanX = 0.0f;
        float spanZ = 0.0f;
        measure(cluster, minY, maxY, spanX, spanZ);
        EXPECT_NEAR(minY, 0.0f, 0.02f);
    }

    std::vector<Model::Part> single;
    ASSERT_TRUE(makeFoliageShowcaseParts(parts, single));
    EXPECT_EQ(single.size(), 2u);
}
