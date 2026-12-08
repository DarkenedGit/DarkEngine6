#include <gtest/gtest.h>

#include "Render/SkinningRingConfig.h"


using Dark::nextSkinningRingCapacity;
using Dark::SkinningRingConfig;

TEST(SkinningRingConfig, BuiltInDefaultIs256WithNoLimit)
{
    const SkinningRingConfig c;
    EXPECT_EQ(c.initialPosesPerFrame, 256u);
    EXPECT_EQ(c.maxPosesPerFrame, 0u);
}

TEST(SkinningRingConfig, ParsesBothFields)
{
    SkinningRingConfig c;
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"version":1,"initialPosesPerFrame":64,"maxPosesPerFrame":1000})", c));
    EXPECT_EQ(c.initialPosesPerFrame, 64u);
    EXPECT_EQ(c.maxPosesPerFrame, 1000u);
}

TEST(SkinningRingConfig, MissingOrUnusableFieldsKeepTheirValue)
{
    SkinningRingConfig c;
    c.initialPosesPerFrame = 32;
    c.maxPosesPerFrame     = 50;
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialPosesPerFrame":0,"maxPosesPerFrame":-3})", c));
    EXPECT_EQ(c.initialPosesPerFrame, 32u);
    EXPECT_EQ(c.maxPosesPerFrame, 50u);
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialPosesPerFrame":2.5})", c));
    EXPECT_EQ(c.initialPosesPerFrame, 32u);
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialPosesPerFrame":"many"})", c));
    EXPECT_EQ(c.initialPosesPerFrame, 32u);
}

TEST(SkinningRingConfig, RejectsTextThatIsNotAnObject)
{
    SkinningRingConfig c;
    c.initialPosesPerFrame = 7;
    EXPECT_FALSE(Dark::parseSkinningRingConfig("not json", c));
    EXPECT_FALSE(Dark::parseSkinningRingConfig("[1,2]", c));
    EXPECT_EQ(c.initialPosesPerFrame, 7u);
}

TEST(SkinningRingConfig, InitialAboveTheLimitStartsAtTheLimit)
{
    SkinningRingConfig c;
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialPosesPerFrame":100,"maxPosesPerFrame":40})", c));
    EXPECT_EQ(c.initialPosesPerFrame, 40u);
    EXPECT_EQ(c.maxPosesPerFrame, 40u);
}

TEST(SkinningRingGrowth, NoGrowthWhenDemandFits)
{
    EXPECT_EQ(nextSkinningRingCapacity(256, 0, 0), 256u);
    EXPECT_EQ(nextSkinningRingCapacity(256, 256, 0), 256u);
}

TEST(SkinningRingGrowth, DoublesOrFitsTheDemand)
{
    EXPECT_EQ(nextSkinningRingCapacity(256, 257, 0), 512u);
    EXPECT_EQ(nextSkinningRingCapacity(256, 900, 0), 900u);
    EXPECT_EQ(nextSkinningRingCapacity(0, 3, 0), 3u);
}

TEST(SkinningRingGrowth, ConfiguredLimitClampsAndStopsGrowth)
{
    EXPECT_EQ(nextSkinningRingCapacity(256, 900, 600), 600u);
    EXPECT_EQ(nextSkinningRingCapacity(600, 900, 600), 600u);
    EXPECT_EQ(nextSkinningRingCapacity(256, 300, 600), 512u);
}


TEST(SkinningRingConfig, InstancePaletteDefaultsAre256WithNoLimit)
{
    const SkinningRingConfig c;
    EXPECT_EQ(c.initialInstancePalettesPerFrame, 256u);
    EXPECT_EQ(c.maxInstancePalettesPerFrame, 0u);
}

TEST(SkinningRingConfig, ParsesInstancePaletteFieldsApartFromTheRing)
{
    SkinningRingConfig c;
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialInstancePalettesPerFrame":48,"maxInstancePalettesPerFrame":300})", c));
    EXPECT_EQ(c.initialInstancePalettesPerFrame, 48u);
    EXPECT_EQ(c.maxInstancePalettesPerFrame, 300u);
    EXPECT_EQ(c.initialPosesPerFrame, 256u);
    EXPECT_EQ(c.maxPosesPerFrame, 0u);
}

TEST(SkinningRingConfig, InstancePaletteInitialAboveTheLimitStartsAtTheLimit)
{
    SkinningRingConfig c;
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialInstancePalettesPerFrame":100,"maxInstancePalettesPerFrame":40})", c));
    EXPECT_EQ(c.initialInstancePalettesPerFrame, 40u);
    EXPECT_EQ(c.maxInstancePalettesPerFrame, 40u);
}

TEST(SkinningRingConfig, SkinnedPartsDefaultsAre1024WithNoLimit)
{
    const SkinningRingConfig c;
    EXPECT_EQ(c.initialSkinnedPartsPerFrame, 1024u);
    EXPECT_EQ(c.maxSkinnedPartsPerFrame, 0u);
}

TEST(SkinningRingConfig, ParsesSkinnedPartsFieldsApartFromTheOthers)
{
    SkinningRingConfig c;
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialSkinnedPartsPerFrame":64,"maxSkinnedPartsPerFrame":4096})", c));
    EXPECT_EQ(c.initialSkinnedPartsPerFrame, 64u);
    EXPECT_EQ(c.maxSkinnedPartsPerFrame, 4096u);
    EXPECT_EQ(c.initialPosesPerFrame, 256u);
    EXPECT_EQ(c.initialInstancePalettesPerFrame, 256u);
}

TEST(SkinningRingConfig, SkinnedPartsInitialAboveTheLimitStartsAtTheLimit)
{
    SkinningRingConfig c;
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialSkinnedPartsPerFrame":100,"maxSkinnedPartsPerFrame":40})", c));
    EXPECT_EQ(c.initialSkinnedPartsPerFrame, 40u);
    EXPECT_EQ(c.maxSkinnedPartsPerFrame, 40u);
    ASSERT_TRUE(Dark::parseSkinningRingConfig(R"({"initialSkinnedPartsPerFrame":0})", c));
    EXPECT_EQ(c.initialSkinnedPartsPerFrame, 40u);
}
