#include <gtest/gtest.h>

#include "Assets/AssetManager.h"
#include "Assets/Image.h"
#include "Assets/Material.h"
#include "Assets/MissingContent.h"
#include "Assets/Model.h"
#include "Audio/SoundClip.h"

using namespace Dark;

TEST(MissingContentAssets, MissingImageIsTheInternedChecker)
{
    AssetManager    assets;
    AssetRef<Image> a = assets.loadImageOrFallback("textures/loading/no_such_logo.png");
    ASSERT_TRUE(a && a->valid());
    EXPECT_EQ(a->width(), kMissingTextureSize);
    EXPECT_EQ(a->height(), kMissingTextureSize);
    EXPECT_EQ(assets.loadImageOrFallback("textures/other_missing.png"), a);
    EXPECT_EQ(assets.missingImage(), a);
}

TEST(MissingContentAssets, MissingModelIsTheMagentaCube)
{
    AssetManager    assets;
    AssetRef<Model> m = assets.loadModelOrFallback("models/AnimatedAnimals/NoSuchAnimal.gltf");
    ASSERT_TRUE(m && m->valid());
    EXPECT_TRUE(m->hasOpaque());
    EXPECT_EQ(m->skeleton(), nullptr);
    EXPECT_EQ(assets.missingModel(), m);
    EXPECT_NE(m->id, NULL_ASSET);
}

TEST(MissingContentAssets, MissingAudioIsShortSilence)
{
    AssetManager               assets;
    AssetRef<Audio::SoundClip> clip = assets.loadAudioOrFallback("audio/wolf/effort/no_such_growl.wav");
    ASSERT_TRUE(clip && clip->valid());
    ASSERT_GT(clip->frameCount(), 0u);
    for (uint32_t i = 0; i < clip->frameCount(); ++i)
        ASSERT_EQ(clip->samples()[i], 0);
    EXPECT_EQ(assets.silentClip(), clip);
}

TEST(MissingContentAssets, EachMissingPathIsLoggedOnce)
{
    resetMissingContentLog();
    AssetManager assets;
    (void)assets.loadModel("models/NaturePack/glTF/NoSuchFern.gltf");
    (void)assets.loadModelOrFallback("models/NaturePack/glTF/NoSuchFern.gltf");
    (void)assets.loadModel("models/NaturePack/glTF/NoSuchFern.gltf");
    EXPECT_EQ(missingContentCount(), 1u);
    resetMissingContentLog();
}

TEST(MissingContentAssets, MissingAlbedoFileUsesTheChecker)
{
    AssetManager assets;
    Material     mat;
    ASSERT_TRUE(mat.createFromAlbedoPath(assets, "textures/no_such_albedo.png"));
    EXPECT_EQ(mat.albedo(), assets.missingImage());
}
