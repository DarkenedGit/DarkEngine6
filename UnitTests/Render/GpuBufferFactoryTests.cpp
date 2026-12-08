#include <gtest/gtest.h>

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
