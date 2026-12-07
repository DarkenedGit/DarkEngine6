#include <gtest/gtest.h>

#include "Assets/GltfLoader.h"
#include "Assets/MissingContent.h"
#include "Play/CharacterAttach.h"

using namespace Dark;

// attachContentModel uses loadAndUploadModelOrFallback. The fallback cube has no skeleton, so
// AnimatedOnly must not pin it. AllowStatic may.
TEST(CharacterAttach, MissingCubeFitsAllowStaticOnly)
{
    GltfCpuModel cpu;
    makeMissingModelCpu(cpu);
    ASSERT_FALSE(cpu.primitives.empty());
    EXPECT_TRUE(cpu.skeleton.joints.empty());
    EXPECT_TRUE(cpu.clips.empty());

    auto fits = [&](ModelAttach mode) {
        if (cpu.primitives.empty())
            return false;
        if (mode == ModelAttach::AnimatedOnly && cpu.skeleton.joints.empty())
            return false;
        return true;
    };
    EXPECT_FALSE(fits(ModelAttach::AnimatedOnly));
    EXPECT_TRUE(fits(ModelAttach::AllowStatic));
}
