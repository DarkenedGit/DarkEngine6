#include <gtest/gtest.h>

#include "Animation/AnimationSet.h"
#include "Assets/AssetHandle.h"
#include "Assets/AssetManager.h"
#include "Assets/GltfTestUtil.h"
#include "Assets/Model.h"
#include "Assets/Image.h"
#include "Assets/Material.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace Dark;

namespace
{
    struct DummyAsset : Asset
    {
        DummyAsset()
        {
            type = AssetType::Mesh;
        }
    };
}

TEST(AssetManager, MountContentRootsIsIdempotent)
{
    AssetManager mgr;
    const int first = mgr.mountContentRoots();
    const int second = mgr.mountContentRoots();
    EXPECT_GT(first, 0);
    EXPECT_EQ(second, 0);
}

TEST(AssetManager, FindPublishesWithoutASecondOwner)
{
    AssetManager mgr;
    auto mat = std::make_shared<Material>();
    const AssetID id = mgr.registerAsset(mat);
    ASSERT_NE(id, NULL_ASSET);
    const Material* found = mgr.find<Material>(id);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found, mat.get());
    EXPECT_EQ(mgr.find<Model>(id), nullptr);

    mgr.unload(id);
    EXPECT_EQ(mgr.find<Material>(id), nullptr);
    EXPECT_EQ(mgr.findAsset(id), nullptr);
    EXPECT_FALSE(mgr.get(id));
}

TEST(AssetManager, CollectGarbageUnpublishes)
{
    AssetManager mgr;
    AssetID id = NULL_ASSET;
    {
        auto mat = std::make_shared<Material>();
        id = mgr.registerAsset(mat);
        ASSERT_NE(id, NULL_ASSET);
        EXPECT_EQ(mgr.find<Material>(id), mat.get());
    }
    EXPECT_NE(mgr.find<Material>(id), nullptr);
    mgr.collectGarbage();
    EXPECT_EQ(mgr.find<Material>(id), nullptr);
    EXPECT_FALSE(mgr.get(id));
}

TEST(AssetManager, RegisterAndGet)
{
    AssetManager mgr;
    const AssetID id = mgr.registerAsset(std::make_shared<DummyAsset>());
    EXPECT_NE(id, NULL_ASSET);
    EXPECT_EQ(mgr.assetCount(), 1u);
    EXPECT_TRUE(mgr.get(id));
    EXPECT_EQ(mgr.get(id)->id, id);
}

TEST(AssetManager, UnloadScrubsPathMapping)
{
    AssetManager mgr;
    const std::string key = "unit:/models/cube.glb";
    const AssetID id = mgr.registerAsset(std::make_shared<DummyAsset>(), key);
    ASSERT_NE(id, NULL_ASSET);
    EXPECT_EQ(mgr.pathMappingCount(), 1u);

    mgr.unload(id);
    EXPECT_FALSE(mgr.get(id));
    EXPECT_EQ(mgr.assetCount(), 0u);
    EXPECT_EQ(mgr.pathMappingCount(), 0u);

    const AssetID id2 = mgr.registerAsset(std::make_shared<DummyAsset>(), key);
    EXPECT_NE(id2, NULL_ASSET);
    EXPECT_NE(id2, id);
    EXPECT_EQ(mgr.pathMappingCount(), 1u);
    EXPECT_TRUE(mgr.get(id2));
}

TEST(AssetManager, CollectGarbageScrubsPathMapping)
{
    AssetManager mgr;
    const std::string key = "unit:/models/orphan.glb";
    AssetID id = NULL_ASSET;
    {
        auto asset = std::make_shared<DummyAsset>();
        id         = mgr.registerAsset(asset, key);
        ASSERT_NE(id, NULL_ASSET);
        EXPECT_EQ(mgr.pathMappingCount(), 1u);
    } // drop external ref — only manager holds the asset

    mgr.collectGarbage();
    EXPECT_FALSE(mgr.get(id));
    EXPECT_EQ(mgr.assetCount(), 0u);
    EXPECT_EQ(mgr.pathMappingCount(), 0u);
}

TEST(AssetManager, CollectGarbageKeepsExternallyHeld)
{
    AssetManager mgr;
    const std::string key = "unit:/models/kept.glb";
    auto asset = std::make_shared<DummyAsset>();
    const AssetID id = mgr.registerAsset(asset, key);
    ASSERT_NE(id, NULL_ASSET);

    mgr.collectGarbage();
    EXPECT_TRUE(mgr.get(id));
    EXPECT_EQ(mgr.assetCount(), 1u);
    EXPECT_EQ(mgr.pathMappingCount(), 1u);

    asset.reset();
    mgr.collectGarbage();
    EXPECT_FALSE(mgr.get(id));
    EXPECT_EQ(mgr.pathMappingCount(), 0u);
}

TEST(AssetManager, NullRegisterRejected)
{
    AssetManager mgr;
    EXPECT_EQ(mgr.registerAsset({}), NULL_ASSET);
    EXPECT_EQ(mgr.assetCount(), 0u);
    EXPECT_EQ(mgr.pathMappingCount(), 0u);
}

TEST(AssetManager, LoadAnimationSetInternsSamePath)
{
    const auto path = GltfTest::writeSkinnedGltf("intern_set.gltf");
    AssetManager mgr;
    mgr.mountDirectory(path.parent_path());

    auto a = mgr.loadAnimationSet(path.filename().string());
    ASSERT_TRUE(a);
    EXPECT_EQ(a->type, AssetType::AnimationSet);
    EXPECT_EQ(a->clipCount(), 1u);
    EXPECT_TRUE(a->findClip("Walk"));
    EXPECT_EQ(a->jointNames().size(), 2u);

    auto b = mgr.loadAnimationSet(path.filename().string());
    ASSERT_TRUE(b);
    EXPECT_EQ(a.get(), b.get());
    EXPECT_EQ(a->id, b->id);
}

TEST(AssetManager, LoadAnimationSetStaticMeshReturnsEmpty)
{
    const auto path = GltfTest::writeTempGltf("static_cube.gltf", std::string(R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [{ "nodes": [0] }],
  "nodes": [{ "mesh": 0 }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1 }] }],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-0.5,-0.5,-0.5], "max": [0.5,0.5,0.5] },
    { "bufferView": 1, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 72 }
  ],
  "buffers": [{ "byteLength": 168, "uri": "data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA" }]
})"));
    AssetManager mgr;
    mgr.mountDirectory(path.parent_path());
    auto set = mgr.loadAnimationSet(path.filename().string());
    EXPECT_FALSE(set);
}

TEST(AssetManager, ModelHoldsAnimationSetAcrossGc)
{
    const auto path = GltfTest::writeSkinnedGltf("gc_set.gltf");
    AssetManager mgr;
    mgr.mountDirectory(path.parent_path());

    auto set = mgr.loadAnimationSet(path.filename().string());
    ASSERT_TRUE(set);
    const AssetID setId = set->id;

    auto model = std::make_shared<Model>();
    model->setAnimationSet(set);
    const AssetID modelId = mgr.registerAsset(model, "unit:/models/gc_holder.glb");
    ASSERT_NE(modelId, NULL_ASSET);

    set.reset();
    mgr.collectGarbage();
    EXPECT_TRUE(mgr.get(setId));
    EXPECT_TRUE(mgr.get(modelId));
    EXPECT_TRUE(model->animationSet());

    model.reset();
    mgr.collectGarbage();
    EXPECT_FALSE(mgr.get(setId));
    EXPECT_FALSE(mgr.get(modelId));
}

TEST(AssetManager, InternMaterialEmptyKeyIsIdempotent)
{
    AssetManager mgr;
    auto mat = std::make_shared<Material>();
    auto a   = mgr.internMaterial(mat);
    ASSERT_TRUE(a);
    EXPECT_NE(a->id, NULL_ASSET);
    EXPECT_EQ(a.get(), mat.get());

    auto b = mgr.internMaterial(mat);
    EXPECT_EQ(a->id, b->id);
    EXPECT_EQ(a.get(), b.get());
    EXPECT_EQ(mgr.assetCount(), 1u);
}

TEST(AssetManager, InternMaterialCacheKeySharesInstance)
{
    AssetManager mgr;
    auto first  = std::make_shared<Material>();
    auto second = std::make_shared<Material>();
    auto a      = mgr.internMaterial(first, "m:unit-recipe");
    auto b      = mgr.internMaterial(second, "m:unit-recipe");
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_EQ(a.get(), b.get());
    EXPECT_EQ(a->id, b->id);
    EXPECT_EQ(mgr.assetCount(), 1u);
}

TEST(AssetManager, InternMaterialNullRejected)
{
    AssetManager mgr;
    EXPECT_FALSE(mgr.internMaterial({}));
    EXPECT_EQ(mgr.assetCount(), 0u);
}

TEST(AssetManager, LoadSolidImageInternsAndGc)
{
    AssetManager mgr;
    AssetID      id = NULL_ASSET;
    {
        auto img = mgr.loadSolidImage(9, 8, 7, 6);
        ASSERT_TRUE(img);
        ASSERT_TRUE(img->valid());
        id = img->id;
        EXPECT_NE(id, NULL_ASSET);
        auto again = mgr.loadSolidImage(9, 8, 7, 6);
        EXPECT_EQ(img.get(), again.get());
    }
    mgr.collectGarbage();
    EXPECT_FALSE(mgr.get(id));
}

namespace
{
    struct MountTree
    {
        std::filesystem::path base;
        std::filesystem::path mount;

        explicit MountTree(const char* name) : base(std::filesystem::temp_directory_path() / name), mount(base / "content")
        {
            std::error_code ec;
            std::filesystem::remove_all(base, ec);
            std::filesystem::create_directories(mount / "audio", ec);
            std::filesystem::create_directories(base / "outside", ec);
            write(mount / "audio" / "a.wav");
            write(base / "beside.wav");
            write(base / "outside" / "secret.wav");
        }
        ~MountTree()
        {
            std::error_code ec;
            std::filesystem::remove_all(base, ec);
        }
        static void write(const std::filesystem::path& path)
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << "x";
        }
    };
} // namespace

TEST(AssetManager, ResolveStaysInsideTheMount)
{
    const MountTree t("de6_assets_resolve");
    AssetManager    mgr;
    ASSERT_TRUE(mgr.mountDirectory(t.mount));
    EXPECT_FALSE(mgr.resolve("audio/a.wav").empty());
    EXPECT_FALSE(mgr.resolve("audio").empty()) << "folders still resolve";
    EXPECT_TRUE(mgr.resolve("audio/missing.wav").empty());

    ASSERT_TRUE(std::filesystem::is_regular_file(t.mount / ".." / "beside.wav"));
    EXPECT_TRUE(mgr.resolve("../beside.wav").empty());
    EXPECT_TRUE(mgr.resolve("audio/../../beside.wav").empty());
    EXPECT_TRUE(mgr.resolve((t.base / "beside.wav").string()).empty()) << "absolute";
    EXPECT_TRUE(mgr.resolve("audio/a.wav:stream").empty());
    EXPECT_FALSE(acceptJobPath(mgr, "../beside.wav"));
    EXPECT_TRUE(acceptJobPath(mgr, "audio/a.wav"));
}

TEST(AssetManager, ResolveSkipsLinksThatLeaveTheMount)
{
    const MountTree             t("de6_assets_link");
    const std::filesystem::path link = t.mount / "escape";
    std::error_code             ec;
    std::filesystem::create_directory_symlink(t.base / "outside", link, ec);
    bool linked = !ec;
#ifdef _WIN32
    if (!linked)
    {
        const std::wstring command = L"mklink /J \"" + link.wstring() + L"\" \"" + (t.base / "outside").wstring() + L"\" >NUL 2>&1";
        linked = _wsystem(command.c_str()) == 0 && std::filesystem::is_directory(link, ec) && !ec;
    }
#endif
    if (!linked)
        GTEST_SKIP() << "cannot create a directory symlink or junction here: " << ec.message();
    AssetManager mgr;
    ASSERT_TRUE(mgr.mountDirectory(t.mount));
    ASSERT_TRUE(std::filesystem::is_regular_file(link / "secret.wav"));
    EXPECT_TRUE(mgr.resolve("escape/secret.wav").empty());
    EXPECT_TRUE(mgr.resolve("escape").empty());
}
