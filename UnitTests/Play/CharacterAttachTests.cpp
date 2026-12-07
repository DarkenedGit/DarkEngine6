#include <gtest/gtest.h>

#include "Assets/AssetManager.h"
#include "Assets/Model.h"
#include "Play/CharacterAttach.h"

using namespace Dark;

TEST(CharacterAttach, MissingCubeFitsAllowStaticOnly)
{
    AssetManager    assets;
    AssetRef<Model> model = assets.loadModelOrFallback("models/AnimatedAnimals/NoSuchAnimal.gltf");
    ASSERT_TRUE(model && model->valid());
    EXPECT_EQ(model, assets.missingModel());
    EXPECT_FALSE(contentModelFitsMode(model.get(), ModelAttach::AnimatedOnly));
    EXPECT_TRUE(contentModelFitsMode(model.get(), ModelAttach::AllowStatic));
}
