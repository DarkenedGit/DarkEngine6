#include <gtest/gtest.h>

#include "Render/GpuRetireQueue.h"
#include "Render/GpuAllocator.h"
#include "Render/RhiDevice.h"

#include <d3d12.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

TEST(GpuBufferFactory, BufferDescIsRowMajorWithTheGivenWidthAndFlags)
{
    const D3D12_RESOURCE_DESC desc = Dark::bufferResourceDesc(4096, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    EXPECT_EQ(desc.Dimension, D3D12_RESOURCE_DIMENSION_BUFFER);
    EXPECT_EQ(desc.Width, 4096u);
    EXPECT_EQ(desc.Height, 1u);
    EXPECT_EQ(desc.DepthOrArraySize, 1u);
    EXPECT_EQ(desc.MipLevels, 1u);
    EXPECT_EQ(desc.Format, DXGI_FORMAT_UNKNOWN);
    EXPECT_EQ(desc.SampleDesc.Count, 1u);
    EXPECT_EQ(desc.Layout, D3D12_TEXTURE_LAYOUT_ROW_MAJOR);
    EXPECT_EQ(desc.Flags, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    EXPECT_EQ(Dark::bufferResourceDesc(16).Flags, D3D12_RESOURCE_FLAG_NONE);
}

TEST(GpuBufferFactory, CommittedBufferWithoutADeviceIsNull)
{
    EXPECT_EQ(Dark::GpuAllocator::createCommittedBuffer(nullptr, 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "test buffer", L"DE.Test.NoDevice"), nullptr);
}

TEST(GpuBufferFactory, CommittedUploadAndDefaultBuffersHaveTheRequestedSize)
{
    ComPtr<ID3D12Device> device = Dark::createWarpTestDevice();
    if (!device)
        GTEST_SKIP() << "no D3D12 device (WARP or hardware)";

    ComPtr<ID3D12Resource> upload = Dark::GpuAllocator::createCommittedBuffer(device.Get(), 1024, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "test upload", L"DE.Test.Upload");
    ASSERT_NE(upload, nullptr);
    EXPECT_EQ(upload->GetDesc().Width, 1024u);
    void* mapped = nullptr;
    EXPECT_TRUE(SUCCEEDED(upload->Map(0, nullptr, &mapped)));
    EXPECT_NE(mapped, nullptr);
    upload->Unmap(0, nullptr);

    ComPtr<ID3D12Resource> uav = Dark::GpuAllocator::createCommittedBuffer(device.Get(), 2048, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "test uav", L"DE.Test.Uav",
                                                                           D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    ASSERT_NE(uav, nullptr);
    EXPECT_EQ(uav->GetDesc().Width, 2048u);
    EXPECT_EQ(uav->GetDesc().Flags, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}

TEST(GpuBufferFactory, AllocatorUploadBufferIsOwnedAndUninitializedAllocatorFails)
{
    ComPtr<ID3D12Device> device = Dark::createWarpTestDevice();
    if (!device)
        GTEST_SKIP() << "no D3D12 device (WARP or hardware)";

    Dark::GpuAllocator allocator;
    ASSERT_TRUE(allocator.init(device.Get()));
    Dark::GpuResource buffer;
    ASSERT_TRUE(allocator.createBuffer(1024, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.Test.AllocUpload", buffer));
    ASSERT_NE(buffer.get(), nullptr);
    EXPECT_EQ(buffer.get()->GetDesc().Width, 1024u);
    EXPECT_NE(buffer.allocation(), nullptr);

    Dark::GpuAllocator uninit;
    Dark::GpuResource  empty;
    EXPECT_FALSE(uninit.createBuffer(1024, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.Test.NoAlloc", empty));
    EXPECT_FALSE(static_cast<bool>(empty));
    EXPECT_EQ(empty.get(), nullptr);
    EXPECT_EQ(empty.allocation(), nullptr);
}

namespace
{
    D3D12_RESOURCE_DESC smallTextureDesc(D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
    {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width            = 16;
        desc.Height           = 8;
        desc.DepthOrArraySize = 1;
        desc.MipLevels        = 1;
        desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc       = { 1, 0 };
        desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags            = flags;
        return desc;
    }
} // namespace

TEST(GpuTextureFactory, CommittedTextureWithoutADeviceIsNull)
{
    EXPECT_EQ(Dark::GpuAllocator::createCommittedTexture(nullptr, smallTextureDesc(), D3D12_RESOURCE_STATE_COMMON, nullptr, "test texture", L"DE.Test.NoDevice"), nullptr);
}

TEST(GpuTextureFactory, BufferDescIsRefused)
{
    ComPtr<ID3D12Device> device = Dark::createWarpTestDevice();
    if (!device)
        GTEST_SKIP() << "no D3D12 device (WARP or hardware)";

    EXPECT_EQ(Dark::GpuAllocator::createCommittedTexture(device.Get(), Dark::bufferResourceDesc(256), D3D12_RESOURCE_STATE_COMMON, nullptr, "test buffer as texture", L"DE.Test.NotATexture"),
              nullptr);
}

TEST(GpuTextureFactory, CommittedTexturesKeepTheirDesc)
{
    ComPtr<ID3D12Device> device = Dark::createWarpTestDevice();
    if (!device)
        GTEST_SKIP() << "no D3D12 device (WARP or hardware)";

    ComPtr<ID3D12Resource> common = Dark::GpuAllocator::createCommittedTexture(device.Get(), smallTextureDesc(), D3D12_RESOURCE_STATE_COMMON, nullptr, "test common", L"DE.Test.Common");
    ASSERT_NE(common, nullptr);
    EXPECT_EQ(common->GetDesc().Width, 16u);
    EXPECT_EQ(common->GetDesc().Height, 8u);
    EXPECT_EQ(common->GetDesc().Format, DXGI_FORMAT_R8G8B8A8_UNORM);

    D3D12_CLEAR_VALUE clear{};
    clear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    ComPtr<ID3D12Resource> target = Dark::GpuAllocator::createCommittedTexture(device.Get(), smallTextureDesc(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                                               &clear, "test target", L"DE.Test.Target");
    ASSERT_NE(target, nullptr);
    EXPECT_EQ(target->GetDesc().Flags, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
}

TEST(GpuResourceRetire, EmptyResourceIsNotQueued)
{
    Dark::GpuRetireQueue queue;
    Dark::GpuResource    empty;
    queue.retire(std::move(empty), 1);
    EXPECT_EQ(queue.size(), 0u);
}

TEST(GpuResourceRetire, QueueOwnsTheAllocationUntilItsFenceCompletes)
{
    ComPtr<ID3D12Device> device = Dark::createWarpTestDevice();
    if (!device)
        GTEST_SKIP() << "no D3D12 device (WARP or hardware)";
    Dark::GpuAllocator allocator;
    ASSERT_TRUE(allocator.init(device.Get()));

    Dark::GpuResource buffer;
    ASSERT_TRUE(allocator.createBuffer(4096, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.Test.Retire", buffer));
    ASSERT_NE(buffer.get(), nullptr);

    Dark::GpuRetireQueue queue;
    queue.retire(std::move(buffer), 5);
    EXPECT_FALSE(buffer);
    EXPECT_EQ(buffer.allocation(), nullptr);
    EXPECT_EQ(queue.size(), 1u);
    queue.collect(4);
    EXPECT_EQ(queue.size(), 1u);
    EXPECT_EQ(allocator.stats().allocations, 1u);

    // The allocator may shut down first: the queued entry keeps its own allocator reference.
    allocator.shutdown();
    queue.collect(5);
    EXPECT_EQ(queue.size(), 0u);
}
