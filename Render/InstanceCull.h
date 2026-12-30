#pragma once

#include "Render/CullResourceSet.h"
#include "Render/GpuAllocator.h"
#include "Render/RenderItem.h"

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

    class DescriptorRingHeap;
    using Microsoft::WRL::ComPtr;

    // One built static view. planes[] are the normalized inward frustum.
    struct CullViewDesc
    {
        uint32_t viewIndex     = 0;
        uint32_t batchCount    = 0;
        uint32_t itemCount     = 0;
        uint32_t useDepthBatch = 0;
        float    planes[6][4]{};
    };

    // Compute cull of the static argument buffer on the caller's DIRECT list.
    class InstanceCull
    {
    public:
        bool create(ID3D12Device* device, GpuAllocator& allocator);
        bool isReady() const;
        bool depthSetReady() const;

        // Culls every view while the argument buffer, counters, and indices stay unordered,
        // then transitions arguments to INDIRECT_ARGUMENT and indices to NON_PIXEL_SHADER_RESOURCE.
        // set selects which index and counter buffers this list transitions.
        // ring null keeps the private shader-visible heap (unit tests). Production passes the frame ring,
        // which is already bound on the list, and clears through a one-descriptor frame table.
        bool dispatch(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, D3D12_GPU_VIRTUAL_ADDRESS aabbVA, D3D12_GPU_VIRTUAL_ADDRESS gbufferRecordsVA, D3D12_GPU_VIRTUAL_ADDRESS depthRecordsVA, ID3D12Resource* args, D3D12_RESOURCE_STATES& argState, const CullViewDesc* views, uint32_t viewCount, CullResourceSet set = CullResourceSet::Camera, DescriptorRingHeap* ring = nullptr);

        D3D12_GPU_VIRTUAL_ADDRESS indexAddress(uint32_t frameSlot, uint32_t viewIndex, CullResourceSet set = CullResourceSet::Camera) const;
        ID3D12Resource*           indexResource(uint32_t frameSlot) const;

        // The depth set as graph-declared buffers (the async shadow cull): the caller's pass declares
        // the indices, counters and arguments Uav, so dispatchDepthDeclared changes no resource state
        // and binds no descriptor heap. Per view it zeros the counters (CSClear), compacts and writes
        // the arguments, and records the states the shadow passes leave (indices read) for the legacy
        // dispatch. Needs asyncDepthReady() (the clear pipeline exists).
        bool            asyncDepthReady() const;
        ID3D12Resource* depthIndexResource(uint32_t frameSlot) const;
        ID3D12Resource* depthCounterResource(uint32_t frameSlot) const;
        static uint64_t indexBytes();
        static uint64_t counterBytes();
        bool            dispatchDepthDeclared(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, D3D12_GPU_VIRTUAL_ADDRESS aabbVA, D3D12_GPU_VIRTUAL_ADDRESS gbufferRecordsVA,
                                              D3D12_GPU_VIRTUAL_ADDRESS depthRecordsVA, ID3D12Resource* args, const CullViewDesc* views, uint32_t viewCount);

    private:
        static constexpr uint32_t kFrameSlots = 2;

        bool createShaderVisibleHeap(ID3D12Device* device);
        bool createBuffers(ID3D12Device* device, GpuAllocator& allocator);
        void createDepthSet(ID3D12Device* device, GpuAllocator& allocator);

        ComPtr<ID3D12Device>         m_device;
        ComPtr<ID3D12RootSignature>  m_root;
        ComPtr<ID3D12PipelineState>  m_compact;
        ComPtr<ID3D12PipelineState>  m_argsPso;
        ComPtr<ID3D12DescriptorHeap> m_heap;
        ComPtr<ID3D12DescriptorHeap> m_cpuHeap;
        GpuResource       m_indices[kFrameSlots];
        GpuResource       m_counters[kFrameSlots];
        // m_cpuStart is non-shader-visible. ClearUnorderedAccessViewUint reads that descriptor.
        // m_gpuCpuStart writes the same view into the shader-visible heap bound on the list.
        D3D12_CPU_DESCRIPTOR_HANDLE  m_cpuStart{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_gpuCpuStart{};
        D3D12_GPU_DESCRIPTOR_HANDLE  m_gpuStart{};
        UINT                         m_increment = 0;
        D3D12_RESOURCE_STATES        m_indexState[kFrameSlots] = {
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        };
        ComPtr<ID3D12DescriptorHeap> m_depthHeap;
        ComPtr<ID3D12DescriptorHeap> m_depthCpuHeap;
        GpuResource       m_depthIndices[kFrameSlots];
        GpuResource       m_depthCounters[kFrameSlots];
        D3D12_CPU_DESCRIPTOR_HANDLE  m_depthGpuCpuStart{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_depthCpuStart{};
        D3D12_GPU_DESCRIPTOR_HANDLE  m_depthGpuStart{};
        D3D12_RESOURCE_STATES        m_depthIndexState[kFrameSlots] = {
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        };
        // CSClear: the declared cull's counter clear. Null (logged once) leaves the async cull off.
        ComPtr<ID3D12PipelineState> m_clearPso;
    };

    class Renderer;

    // Skinned cull. Own arguments, indices, and counters. Not the static 4096-wide lists.
    // One view owns stride() indices and stride() batch slots. stride() starts at
    // content/render/skinning.json initialSkinnedPartsPerFrame and grows with SkinnedInstanceBuffer.
    class SkinnedInstanceCull
    {
    public:
        static constexpr uint32_t kFrameSlots = 2;

        SkinnedInstanceCull();
        ~SkinnedInstanceCull();
        SkinnedInstanceCull(const SkinnedInstanceCull&)            = delete;
        SkinnedInstanceCull& operator=(const SkinnedInstanceCull&) = delete;

        bool create(ID3D12Device* device, GpuAllocator& allocator, uint32_t stride);
        bool isReady() const;
        bool depthSetReady() const;
        uint32_t stride() const { return m_stride; }
        // Replaces the sized buffers with ones for `stride` parts per view. The old buffers go to
        // `retireTo` (Renderer::deferRelease); null releases them at once. False keeps the old buffers.
        bool grow(uint32_t stride, Renderer* retireTo);

        bool upload(uint32_t frameSlot, const MeshCullAabb* aabbs, uint32_t aabbCount, const GpuBatchRecord* gbuffer, uint32_t gbufferCount, const GpuBatchRecord* depth, uint32_t depthCount);
        bool dispatch(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, const CullViewDesc* views, uint32_t viewCount, CullResourceSet set = CullResourceSet::Camera, DescriptorRingHeap* ring = nullptr);

        D3D12_GPU_VIRTUAL_ADDRESS indexAddress(uint32_t frameSlot, uint32_t viewIndex, CullResourceSet set = CullResourceSet::Camera) const;
        ID3D12Resource*           indexResource(uint32_t frameSlot) const;
        ID3D12Resource*           argumentResource(uint32_t frameSlot, CullResourceSet set = CullResourceSet::Camera) const;
        ID3D12CommandSignature*   signature() const;
        UINT64                    argumentOffset(uint32_t viewIndex, uint32_t batchIndex) const;

        // The depth set as graph-declared buffers, as InstanceCull's (the arguments are this class's own).
        bool            asyncDepthReady() const;
        ID3D12Resource* depthIndexResource(uint32_t frameSlot) const;
        ID3D12Resource* depthCounterResource(uint32_t frameSlot) const;
        uint64_t indexBytes() const;
        uint64_t counterBytes() const;
        uint64_t argumentBytes() const;
        bool            dispatchDepthDeclared(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, const CullViewDesc* views, uint32_t viewCount);

    private:
        bool createShaderVisibleHeap(ID3D12Device* device);
        bool createBuffers(ID3D12Device* device, GpuAllocator& allocator);
        void createDepthSet(ID3D12Device* device, GpuAllocator& allocator);
        D3D12_GPU_VIRTUAL_ADDRESS slotBase(uint32_t frameSlot) const;

        ComPtr<ID3D12Device>              m_device;
        uint32_t                          m_stride = 0;
        ComPtr<ID3D12RootSignature>       m_root;
        ComPtr<ID3D12PipelineState>       m_compact;
        ComPtr<ID3D12PipelineState>       m_argsPso;
        ComPtr<ID3D12DescriptorHeap>      m_heap;
        ComPtr<ID3D12DescriptorHeap>      m_cpuHeap;
        ComPtr<ID3D12CommandSignature>    m_signature;
        GpuResource            m_indices[kFrameSlots];
        GpuResource            m_counters[kFrameSlots];
        GpuResource            m_args[kFrameSlots];
        GpuResource            m_upload;
        uint8_t*                          m_uploadBytes = nullptr;
        // m_cpuStart is non-shader-visible. ClearUnorderedAccessViewUint reads that descriptor.
        // m_gpuCpuStart writes the same view into the shader-visible heap bound on the list.
        D3D12_CPU_DESCRIPTOR_HANDLE       m_cpuStart{};
        D3D12_CPU_DESCRIPTOR_HANDLE       m_gpuCpuStart{};
        D3D12_GPU_DESCRIPTOR_HANDLE       m_gpuStart{};
        UINT                              m_increment = 0;
        D3D12_RESOURCE_STATES             m_argState[kFrameSlots] = {
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        };
        D3D12_RESOURCE_STATES             m_indexState[kFrameSlots] = {
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        };
        ComPtr<ID3D12DescriptorHeap>      m_depthHeap;
        ComPtr<ID3D12DescriptorHeap>      m_depthCpuHeap;
        GpuResource            m_depthIndices[kFrameSlots];
        GpuResource            m_depthCounters[kFrameSlots];
        GpuResource            m_depthArgs[kFrameSlots];
        D3D12_CPU_DESCRIPTOR_HANDLE       m_depthGpuCpuStart{};
        D3D12_CPU_DESCRIPTOR_HANDLE       m_depthCpuStart{};
        D3D12_GPU_DESCRIPTOR_HANDLE       m_depthGpuStart{};
        D3D12_RESOURCE_STATES             m_depthArgState[kFrameSlots] = {
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        };
        D3D12_RESOURCE_STATES             m_depthIndexState[kFrameSlots] = {
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        };
        ComPtr<ID3D12PipelineState> m_clearPso;
    };

} // namespace Dark
