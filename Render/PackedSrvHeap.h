#pragma once

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

    class Renderer;
    using Microsoft::WRL::ComPtr;

    // Shader-visible CBV_SRV_UAV heap packed from FLAG_NONE CPU sources.
    // Slot indices are explicit so terrain (14 slots, shadow at 13) can share this type.
    struct PackedSrvHeap
    {
        ComPtr<ID3D12DescriptorHeap> heap;
        D3D12_GPU_DESCRIPTOR_HANDLE  gpu{};
        UINT                         shadowSlot = 5; // GpuMaterial last slot; terrain sets 13
        UINT                         splatSlot  = 12;
        UINT                         srvCount   = 5;
        // Last copySplat source. CPU tests inspect this without a device / shader-visible heap.
        D3D12_CPU_DESCRIPTOR_HANDLE  splatCpu{};
    };

    // A live heap may still be bound by a command list in flight: it goes to retire->deferRelease.
    // With no retire, a live heap is left alone and the call fails. heap and gpu are cleared only
    // when the call returns true.
    bool retirePackedHeap(PackedSrvHeap& heap, Renderer* retire);

    // Replaces out.heap through retirePackedHeap, then packs src into a new shader-visible heap.
    bool packFromCpuHandles(ID3D12Device* device, PackedSrvHeap& out, const D3D12_CPU_DESCRIPTOR_HANDLE* src, UINT count, Renderer* retire);
    // copyShadow and copySplat write into a shader-visible heap in place. No submitted work may read
    // the heap: call them on a heap packFromCpuHandles just made, or after Renderer::waitForGpu.
    void copyShadow(ID3D12Device* device, PackedSrvHeap& heap, D3D12_CPU_DESCRIPTOR_HANDLE shadowCpu);
    void copySplat(ID3D12Device* device, PackedSrvHeap& heap, D3D12_CPU_DESCRIPTOR_HANDLE splatCpu);

} // namespace Dark
