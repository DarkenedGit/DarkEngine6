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
    // One shared pose, so only the part capacity limits the submits. color[0] tells the parts apart.
    SkinnedPartSubmit partNumber(const Mesh* mesh, const AnimPose* pose, uint32_t n)
    {
        SkinnedPartSubmit part;
        part.mesh     = mesh;
        part.pose     = pose;
        part.color[0] = static_cast<float>(n);
        part.world    = Math::Matrix4f::TranslationMatrix(static_cast<float>(n), 0.0f, 0.0f);
        return part;
    }

    uint32_t submitParts(SkinnedInstanceBuffer& buffer, const Mesh& mesh, const AnimPose& pose, uint32_t first, uint32_t count)
    {
        uint32_t served = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            if (buffer.submit(partNumber(&mesh, &pose, first + i)))
                ++served;
        }
        return served;
    }
} // namespace

TEST(SkinnedInstancePartGrowth, StartsAtTheConfiguredInitialSize)
{
    SkinnedInstanceBuffer buffer;
    EXPECT_EQ(buffer.partCapacity(), skinningRingConfig().initialSkinnedPartsPerFrame);
}

TEST(SkinnedInstancePartGrowth, OverflowGrowsAtTheNextFrameBoundary)
{
    Mesh     mesh = Mesh::takeSortIdentity();
    AnimPose pose;
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.partCapacity();
    ASSERT_GT(initial, 0u);

    buffer.beginFrame(0);
    EXPECT_EQ(submitParts(buffer, mesh, pose, 0, initial + 5u), initial);
    // A refused part submitted again is still one part.
    EXPECT_FALSE(buffer.submit(partNumber(&mesh, &pose, initial + 4u)));
    EXPECT_EQ(buffer.partCapacity(), initial) << "no growth mid-frame";

    buffer.beginFrame(1);
    const uint32_t expect = nextSkinningRingCapacity(initial, initial + 5u, skinningRingConfig().maxSkinnedPartsPerFrame);
    EXPECT_EQ(buffer.partCapacity(), expect);
    EXPECT_EQ(submitParts(buffer, mesh, pose, 0, initial + 5u), expect > initial ? initial + 5u : initial);
}

TEST(SkinnedInstancePartGrowth, ARefusedPartAcceptedAfterRollbackCountsOnce)
{
    Mesh     mesh = Mesh::takeSortIdentity();
    AnimPose pose;
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.partCapacity();
    ASSERT_GT(initial, 1u);

    buffer.beginFrame(0);
    EXPECT_EQ(submitParts(buffer, mesh, pose, 0, initial), initial);
    EXPECT_FALSE(buffer.submit(partNumber(&mesh, &pose, initial)));
    buffer.rollback(buffer.mark() - 1u);
    // Part `initial` was refused, and now fits in the freed slot.
    ASSERT_TRUE(buffer.submit(partNumber(&mesh, &pose, initial)));

    buffer.beginFrame(1);
    // Demand: initial - 1 stored, 1 rolled back, and part `initial`, counted once.
    EXPECT_EQ(buffer.partCapacity(), nextSkinningRingCapacity(initial, initial + 1u, skinningRingConfig().maxSkinnedPartsPerFrame));
}

TEST(SkinnedInstancePartGrowth, PartsDroppedByRollbackStillCount)
{
    Mesh     mesh = Mesh::takeSortIdentity();
    AnimPose pose;
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.partCapacity();

    buffer.beginFrame(0);
    EXPECT_EQ(submitParts(buffer, mesh, pose, 0, initial), initial);
    EXPECT_FALSE(buffer.submit(partNumber(&mesh, &pose, initial)));
    // Drop the whole frame's parts, as a character rollback can.
    buffer.rollback(0);

    buffer.beginFrame(1);
    EXPECT_EQ(buffer.partCapacity(), nextSkinningRingCapacity(initial, initial + 1u, skinningRingConfig().maxSkinnedPartsPerFrame));
}

TEST(SkinnedInstancePartGrowth, KeepsItsSizeWhenTheFrameFits)
{
    Mesh     mesh = Mesh::takeSortIdentity();
    AnimPose pose;
    SkinnedInstanceBuffer buffer;
    const uint32_t        initial = buffer.partCapacity();
    buffer.beginFrame(0);
    EXPECT_EQ(submitParts(buffer, mesh, pose, 0, 1), 1u);
    buffer.beginFrame(1);
    EXPECT_EQ(buffer.partCapacity(), initial);
}

TEST(SkinnedInstancePartGrowth, WarpGrownUploadsAndCullHoldEveryPart)
{
    Microsoft::WRL::ComPtr<ID3D12Device> device = createWarpTestDevice();
    if (!device)
        GTEST_SKIP() << "no WARP device";

    GpuAllocator allocator;
    ASSERT_TRUE(allocator.init(device.Get()));
    Mesh     mesh = Mesh::takeSortIdentity();
    AnimPose pose;
    SkinnedInstanceBuffer buffer;
    ASSERT_TRUE(buffer.create(device.Get()));
    const uint32_t initial = buffer.partCapacity();

    buffer.beginFrame(0);
    EXPECT_EQ(submitParts(buffer, mesh, pose, 0, initial + 5u), initial);

    buffer.beginFrame(1);
    const uint32_t grown = buffer.partCapacity();
    if (grown <= initial)
        GTEST_SKIP() << "a configured limit stops growth";
    EXPECT_EQ(submitParts(buffer, mesh, pose, 0, initial + 5u), initial + 5u);
    const SkinnedInstanceGpu* uploaded = buffer.uploadedInstances(1);
    ASSERT_NE(uploaded, nullptr);
    for (uint32_t i = 0; i < initial + 5u; ++i)
        EXPECT_FLOAT_EQ(uploaded[i].world[12], static_cast<float>(i)) << "part " << i;
    if (buffer.cullReady())
    {
        ASSERT_NE(buffer.cullIndexResource(1), nullptr);
        EXPECT_EQ(buffer.cullIndexResource(1)->GetDesc().Width, static_cast<UINT64>(kMaxStaticViews) * grown * sizeof(uint32_t));
    }
}
