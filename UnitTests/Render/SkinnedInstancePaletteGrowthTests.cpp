#include <gtest/gtest.h>

#include "Animation/Pose.h"
#include "Render/GpuAllocator.h"
#include "Render/Mesh.h"
#include "Render/RhiDevice.h"
#include "Render/SkinningRingConfig.h"
#include "Render/SkinnedInstanceBuffer.h"

#include <vector>

using namespace Dark;

namespace
{
    SkinnedPartSubmit partFor(const Mesh* mesh, const AnimPose* pose)
    {
        SkinnedPartSubmit part;
        part.mesh = mesh;
        part.pose = pose;
        return part;
    }

    uint32_t submitDistinct(SkinnedInstanceBuffer& buffer, const Mesh& mesh, std::vector<AnimPose>& poses)
    {
        uint32_t served = 0;
        for (AnimPose& pose : poses)
        {
            if (buffer.submit(partFor(&mesh, &pose)))
                ++served;
        }
        return served;
    }
} // namespace

TEST(SkinnedInstancePaletteGrowth, StartsAtTheConfiguredInitialSize)
{
    SkinnedInstanceBuffer buffer;
    EXPECT_EQ(buffer.paletteCapacity(), skinningRingConfig().initialInstancePalettesPerFrame);
}

TEST(SkinnedInstancePaletteGrowth, OverflowGrowsAtTheNextFrameBoundary)
{
    Mesh mesh = Mesh::takeSortIdentity();
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.paletteCapacity();
    ASSERT_GT(initial, 0u);

    buffer.beginFrame(0);
    std::vector<AnimPose> poses(static_cast<size_t>(initial) + 5u);
    EXPECT_EQ(submitDistinct(buffer, mesh, poses), initial);
    // A refused pose submitted again is still one distinct pose.
    EXPECT_FALSE(buffer.submit(partFor(&mesh, &poses.back())));
    EXPECT_EQ(buffer.paletteCapacity(), initial) << "no growth mid-frame";

    buffer.beginFrame(1);
    const uint32_t expect = nextSkinningRingCapacity(initial, initial + 5u, skinningRingConfig().maxInstancePalettesPerFrame);
    EXPECT_EQ(buffer.paletteCapacity(), expect);
    EXPECT_EQ(submitDistinct(buffer, mesh, poses), expect > initial ? static_cast<uint32_t>(poses.size()) : initial);
}

TEST(SkinnedInstancePaletteGrowth, ARefusedPoseAcceptedAfterRollbackCountsOnce)
{
    Mesh mesh = Mesh::takeSortIdentity();
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.paletteCapacity();
    ASSERT_GT(initial, 1u);

    buffer.beginFrame(0);
    std::vector<AnimPose> poses(static_cast<size_t>(initial) + 1u);
    EXPECT_EQ(submitDistinct(buffer, mesh, poses), initial);
    const uint32_t full = buffer.mark();
    buffer.rollback(full - 1u);
    // poses.back() was refused, and now fits in the freed slot.
    ASSERT_TRUE(buffer.submit(partFor(&mesh, &poses.back())));

    buffer.beginFrame(1);
    // Demand is initial + 1 distinct poses.
    EXPECT_EQ(buffer.paletteCapacity(), nextSkinningRingCapacity(initial, initial + 1u, skinningRingConfig().maxInstancePalettesPerFrame));
}

TEST(SkinnedInstancePaletteGrowth, PosesDroppedByRollbackStillCount)
{
    Mesh mesh = Mesh::takeSortIdentity();
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.paletteCapacity();
    ASSERT_GT(initial, 0u);

    buffer.beginFrame(0);
    std::vector<AnimPose> poses(static_cast<size_t>(initial) + 1u);
    EXPECT_EQ(submitDistinct(buffer, mesh, poses), initial);
    // Drop the whole frame's parts, as a character rollback can.
    buffer.rollback(0);

    buffer.beginFrame(1);
    // Demand: initial stored poses dropped by the rollback, plus the refused pose.
    EXPECT_EQ(buffer.paletteCapacity(), nextSkinningRingCapacity(initial, initial + 1u, skinningRingConfig().maxInstancePalettesPerFrame));
}

TEST(SkinnedInstancePaletteGrowth, ANewPoseOnAPartRefusedForThePartCapCounts)
{
    Mesh mesh = Mesh::takeSortIdentity();
    SkinnedInstanceBuffer buffer;
    const uint32_t        palettes = buffer.paletteCapacity();
    const uint32_t        parts    = buffer.partCapacity();
    ASSERT_GT(palettes, 0u);
    ASSERT_GE(parts, palettes);

    buffer.beginFrame(0);
    // One part per distinct pose fills the palettes; repeats of the first pose fill the parts.
    std::vector<AnimPose> poses(static_cast<size_t>(palettes) + 1u);
    for (uint32_t i = 0; i < palettes; ++i)
        ASSERT_TRUE(buffer.submit(partFor(&mesh, &poses[i])));
    for (uint32_t i = palettes; i < parts; ++i)
        ASSERT_TRUE(buffer.submit(partFor(&mesh, &poses.front())));
    EXPECT_EQ(buffer.mark(), parts);
    // poses.back() was never submitted. The part cap refuses this part before the palette check
    // sees its new pose.
    EXPECT_FALSE(buffer.submit(partFor(&mesh, &poses.back())));

    buffer.beginFrame(1);
    EXPECT_EQ(buffer.partCapacity(), nextSkinningRingCapacity(parts, parts + 1u, skinningRingConfig().maxSkinnedPartsPerFrame));
    EXPECT_EQ(buffer.paletteCapacity(), nextSkinningRingCapacity(palettes, palettes + 1u, skinningRingConfig().maxInstancePalettesPerFrame));
}

TEST(SkinnedInstancePaletteGrowth, KeepsItsSizeWhenTheFrameFits)
{
    Mesh mesh = Mesh::takeSortIdentity();
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.paletteCapacity();
    buffer.beginFrame(0);
    AnimPose pose;
    ASSERT_TRUE(buffer.submit(partFor(&mesh, &pose)));
    buffer.beginFrame(1);
    EXPECT_EQ(buffer.paletteCapacity(), initial);
}

TEST(SkinnedInstancePaletteGrowth, WarpGrownUploadHoldsEveryPalette)
{
    Microsoft::WRL::ComPtr<ID3D12Device> device = createWarpTestDevice();
    if (!device)
        GTEST_SKIP() << "no WARP device";

    GpuAllocator allocator;
    ASSERT_TRUE(allocator.init(device.Get()));
    Mesh mesh = Mesh::takeSortIdentity();
    SkinnedInstanceBuffer buffer;
    ASSERT_TRUE(buffer.create(device.Get()));
    const uint32_t initial = buffer.paletteCapacity();

    buffer.beginFrame(0);
    std::vector<AnimPose> poses(static_cast<size_t>(initial) + 5u);
    for (uint32_t i = 0; i < poses.size(); ++i)
    {
        poses[i].boneCount  = 1;
        poses[i].palette[0] = Math::Matrix4f::TranslationMatrix(static_cast<float>(i), 0.0f, 0.0f);
    }
    EXPECT_EQ(submitDistinct(buffer, mesh, poses), initial);

    buffer.beginFrame(1);
    const uint32_t grown = buffer.paletteCapacity();
    if (grown <= initial)
        GTEST_SKIP() << "a configured limit stops growth";
    EXPECT_EQ(submitDistinct(buffer, mesh, poses), static_cast<uint32_t>(poses.size()));
    const BonePaletteCB* uploaded = buffer.uploadedPalettes(1);
    ASSERT_NE(uploaded, nullptr);
    for (uint32_t i = 0; i < poses.size(); ++i)
        EXPECT_FLOAT_EQ(uploaded[i].curr[0][12], static_cast<float>(i)) << "palette " << i;
}
