#include <gtest/gtest.h>

#include "Render/GpuAllocator.h"
#include "Render/RhiDevice.h"
#include "Render/SkinningRingConfig.h"
#include "Render/SkinningUploadRing.h"

#include <d3d12.h>
#include <vector>
#include <wrl/client.h>

using Dark::nextSkinningRingCapacity;

namespace
{
    Microsoft::WRL::ComPtr<ID3D12Device> warpDevice()
    {
        return Dark::createWarpTestDevice();
    }
} // namespace

TEST(SkinningUploadRing, GrowsAtTheNextFrameBoundaryAfterOverflow)
{
    Microsoft::WRL::ComPtr<ID3D12Device> device = warpDevice();
    if (!device)
        GTEST_SKIP() << "no D3D12 device (WARP or hardware)";

    Dark::GpuAllocator allocator;
    ASSERT_TRUE(allocator.init(device.Get()));
    Dark::SkinningUploadRing ring;
    ASSERT_TRUE(ring.create(device.Get()));
    const uint32_t initial = ring.capacity();
    ASSERT_GT(initial, 0u);

    ring.beginFrame(0);
    std::vector<Dark::AnimPose> poses(static_cast<size_t>(initial) + 5u);
    uint32_t                    served = 0;
    for (Dark::AnimPose& pose : poses)
    {
        pose.boneCount = 1;
        if (ring.alloc(pose) != 0)
            ++served;
    }
    EXPECT_EQ(served, initial);
    // A refused pose asked for again is still one distinct pose.
    EXPECT_EQ(ring.alloc(poses.back()), 0u);
    EXPECT_EQ(ring.capacity(), initial) << "no growth mid-frame";

    ring.beginFrame(1);
    const Dark::SkinningRingConfig& config = Dark::skinningRingConfig();
    const uint32_t                  expect = nextSkinningRingCapacity(initial, initial + 5u, config.maxPosesPerFrame);
    EXPECT_EQ(ring.capacity(), expect);
    if (expect > initial)
    {
        served = 0;
        for (Dark::AnimPose& pose : poses)
        {
            if (ring.alloc(pose) != 0)
                ++served;
        }
        EXPECT_EQ(served, static_cast<uint32_t>(poses.size()));
    }
}

TEST(SkinningUploadRing, KeepsItsSizeWhenTheFrameFits)
{
    Microsoft::WRL::ComPtr<ID3D12Device> device = warpDevice();
    if (!device)
        GTEST_SKIP() << "no D3D12 device (WARP or hardware)";

    Dark::GpuAllocator allocator;
    ASSERT_TRUE(allocator.init(device.Get()));
    Dark::SkinningUploadRing ring;
    ASSERT_TRUE(ring.create(device.Get()));
    const uint32_t initial = ring.capacity();
    ring.beginFrame(0);
    Dark::AnimPose pose;
    pose.boneCount = 1;
    EXPECT_NE(ring.alloc(pose), 0u);
    ring.beginFrame(1);
    EXPECT_EQ(ring.capacity(), initial);
}
