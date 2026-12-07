#include <gtest/gtest.h>

#include "Assets/AssetManager.h"
#include "Assets/MissingContent.h"
#include "Assets/Model.h"
#include "Core/PathText.h"
#include "Terrain/FoliagePrototypes.h"

#include <filesystem>

using namespace Dark;

TEST(FoliageFallback, MissingVirtualPathUsesTheMagentaCube)
{
    resetMissingContentLog();
    AssetManager    assets;
    AssetRef<Model> model = loadFoliageSpeciesModel(assets, "models/NaturePack/glTF/NoSuchFern.gltf");
    ASSERT_TRUE(model && model->valid());
    EXPECT_EQ(model, assets.missingModel());
    EXPECT_TRUE(model->hasOpaque());
    EXPECT_FALSE(model->skinned());
    EXPECT_EQ(model->skeleton(), nullptr);
    (void)loadFoliageSpeciesModel(assets, "models/NaturePack/glTF/NoSuchFern.gltf");
    EXPECT_EQ(missingContentCount(), 1u);
    resetMissingContentLog();
}

TEST(FoliageFallback, MissingAbsolutePathUsesTheMagentaCube)
{
    resetMissingContentLog();
    AssetManager assets;
    const std::filesystem::path abs = std::filesystem::temp_directory_path() / "de6_no_such_foliage.gltf";
    AssetRef<Model> model = loadFoliageSpeciesModel(assets, pathUtf8(abs));
    ASSERT_TRUE(model && model->valid());
    EXPECT_EQ(model, assets.missingModel());
    EXPECT_EQ(missingContentCount(), 1u);
    (void)loadFoliageSpeciesModel(assets, pathUtf8(abs));
    EXPECT_EQ(missingContentCount(), 1u);
    resetMissingContentLog();
}

TEST(FoliageFallback, EmptyPathKeepsNoModel)
{
    resetMissingContentLog();
    AssetManager    assets;
    AssetRef<Model> model = loadFoliageSpeciesModel(assets, "");
    EXPECT_FALSE(model);
    EXPECT_EQ(missingContentCount(), 0u);
    resetMissingContentLog();
}
