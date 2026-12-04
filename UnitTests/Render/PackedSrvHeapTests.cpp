#include <gtest/gtest.h>

#include "Render/PackedSrvHeap.h"
#include "Render/Renderer.h"

using namespace Dark;

namespace
{
    // Counts references; every other call is unused by the paths under test.
    struct FakeDescriptorHeap : ID3D12DescriptorHeap
    {
        ULONG refs = 1;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override
        {
            if (out)
                *out = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override { return --refs; }
        HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE SetName(LPCWSTR) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void** out) override
        {
            if (out)
                *out = nullptr;
            return E_NOINTERFACE;
        }
#if defined(WIDL_EXPLICIT_AGGREGATE_RETURNS) // MinGW headers return aggregates through a pointer
        D3D12_DESCRIPTOR_HEAP_DESC* STDMETHODCALLTYPE GetDesc(D3D12_DESCRIPTOR_HEAP_DESC* r) override { *r = {}; return r; }
        D3D12_CPU_DESCRIPTOR_HANDLE* STDMETHODCALLTYPE GetCPUDescriptorHandleForHeapStart(D3D12_CPU_DESCRIPTOR_HANDLE* r) override { *r = {}; return r; }
        D3D12_GPU_DESCRIPTOR_HANDLE* STDMETHODCALLTYPE GetGPUDescriptorHandleForHeapStart(D3D12_GPU_DESCRIPTOR_HANDLE* r) override { *r = {}; return r; }
#else
        D3D12_DESCRIPTOR_HEAP_DESC STDMETHODCALLTYPE GetDesc() override { return {}; }
        D3D12_CPU_DESCRIPTOR_HANDLE STDMETHODCALLTYPE GetCPUDescriptorHandleForHeapStart() override { return {}; }
        D3D12_GPU_DESCRIPTOR_HANDLE STDMETHODCALLTYPE GetGPUDescriptorHandleForHeapStart() override { return {}; }
#endif
    };
} // namespace

TEST(PackedSrvHeap, EmptyHeapNeedsNoRenderer)
{
    PackedSrvHeap heap;
    heap.gpu.ptr = 64;
    EXPECT_TRUE(retirePackedHeap(heap, nullptr));
    EXPECT_EQ(heap.gpu.ptr, 0u);
}

TEST(PackedSrvHeap, LiveHeapIsNotFreedWithoutARenderer)
{
    // A bound heap may still be read by a frame in flight: never Reset it on the spot.
    FakeDescriptorHeap fake;
    PackedSrvHeap      heap;
    heap.heap    = &fake;
    heap.gpu.ptr = 64;
    const D3D12_CPU_DESCRIPTOR_HANDLE src{ 1 };
    EXPECT_FALSE(packFromCpuHandles(nullptr, heap, &src, 1, nullptr));
    EXPECT_EQ(heap.heap.Get(), &fake);
    EXPECT_EQ(heap.gpu.ptr, 64u);
    EXPECT_EQ(fake.refs, 2u);
    heap.heap.Reset();
    EXPECT_EQ(fake.refs, 1u);
}

TEST(PackedSrvHeap, LiveHeapIsDeferredToTheRenderer)
{
    FakeDescriptorHeap fake;
    {
        Renderer      renderer{ RendererTestDevice{} };
        PackedSrvHeap heap;
        heap.heap    = &fake;
        heap.gpu.ptr = 64;
        const D3D12_CPU_DESCRIPTOR_HANDLE src{ 1 };
        // Null device fails the pack, but only after the old heap moved to the renderer.
        EXPECT_FALSE(packFromCpuHandles(nullptr, heap, &src, 1, &renderer));
        EXPECT_EQ(heap.heap.Get(), nullptr);
        EXPECT_EQ(heap.gpu.ptr, 0u);
        EXPECT_EQ(fake.refs, 2u);
    }
    EXPECT_EQ(fake.refs, 1u);
}
