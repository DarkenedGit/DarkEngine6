#include "Render/InstanceCull.h"
#include "Render/DescriptorRingHeap.h"
#include "Render/GpuAllocator.h"
#include "Render/EnhancedBarrierEmitter.h"

#include "Core/HrCheck.h"
#include "Core/Log.h"
#include "Render/RenderItem.h"
#include "Render/Renderer.h"
#include "Render/ShaderCompile.h"

#include <cstring>
#include <utility>

namespace Dark
{

    namespace
    {

        constexpr UINT kRootConstants = 0;
        constexpr UINT kRootAabbs     = 1;
        constexpr UINT kRootBatches   = 2;
        constexpr UINT kRootIndices   = 3;
        constexpr UINT kRootCounters  = 4;
        constexpr UINT kRootArgs      = 5;

        struct CullConstants
        {
            float    planes[6][4];
            uint32_t itemCount;
            uint32_t batchCount;
            uint32_t indexBase;
            uint32_t argBase;
            uint32_t counterBase;
            uint32_t useDepthBatch;
            uint32_t pad0;
            uint32_t pad1;
        };
        static_assert(sizeof(CullConstants) == 32 * sizeof(uint32_t), "cull constants");

        bool serializeRoot(const D3D12_ROOT_SIGNATURE_DESC& desc, const char* label, ComPtr<ID3DBlob>& blob)
        {
            ComPtr<ID3DBlob> err;
            if (FailedHr(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err), label))
            {
                if (err)
                    DE_LOG_ERROR(LogCategory::Render, "{}: {}", label, static_cast<const char*>(err->GetBufferPointer()));
                return false;
            }
            return true;
        }

        GpuResource createUpload(GpuAllocator& allocator, UINT64 bytes, const wchar_t* name)
        {
            GpuResource out;
            allocator.createBuffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, name, out);
            return out;
        }

        GpuResource createUavBuffer(GpuAllocator& allocator, UINT64 bytes, D3D12_RESOURCE_STATES state, const wchar_t* name)
        {
            GpuResource out;
            allocator.createBuffer(bytes, D3D12_HEAP_TYPE_DEFAULT, state, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, name, out);
            return out;
        }

        void transitionBuffer(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            if (!cmd || !resource || before == after)
                return;
            recordTransition(cmd, resource, before, after);
        }

        void uavBarrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource)
        {
            if (!cmd || !resource)
                return;
            recordUavBarrier(cmd, resource);
        }

        bool computable(D3D12_RESOURCE_STATES state)
        {
            return state == D3D12_RESOURCE_STATE_COMMON || state == D3D12_RESOURCE_STATE_COPY_DEST || state == D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT || state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }

        bool indexComputable(D3D12_RESOURCE_STATES state)
        {
            return state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS || state == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }

        // The declared cull's counter clear (CSClear) on the cull's root signature. Optional: a
        // failure is logged once per list and leaves the async cull off.
        ComPtr<ID3D12PipelineState> createClearPso(ID3D12Device* device, ID3D12RootSignature* root, const char* what)
        {
            ComPtr<ID3DBlob> clear;
            if (!device || !root || !compileShaderFromContent("shaders/InstanceCull.hlsl", "CSClear", ShaderStage::Compute, clear))
            {
                DE_LOG_WARN(LogCategory::Render, "{}: no counter clear pipeline; the shadow-view cull stays on the graphics queue", what);
                return nullptr;
            }
            D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature = root;
            pso.CS             = { clear->GetBufferPointer(), clear->GetBufferSize() };
            ComPtr<ID3D12PipelineState> out;
            if (FailedHr(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&out)), "CreateComputePipelineState (instance cull clear)"))
            {
                DE_LOG_WARN(LogCategory::Render, "{}: no counter clear pipeline; the shadow-view cull stays on the graphics queue", what);
                return nullptr;
            }
            return out;
        }

        // One declared cull: per view the counter clear, compact and argument dispatches, root views
        // only. The caller's pass declares indices, counters and arguments Uav.
        struct DeclaredCull
        {
            ID3D12RootSignature*      root        = nullptr;
            ID3D12PipelineState*      clear       = nullptr;
            ID3D12PipelineState*      compact     = nullptr;
            ID3D12PipelineState*      argsPso     = nullptr;
            ID3D12Resource*           indices     = nullptr;
            ID3D12Resource*           counters    = nullptr;
            ID3D12Resource*           args        = nullptr;
            D3D12_GPU_VIRTUAL_ADDRESS aabbs       = 0;
            D3D12_GPU_VIRTUAL_ADDRESS gbuffer     = 0;
            D3D12_GPU_VIRTUAL_ADDRESS depth       = 0;
            uint32_t                  indexStride = 0; // indices per view
            uint32_t                  batchStride = 0; // counters and arguments per view
        };

        bool viewRecordable(const CullViewDesc& view, uint32_t batchStride)
        {
            return view.batchCount > 0 && view.batchCount <= batchStride && view.viewIndex < kMaxStaticViews;
        }

        // No legacy transitions: the graph's declared uses and fence order these, and their syncs are illegal on compute (kComputeSyncs).
        bool recordDeclaredCull(ID3D12GraphicsCommandList* cmd, const DeclaredCull& r, const CullViewDesc* views, uint32_t viewCount)
        {
            if (!cmd || !r.root || !r.clear || !r.compact || !r.argsPso || !r.indices || !r.counters || !r.args || !views)
                return false;
            bool any = false;
            for (uint32_t i = 0; i < viewCount; ++i)
                any = any || viewRecordable(views[i], r.batchStride);
            if (!any)
                return false;
            cmd->SetComputeRootSignature(r.root);
            cmd->SetComputeRootShaderResourceView(kRootAabbs, r.aabbs);
            cmd->SetComputeRootUnorderedAccessView(kRootIndices, r.indices->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(kRootCounters, r.counters->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(kRootArgs, r.args->GetGPUVirtualAddress());
            for (uint32_t i = 0; i < viewCount; ++i)
            {
                const CullViewDesc& view = views[i];
                if (!viewRecordable(view, r.batchStride))
                    continue;
                CullConstants constants{};
                std::memcpy(constants.planes, view.planes, sizeof(constants.planes));
                constants.itemCount     = view.itemCount;
                constants.batchCount    = view.batchCount;
                constants.indexBase     = view.viewIndex * r.indexStride;
                constants.argBase       = view.viewIndex * r.batchStride;
                constants.counterBase   = view.viewIndex * r.batchStride;
                constants.useDepthBatch = view.useDepthBatch;
                cmd->SetComputeRoot32BitConstants(kRootConstants, 32, &constants, 0);
                cmd->SetComputeRootShaderResourceView(kRootBatches, view.useDepthBatch != 0 ? r.depth : r.gbuffer);
                cmd->SetPipelineState(r.clear);
                cmd->Dispatch((view.batchCount + 63u) / 64u, 1, 1);
                // CSCompact counts into the zeroed counters.
                uavBarrier(cmd, r.counters);
                cmd->SetPipelineState(r.compact);
                if (view.itemCount > 0)
                    cmd->Dispatch((view.itemCount + 63u) / 64u, 1, 1);
                // The argument pass reads this view's counters.
                uavBarrier(cmd, r.counters);
                cmd->SetPipelineState(r.argsPso);
                cmd->Dispatch((view.batchCount + 63u) / 64u, 1, 1);
            }
            return true;
        }

    } // namespace

    bool InstanceCull::isReady() const
    {
        return m_device && m_root && m_compact && m_argsPso && m_heap && m_indices[0] && m_indices[1] && m_counters[0] && m_counters[1];
    }

    bool InstanceCull::depthSetReady() const
    {
        if (!m_depthHeap || !m_depthCpuHeap || !m_depthIndices[0] || !m_depthIndices[1] || !m_depthCounters[0] || !m_depthCounters[1])
            return false;
        if (m_depthIndices[0].get() == m_indices[0].get() || m_depthIndices[1].get() == m_indices[1].get())
            return false;
        if (m_depthCounters[0].get() == m_counters[0].get() || m_depthCounters[1].get() == m_counters[1].get())
            return false;
        return true;
    }

    void InstanceCull::createDepthSet(ID3D12Device* device, GpuAllocator& allocator)
    {
        m_depthHeap.Reset();
        m_depthCpuHeap.Reset();
        m_depthIndices[0].reset();
        m_depthIndices[1].reset();
        m_depthCounters[0].reset();
        m_depthCounters[1].reset();
        m_clearPso.Reset();
        if (!device)
            return;

        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.NumDescriptors = kFrameSlots * kMaxStaticViews;
        heapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_depthHeap)), "CreateDescriptorHeap (instance cull depth)"))
        {
            m_depthHeap.Reset();
            DE_LOG_WARN(LogCategory::Render, "InstanceCull: depth set unavailable; shadow worker stays on the camera set");
            return;
        }
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_depthCpuHeap)), "CreateDescriptorHeap (instance cull depth CPU)"))
        {
            m_depthHeap.Reset();
            m_depthCpuHeap.Reset();
            DE_LOG_WARN(LogCategory::Render, "InstanceCull: depth set unavailable; shadow worker stays on the camera set");
            return;
        }
        m_depthGpuCpuStart = m_depthHeap->GetCPUDescriptorHandleForHeapStart();
        m_depthCpuStart    = m_depthCpuHeap->GetCPUDescriptorHandleForHeapStart();
        m_depthGpuStart    = m_depthHeap->GetGPUDescriptorHandleForHeapStart();

        const UINT64 indexBytes   = static_cast<UINT64>(kMaxStaticViews) * kMaxStaticItems * sizeof(uint32_t);
        const UINT64 counterBytes = static_cast<UINT64>(kMaxStaticViews) * kMaxBatches * sizeof(uint32_t);
        m_depthIndices[0]  = createUavBuffer(allocator, indexBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListCullIndicesDepth0");
        m_depthIndices[1]  = createUavBuffer(allocator, indexBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListCullIndicesDepth1");
        m_depthCounters[0] = createUavBuffer(allocator, counterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListBatchCountersDepth0");
        m_depthCounters[1] = createUavBuffer(allocator, counterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListBatchCountersDepth1");
        if (!m_depthIndices[0] || !m_depthIndices[1] || !m_depthCounters[0] || !m_depthCounters[1]
            || m_depthIndices[0].get() == m_indices[0].get() || m_depthCounters[0].get() == m_counters[0].get())
        {
            m_depthHeap.Reset();
            m_depthCpuHeap.Reset();
            m_depthIndices[0].reset();
            m_depthIndices[1].reset();
            m_depthCounters[0].reset();
            m_depthCounters[1].reset();
            DE_LOG_WARN(LogCategory::Render, "InstanceCull: depth set unavailable; shadow worker stays on the camera set");
            return;
        }
        m_depthIndexState[0] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_depthIndexState[1] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_clearPso           = createClearPso(device, m_root.Get(), "InstanceCull");
    }

    bool InstanceCull::createShaderVisibleHeap(ID3D12Device* device)
    {
        // ClearUnorderedAccessViewUint reads a CPU descriptor and clears through a GPU one.
        // The CPU handle must be non-shader-visible. The GPU handle must sit in the heap bound on this list.
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.NumDescriptors = kFrameSlots * kMaxStaticViews;
        heapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_heap)), "CreateDescriptorHeap (instance cull)"))
            return false;
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_cpuHeap)), "CreateDescriptorHeap (instance cull CPU)"))
            return false;
        m_increment   = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        m_gpuCpuStart = m_heap->GetCPUDescriptorHandleForHeapStart();
        m_cpuStart    = m_cpuHeap->GetCPUDescriptorHandleForHeapStart();
        m_gpuStart    = m_heap->GetGPUDescriptorHandleForHeapStart();
        return true;
    }

    bool InstanceCull::createBuffers(ID3D12Device* device, GpuAllocator& allocator)
    {
        (void)device;
        const UINT64 indexBytes   = static_cast<UINT64>(kMaxStaticViews) * kMaxStaticItems * sizeof(uint32_t);
        const UINT64 counterBytes = static_cast<UINT64>(kMaxStaticViews) * kMaxBatches * sizeof(uint32_t);
        m_indices[0]              = createUavBuffer(allocator, indexBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListCullIndices0");
        m_indices[1]              = createUavBuffer(allocator, indexBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListCullIndices1");
        m_counters[0]             = createUavBuffer(allocator, counterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListBatchCounters0");
        m_counters[1]             = createUavBuffer(allocator, counterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"DrawListBatchCounters1");
        if (!m_indices[0] || !m_indices[1] || !m_counters[0] || !m_counters[1])
            return false;
        m_indexState[0] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_indexState[1] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        return true;
    }

    bool InstanceCull::create(ID3D12Device* device, GpuAllocator& allocator)
    {
        m_device.Reset();
        m_root.Reset();
        m_compact.Reset();
        m_argsPso.Reset();
        m_heap.Reset();
        m_cpuHeap.Reset();
        m_indices[0].reset();
        m_indices[1].reset();
        m_counters[0].reset();
        m_counters[1].reset();
        m_depthHeap.Reset();
        m_depthCpuHeap.Reset();
        m_depthIndices[0].reset();
        m_depthIndices[1].reset();
        m_depthCounters[0].reset();
        m_depthCounters[1].reset();
        if (!device)
            return false;
        static_assert(Renderer::kFrameCount == kFrameSlots, "cull frame slots");

        D3D12_ROOT_PARAMETER params[6]{};
        params[kRootConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[kRootConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootConstants].Constants.ShaderRegister = 0;
        params[kRootConstants].Constants.RegisterSpace  = 0;
        params[kRootConstants].Constants.Num32BitValues = 32;

        params[kRootAabbs].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRootAabbs].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootAabbs].Descriptor.ShaderRegister = 0;
        params[kRootAabbs].Descriptor.RegisterSpace  = 0;

        params[kRootBatches].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRootBatches].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootBatches].Descriptor.ShaderRegister = 1;
        params[kRootBatches].Descriptor.RegisterSpace  = 0;

        params[kRootIndices].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[kRootIndices].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootIndices].Descriptor.ShaderRegister = 0;
        params[kRootIndices].Descriptor.RegisterSpace  = 0;

        params[kRootCounters].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[kRootCounters].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootCounters].Descriptor.ShaderRegister = 1;
        params[kRootCounters].Descriptor.RegisterSpace  = 0;

        params[kRootArgs].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[kRootArgs].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootArgs].Descriptor.ShaderRegister = 2;
        params[kRootArgs].Descriptor.RegisterSpace  = 0;

        D3D12_ROOT_SIGNATURE_DESC rootDesc{};
        rootDesc.NumParameters = 6;
        rootDesc.pParameters   = params;

        ComPtr<ID3DBlob> rsBlob;
        if (!serializeRoot(rootDesc, "D3D12SerializeRootSignature (instance cull)", rsBlob))
            return false;
        if (FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&m_root)), "CreateRootSignature (instance cull)"))
            return false;

        ComPtr<ID3DBlob> compact;
        ComPtr<ID3DBlob> args;
        if (!compileShaderFromContent("shaders/InstanceCull.hlsl", "CSCompact", ShaderStage::Compute, compact) || !compileShaderFromContent("shaders/InstanceCull.hlsl", "CSArgs", ShaderStage::Compute, args))
            return false;

        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = m_root.Get();
        pso.CS             = { compact->GetBufferPointer(), compact->GetBufferSize() };
        if (FailedHr(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&m_compact)), "CreateComputePipelineState (instance cull compact)"))
            return false;
        pso.CS = { args->GetBufferPointer(), args->GetBufferSize() };
        if (FailedHr(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&m_argsPso)), "CreateComputePipelineState (instance cull args)"))
            return false;

        if (!createShaderVisibleHeap(device) || !createBuffers(device, allocator))
            return false;

        createDepthSet(device, allocator);
        m_device = device;
        return true;
    }

    D3D12_GPU_VIRTUAL_ADDRESS InstanceCull::indexAddress(uint32_t frameSlot, uint32_t viewIndex, CullResourceSet set) const
    {
        if (frameSlot >= kFrameSlots || viewIndex >= kMaxStaticViews)
            return 0;
        if (set == CullResourceSet::Depth && !depthSetReady())
            return 0;
        ID3D12Resource* indices = (set == CullResourceSet::Depth) ? m_depthIndices[frameSlot].get() : m_indices[frameSlot].get();
        if (!indices)
            return 0;
        return indices->GetGPUVirtualAddress() + static_cast<UINT64>(viewIndex) * kMaxStaticItems * sizeof(uint32_t);
    }

    ID3D12Resource* InstanceCull::indexResource(uint32_t frameSlot) const
    {
        if (frameSlot >= kFrameSlots)
            return nullptr;
        return m_indices[frameSlot].get();
    }

    bool InstanceCull::asyncDepthReady() const
    {
        return isReady() && depthSetReady() && m_clearPso != nullptr;
    }

    ID3D12Resource* InstanceCull::depthIndexResource(uint32_t frameSlot) const
    {
        return frameSlot < kFrameSlots ? m_depthIndices[frameSlot].get() : nullptr;
    }

    ID3D12Resource* InstanceCull::depthCounterResource(uint32_t frameSlot) const
    {
        return frameSlot < kFrameSlots ? m_depthCounters[frameSlot].get() : nullptr;
    }

    uint64_t InstanceCull::indexBytes()
    {
        return static_cast<uint64_t>(kMaxStaticViews) * kMaxStaticItems * sizeof(uint32_t);
    }

    uint64_t InstanceCull::counterBytes()
    {
        return static_cast<uint64_t>(kMaxStaticViews) * kMaxBatches * sizeof(uint32_t);
    }

    bool InstanceCull::dispatchDepthDeclared(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, D3D12_GPU_VIRTUAL_ADDRESS aabbVA, D3D12_GPU_VIRTUAL_ADDRESS gbufferRecordsVA,
                                             D3D12_GPU_VIRTUAL_ADDRESS depthRecordsVA, ID3D12Resource* args, const CullViewDesc* views, uint32_t viewCount)
    {
        if (!asyncDepthReady() || frameSlot >= kFrameSlots)
            return false;
        DeclaredCull r;
        r.root        = m_root.Get();
        r.clear       = m_clearPso.Get();
        r.compact     = m_compact.Get();
        r.argsPso     = m_argsPso.Get();
        r.indices     = m_depthIndices[frameSlot].get();
        r.counters    = m_depthCounters[frameSlot].get();
        r.args        = args;
        r.aabbs       = aabbVA;
        r.gbuffer     = gbufferRecordsVA;
        r.depth       = depthRecordsVA;
        r.indexStride = kMaxStaticItems;
        r.batchStride = kMaxBatches;
        if (!recordDeclaredCull(cmd, r, views, viewCount))
            return false;
        // The legacy depth dispatch starts from the state the shadow passes left: their declared read.
        m_depthIndexState[frameSlot] = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        return true;
    }

    bool InstanceCull::dispatch(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, D3D12_GPU_VIRTUAL_ADDRESS aabbVA, D3D12_GPU_VIRTUAL_ADDRESS gbufferRecordsVA, D3D12_GPU_VIRTUAL_ADDRESS depthRecordsVA, ID3D12Resource* args, D3D12_RESOURCE_STATES& argState, const CullViewDesc* views, uint32_t viewCount, CullResourceSet set, DescriptorRingHeap* ring)
    {
        if (!cmd || !isReady() || !args || !views || viewCount == 0 || frameSlot >= kFrameSlots)
            return false;
        if (set == CullResourceSet::Depth && !depthSetReady())
            return false;

        bool any = false;
        for (uint32_t i = 0; i < viewCount; ++i)
        {
            if (views[i].batchCount > 0 && views[i].batchCount <= kMaxBatches && views[i].viewIndex < kMaxStaticViews)
                any = true;
        }
        if (!any)
            return false;

        const bool depth = set == CullResourceSet::Depth;
        D3D12_RESOURCE_STATES& indexState = (depth ? m_depthIndexState : m_indexState)[frameSlot];
        const D3D12_RESOURCE_STATES indexBefore = indexState;
        if (!computable(argState) || !indexComputable(indexBefore))
        {
            static bool logged = false;
            if (!logged)
            {
                logged = true;
                DE_LOG_ERROR(LogCategory::Render, "DrawList: instance cull skipped; buffer state is not a compute source");
            }
            return false;
        }

        ID3D12Resource* indices  = (depth ? m_depthIndices[frameSlot] : m_indices[frameSlot]).get();
        ID3D12Resource* counters = (depth ? m_depthCounters[frameSlot] : m_counters[frameSlot]).get();
        if (!indices || !counters)
            return false;
        if (argState != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        {
            transitionBuffer(cmd, args, argState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            argState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        if (indexBefore != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        {
            transitionBuffer(cmd, indices, indexBefore, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            indexState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE gpuCpuStart = depth ? m_depthGpuCpuStart : m_gpuCpuStart;
        D3D12_CPU_DESCRIPTOR_HANDLE cpuStart    = depth ? m_depthCpuStart : m_cpuStart;
        D3D12_GPU_DESCRIPTOR_HANDLE gpuStart    = depth ? m_depthGpuStart : m_gpuStart;
        if (!ring)
        {
            ID3D12DescriptorHeap* heap    = depth ? m_depthHeap.Get() : m_heap.Get();
            ID3D12DescriptorHeap* heaps[] = { heap };
            cmd->SetDescriptorHeaps(1, heaps);
        }
        cmd->SetComputeRootSignature(m_root.Get());
        cmd->SetComputeRootShaderResourceView(kRootAabbs, aabbVA);
        cmd->SetComputeRootUnorderedAccessView(kRootIndices, indices->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(kRootCounters, counters->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(kRootArgs, args->GetGPUVirtualAddress());

        for (uint32_t i = 0; i < viewCount; ++i)
        {
            const CullViewDesc& view = views[i];
            if (view.batchCount == 0 || view.batchCount > kMaxBatches || view.viewIndex >= kMaxStaticViews)
                continue;

            const UINT descriptor = frameSlot * kMaxStaticViews + view.viewIndex;
            D3D12_CPU_DESCRIPTOR_HANDLE gpuCpu = gpuCpuStart;
            D3D12_CPU_DESCRIPTOR_HANDLE cpu    = cpuStart;
            D3D12_GPU_DESCRIPTOR_HANDLE gpu    = gpuStart;
            gpuCpu.ptr += static_cast<SIZE_T>(descriptor) * m_increment;
            cpu.ptr += static_cast<SIZE_T>(descriptor) * m_increment;
            gpu.ptr += static_cast<UINT64>(descriptor) * m_increment;

            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format                      = DXGI_FORMAT_R32_UINT;
            uav.ViewDimension               = D3D12_UAV_DIMENSION_BUFFER;
            uav.Buffer.FirstElement         = static_cast<UINT64>(view.viewIndex) * kMaxBatches;
            uav.Buffer.NumElements          = view.batchCount;
            m_device->CreateUnorderedAccessView(counters, nullptr, &uav, cpu);
            D3D12_GPU_DESCRIPTOR_HANDLE clearGpu = gpu;
            if (ring)
            {
                clearGpu = ring->frameTable(&cpu, 1);
                if (clearGpu.ptr == 0)
                    continue;
            }
            else
                m_device->CreateUnorderedAccessView(counters, nullptr, &uav, gpuCpu);

            const UINT zeros[4] = { 0, 0, 0, 0 };
            cmd->ClearUnorderedAccessViewUint(clearGpu, cpu, counters, zeros, 0, nullptr);
            uavBarrier(cmd, counters);

            CullConstants constants{};
            for (int plane = 0; plane < 6; ++plane)
            {
                constants.planes[plane][0] = view.planes[plane][0];
                constants.planes[plane][1] = view.planes[plane][1];
                constants.planes[plane][2] = view.planes[plane][2];
                constants.planes[plane][3] = view.planes[plane][3];
            }
            constants.itemCount     = view.itemCount;
            constants.batchCount    = view.batchCount;
            constants.indexBase     = view.viewIndex * kMaxStaticItems;
            constants.argBase       = view.viewIndex * kMaxBatches;
            constants.counterBase   = view.viewIndex * kMaxBatches;
            constants.useDepthBatch = view.useDepthBatch;
            cmd->SetComputeRoot32BitConstants(kRootConstants, 32, &constants, 0);
            const D3D12_GPU_VIRTUAL_ADDRESS records = view.useDepthBatch != 0 ? depthRecordsVA : gbufferRecordsVA;
            cmd->SetComputeRootShaderResourceView(kRootBatches, records);

            cmd->SetPipelineState(m_compact.Get());
            if (view.itemCount > 0)
            {
                const UINT groups = (view.itemCount + 63u) / 64u;
                cmd->Dispatch(groups, 1, 1);
            }
            uavBarrier(cmd, counters);

            cmd->SetPipelineState(m_argsPso.Get());
            const UINT argGroups = (view.batchCount + 63u) / 64u;
            cmd->Dispatch(argGroups, 1, 1);
            // Pass 3 reads this view's counters. The next clear writes the same buffer.
            uavBarrier(cmd, counters);
        }

        {
            EnhancedBarrierList done(cmd);
            done.uav(args, Rg::ResourceKind::Buffer);
            done.uav(indices, Rg::ResourceKind::Buffer);
        }
        transitionBuffer(cmd, args, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        transitionBuffer(cmd, indices, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        argState   = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
        indexState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        return true;
    }

    namespace
    {
        UINT64 skinnedAabbBytes(uint32_t stride)
        {
            return static_cast<UINT64>(stride) * sizeof(MeshCullAabb);
        }
        UINT64 skinnedRecordBytes(uint32_t stride)
        {
            return static_cast<UINT64>(stride) * sizeof(GpuBatchRecord);
        }
        UINT64 skinnedSlotBytes(uint32_t stride)
        {
            return skinnedAabbBytes(stride) + 2u * skinnedRecordBytes(stride);
        }

        // The buffers whose size follows the stride. Growth builds a new set, then swaps.
        struct SkinnedCullBuffers
        {
            GpuResource indices[SkinnedInstanceCull::kFrameSlots];
            GpuResource counters[SkinnedInstanceCull::kFrameSlots];
            GpuResource args[SkinnedInstanceCull::kFrameSlots];
        };

        bool createCullSet(GpuAllocator& allocator, uint32_t stride, SkinnedCullBuffers& out, const wchar_t* const names[6])
        {
            const UINT64 indexBytes   = static_cast<UINT64>(kMaxStaticViews) * stride * sizeof(uint32_t);
            const UINT64 counterBytes = static_cast<UINT64>(kMaxStaticViews) * stride * sizeof(uint32_t);
            const UINT64 argBytes     = static_cast<UINT64>(kMaxStaticViews) * stride * sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
            out.indices[0]  = createUavBuffer(allocator, indexBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, names[0]);
            out.indices[1]  = createUavBuffer(allocator, indexBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, names[1]);
            out.counters[0] = createUavBuffer(allocator, counterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, names[2]);
            out.counters[1] = createUavBuffer(allocator, counterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, names[3]);
            out.args[0]     = createUavBuffer(allocator, argBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, names[4]);
            out.args[1]     = createUavBuffer(allocator, argBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, names[5]);
            return out.indices[0] && out.indices[1] && out.counters[0] && out.counters[1] && out.args[0] && out.args[1];
        }

        constexpr const wchar_t* kCameraSetNames[6] = {
            L"DE.Skinned.CullIndices0", L"DE.Skinned.CullIndices1", L"DE.Skinned.CullCounters0",
            L"DE.Skinned.CullCounters1", L"DE.Skinned.CullArgs0", L"DE.Skinned.CullArgs1",
        };
        constexpr const wchar_t* kDepthSetNames[6] = {
            L"DE.Skinned.CullIndicesDepth0", L"DE.Skinned.CullIndicesDepth1", L"DE.Skinned.CullCountersDepth0",
            L"DE.Skinned.CullCountersDepth1", L"DE.Skinned.CullArgsDepth0", L"DE.Skinned.CullArgsDepth1",
        };
    }

    SkinnedInstanceCull::SkinnedInstanceCull() = default;

    SkinnedInstanceCull::~SkinnedInstanceCull()
    {
        if (m_upload && m_uploadBytes)
            m_upload->Unmap(0, nullptr);
        m_uploadBytes = nullptr;
    }

    bool SkinnedInstanceCull::isReady() const
    {
        return m_device && m_root && m_compact && m_argsPso && m_heap && m_signature && m_uploadBytes
            && m_indices[0] && m_indices[1] && m_counters[0] && m_counters[1] && m_args[0] && m_args[1];
    }

    bool SkinnedInstanceCull::depthSetReady() const
    {
        if (!m_depthHeap || !m_depthCpuHeap)
            return false;
        for (uint32_t slot = 0; slot < kFrameSlots; ++slot)
        {
            if (!m_depthIndices[slot] || !m_depthCounters[slot] || !m_depthArgs[slot])
                return false;
            if (m_depthIndices[slot].get() == m_indices[slot].get() || m_depthArgs[slot].get() == m_args[slot].get())
                return false;
            if (m_depthCounters[slot].get() == m_counters[slot].get())
                return false;
        }
        return true;
    }

    void SkinnedInstanceCull::createDepthSet(ID3D12Device* device, GpuAllocator& allocator)
    {
        m_depthHeap.Reset();
        m_depthCpuHeap.Reset();
        m_depthIndices[0].reset();
        m_depthIndices[1].reset();
        m_depthCounters[0].reset();
        m_depthCounters[1].reset();
        m_depthArgs[0].reset();
        m_depthArgs[1].reset();
        m_clearPso.Reset();
        if (!device)
            return;

        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.NumDescriptors = kFrameSlots * kMaxStaticViews;
        heapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_depthHeap)), "CreateDescriptorHeap (skinned cull depth)"))
        {
            m_depthHeap.Reset();
            DE_LOG_WARN(LogCategory::Render, "SkinnedInstanceCull: depth set unavailable; shadow worker stays on the camera set");
            return;
        }
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_depthCpuHeap)), "CreateDescriptorHeap (skinned cull depth CPU)"))
        {
            m_depthHeap.Reset();
            m_depthCpuHeap.Reset();
            DE_LOG_WARN(LogCategory::Render, "SkinnedInstanceCull: depth set unavailable; shadow worker stays on the camera set");
            return;
        }
        m_depthGpuCpuStart = m_depthHeap->GetCPUDescriptorHandleForHeapStart();
        m_depthCpuStart    = m_depthCpuHeap->GetCPUDescriptorHandleForHeapStart();
        m_depthGpuStart    = m_depthHeap->GetGPUDescriptorHandleForHeapStart();

        SkinnedCullBuffers depth;
        if (createCullSet(allocator, m_stride, depth, kDepthSetNames))
        {
            for (uint32_t slot = 0; slot < kFrameSlots; ++slot)
            {
                m_depthIndices[slot]  = std::move(depth.indices[slot]);
                m_depthCounters[slot] = std::move(depth.counters[slot]);
                m_depthArgs[slot]     = std::move(depth.args[slot]);
            }
        }
        if (!depthSetReady())
        {
            m_depthHeap.Reset();
            m_depthCpuHeap.Reset();
            m_depthIndices[0].reset();
            m_depthIndices[1].reset();
            m_depthCounters[0].reset();
            m_depthCounters[1].reset();
            m_depthArgs[0].reset();
            m_depthArgs[1].reset();
            DE_LOG_WARN(LogCategory::Render, "SkinnedInstanceCull: depth set unavailable; shadow worker stays on the camera set");
            return;
        }
        m_depthArgState[0]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_depthArgState[1]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_depthIndexState[0] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_depthIndexState[1] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_clearPso           = createClearPso(device, m_root.Get(), "SkinnedInstanceCull");
    }

    bool SkinnedInstanceCull::createShaderVisibleHeap(ID3D12Device* device)
    {
        // Same split as the static cull: the clear reads a non-shader-visible CPU descriptor.
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.NumDescriptors = kFrameSlots * kMaxStaticViews;
        heapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_heap)), "CreateDescriptorHeap (skinned cull)"))
            return false;
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_cpuHeap)), "CreateDescriptorHeap (skinned cull CPU)"))
            return false;
        m_increment   = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        m_gpuCpuStart = m_heap->GetCPUDescriptorHandleForHeapStart();
        m_cpuStart    = m_cpuHeap->GetCPUDescriptorHandleForHeapStart();
        m_gpuStart    = m_heap->GetGPUDescriptorHandleForHeapStart();
        return true;
    }


    bool SkinnedInstanceCull::createBuffers(ID3D12Device* device, GpuAllocator& allocator)
    {
        (void)device;
        SkinnedCullBuffers camera;
        if (!createCullSet(allocator, m_stride, camera, kCameraSetNames))
            return false;
        for (uint32_t slot = 0; slot < kFrameSlots; ++slot)
        {
            m_indices[slot]  = std::move(camera.indices[slot]);
            m_counters[slot] = std::move(camera.counters[slot]);
            m_args[slot]     = std::move(camera.args[slot]);
        }
        m_upload = createUpload(allocator, skinnedSlotBytes(m_stride) * kFrameSlots, L"DE.Skinned.CullUpload");
        if (!m_indices[0] || !m_indices[1] || !m_counters[0] || !m_counters[1] || !m_args[0] || !m_args[1] || !m_upload)
            return false;
        if (FailedHr(m_upload->Map(0, nullptr, reinterpret_cast<void**>(&m_uploadBytes)), "Map skinned cull upload"))
        {
            m_uploadBytes = nullptr;
            m_upload.reset();
            return false;
        }
        m_argState[0]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_argState[1]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_indexState[0] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        m_indexState[1] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        return true;
    }

    bool SkinnedInstanceCull::create(ID3D12Device* device, GpuAllocator& allocator, uint32_t stride)
    {
        m_stride = stride;
        m_device.Reset();
        m_root.Reset();
        m_compact.Reset();
        m_argsPso.Reset();
        m_heap.Reset();
        m_cpuHeap.Reset();
        m_signature.Reset();
        m_indices[0].reset();
        m_indices[1].reset();
        m_counters[0].reset();
        m_counters[1].reset();
        m_args[0].reset();
        m_args[1].reset();
        m_depthHeap.Reset();
        m_depthCpuHeap.Reset();
        m_depthIndices[0].reset();
        m_depthIndices[1].reset();
        m_depthCounters[0].reset();
        m_depthCounters[1].reset();
        m_depthArgs[0].reset();
        m_depthArgs[1].reset();
        if (m_upload && m_uploadBytes)
            m_upload->Unmap(0, nullptr);
        m_uploadBytes = nullptr;
        m_upload.reset();
        if (!device)
            return false;
        static_assert(Renderer::kFrameCount == kFrameSlots, "skinned cull frame slots");

        D3D12_INDIRECT_ARGUMENT_DESC argument{};
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        D3D12_COMMAND_SIGNATURE_DESC signature{};
        signature.ByteStride       = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
        signature.NumArgumentDescs = 1;
        signature.pArgumentDescs   = &argument;
        if (FailedHr(device->CreateCommandSignature(&signature, nullptr, IID_PPV_ARGS(&m_signature)), "CreateCommandSignature (skinned cull)"))
            return false;
        m_signature->SetName(L"DE.Skinned.CommandSignature");

        D3D12_ROOT_PARAMETER params[6]{};
        params[kRootConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[kRootConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootConstants].Constants.ShaderRegister = 0;
        params[kRootConstants].Constants.RegisterSpace  = 0;
        params[kRootConstants].Constants.Num32BitValues = 32;

        params[kRootAabbs].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRootAabbs].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootAabbs].Descriptor.ShaderRegister = 0;
        params[kRootAabbs].Descriptor.RegisterSpace  = 0;

        params[kRootBatches].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRootBatches].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootBatches].Descriptor.ShaderRegister = 1;
        params[kRootBatches].Descriptor.RegisterSpace  = 0;

        params[kRootIndices].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[kRootIndices].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootIndices].Descriptor.ShaderRegister = 0;
        params[kRootIndices].Descriptor.RegisterSpace  = 0;

        params[kRootCounters].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[kRootCounters].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootCounters].Descriptor.ShaderRegister = 1;
        params[kRootCounters].Descriptor.RegisterSpace  = 0;

        params[kRootArgs].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[kRootArgs].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootArgs].Descriptor.ShaderRegister = 2;
        params[kRootArgs].Descriptor.RegisterSpace  = 0;

        D3D12_ROOT_SIGNATURE_DESC rootDesc{};
        rootDesc.NumParameters = 6;
        rootDesc.pParameters   = params;

        ComPtr<ID3DBlob> rsBlob;
        if (!serializeRoot(rootDesc, "D3D12SerializeRootSignature (skinned cull)", rsBlob))
            return false;
        if (FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&m_root)), "CreateRootSignature (skinned cull)"))
            return false;

        ComPtr<ID3DBlob> compact;
        ComPtr<ID3DBlob> args;
        if (!compileShaderFromContent("shaders/InstanceCull.hlsl", "CSCompact", ShaderStage::Compute, compact) || !compileShaderFromContent("shaders/InstanceCull.hlsl", "CSArgs", ShaderStage::Compute, args))
            return false;

        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = m_root.Get();
        pso.CS             = { compact->GetBufferPointer(), compact->GetBufferSize() };
        if (FailedHr(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&m_compact)), "CreateComputePipelineState (skinned cull compact)"))
            return false;
        pso.CS = { args->GetBufferPointer(), args->GetBufferSize() };
        if (FailedHr(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&m_argsPso)), "CreateComputePipelineState (skinned cull args)"))
            return false;

        if (!createShaderVisibleHeap(device) || !createBuffers(device, allocator))
            return false;

        createDepthSet(device, allocator);
        m_device = device;
        return true;
    }

    bool SkinnedInstanceCull::grow(uint32_t stride, Renderer* retireTo)
    {
        if (stride <= m_stride)
            return true;
        ID3D12Device* device = m_device.Get();
        GpuAllocator* allocator = retireTo ? retireTo->gpuAllocator() : GpuAllocator::fromDevice(device);
        if (!device || !allocator)
            return false;

        SkinnedCullBuffers camera;
        if (!createCullSet(*allocator, stride, camera, kCameraSetNames))
            return false;
        GpuResource upload = createUpload(*allocator, skinnedSlotBytes(stride) * kFrameSlots, L"DE.Skinned.CullUpload");
        uint8_t*    uploadBytes = nullptr;
        if (!upload || FailedHr(upload->Map(0, nullptr, reinterpret_cast<void**>(&uploadBytes)), "Map skinned cull upload"))
            return false;

        // The depth set is optional; grow it only when it exists.
        const bool         hadDepth = depthSetReady();
        SkinnedCullBuffers depth;
        if (hadDepth && !createCullSet(*allocator, stride, depth, kDepthSetNames))
        {
            upload->Unmap(0, nullptr);
            return false;
        }

        // The old buffers may still be read by in-flight frames. deferRelease holds the allocation
        // until the graphics fence passes this frame's signal.
        const auto releaseOld = [&](GpuResource& old) {
            if (!old)
                return;
            if (retireTo)
                retireTo->deferRelease(std::move(old));
            else
                old.reset();
        };
        for (uint32_t slot = 0; slot < kFrameSlots; ++slot)
        {
            releaseOld(m_indices[slot]);
            releaseOld(m_counters[slot]);
            releaseOld(m_args[slot]);
            m_indices[slot]  = std::move(camera.indices[slot]);
            m_counters[slot] = std::move(camera.counters[slot]);
            m_args[slot]     = std::move(camera.args[slot]);
            m_argState[slot]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            m_indexState[slot] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            if (hadDepth)
            {
                releaseOld(m_depthIndices[slot]);
                releaseOld(m_depthCounters[slot]);
                releaseOld(m_depthArgs[slot]);
                m_depthIndices[slot]  = std::move(depth.indices[slot]);
                m_depthCounters[slot] = std::move(depth.counters[slot]);
                m_depthArgs[slot]     = std::move(depth.args[slot]);
                m_depthArgState[slot]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                m_depthIndexState[slot] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            }
        }
        if (!retireTo && m_upload && m_uploadBytes)
            m_upload->Unmap(0, nullptr);
        releaseOld(m_upload);
        m_upload      = std::move(upload);
        m_uploadBytes = uploadBytes;
        m_stride      = stride;
        return true;
    }

    D3D12_GPU_VIRTUAL_ADDRESS SkinnedInstanceCull::slotBase(uint32_t frameSlot) const
    {
        if (!m_upload || frameSlot >= kFrameSlots)
            return 0;
        return m_upload->GetGPUVirtualAddress() + static_cast<UINT64>(frameSlot) * skinnedSlotBytes(m_stride);
    }

    bool SkinnedInstanceCull::upload(uint32_t frameSlot, const MeshCullAabb* aabbs, uint32_t aabbCount,
        const GpuBatchRecord* gbuffer, uint32_t gbufferCount, const GpuBatchRecord* depth, uint32_t depthCount)
    {
        if (!m_uploadBytes || frameSlot >= kFrameSlots)
            return false;
        if (aabbCount > m_stride || gbufferCount > m_stride || depthCount > m_stride)
            return false;
        if ((aabbCount > 0 && !aabbs) || (gbufferCount > 0 && !gbuffer) || (depthCount > 0 && !depth))
            return false;

        uint8_t* base = m_uploadBytes + static_cast<size_t>(frameSlot) * static_cast<size_t>(skinnedSlotBytes(m_stride));
        if (aabbCount > 0)
            std::memcpy(base, aabbs, sizeof(MeshCullAabb) * aabbCount);
        if (gbufferCount > 0)
            std::memcpy(base + skinnedAabbBytes(m_stride), gbuffer, sizeof(GpuBatchRecord) * gbufferCount);
        if (depthCount > 0)
            std::memcpy(base + skinnedAabbBytes(m_stride) + skinnedRecordBytes(m_stride), depth, sizeof(GpuBatchRecord) * depthCount);
        return true;
    }

    D3D12_GPU_VIRTUAL_ADDRESS SkinnedInstanceCull::indexAddress(uint32_t frameSlot, uint32_t viewIndex, CullResourceSet set) const
    {
        if (frameSlot >= kFrameSlots || viewIndex >= kMaxStaticViews)
            return 0;
        if (set == CullResourceSet::Depth && !depthSetReady())
            return 0;
        ID3D12Resource* indices = (set == CullResourceSet::Depth) ? m_depthIndices[frameSlot].get() : m_indices[frameSlot].get();
        if (!indices)
            return 0;
        return indices->GetGPUVirtualAddress() + static_cast<UINT64>(viewIndex) * m_stride * sizeof(uint32_t);
    }

    ID3D12Resource* SkinnedInstanceCull::indexResource(uint32_t frameSlot) const
    {
        if (frameSlot >= kFrameSlots)
            return nullptr;
        return m_indices[frameSlot].get();
    }

    ID3D12Resource* SkinnedInstanceCull::argumentResource(uint32_t frameSlot, CullResourceSet set) const
    {
        if (frameSlot >= kFrameSlots)
            return nullptr;
        if (set == CullResourceSet::Depth)
            return m_depthArgs[frameSlot].get();
        return m_args[frameSlot].get();
    }

    ID3D12CommandSignature* SkinnedInstanceCull::signature() const
    {
        return m_signature.Get();
    }

    UINT64 SkinnedInstanceCull::argumentOffset(uint32_t viewIndex, uint32_t batchIndex) const
    {
        return (static_cast<UINT64>(viewIndex) * m_stride + batchIndex) * sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
    }

    bool SkinnedInstanceCull::asyncDepthReady() const
    {
        return isReady() && depthSetReady() && m_clearPso != nullptr;
    }

    ID3D12Resource* SkinnedInstanceCull::depthIndexResource(uint32_t frameSlot) const
    {
        return frameSlot < kFrameSlots ? m_depthIndices[frameSlot].get() : nullptr;
    }

    ID3D12Resource* SkinnedInstanceCull::depthCounterResource(uint32_t frameSlot) const
    {
        return frameSlot < kFrameSlots ? m_depthCounters[frameSlot].get() : nullptr;
    }

    uint64_t SkinnedInstanceCull::indexBytes() const
    {
        return static_cast<uint64_t>(kMaxStaticViews) * m_stride * sizeof(uint32_t);
    }

    uint64_t SkinnedInstanceCull::counterBytes() const
    {
        return static_cast<uint64_t>(kMaxStaticViews) * m_stride * sizeof(uint32_t);
    }

    uint64_t SkinnedInstanceCull::argumentBytes() const
    {
        return static_cast<uint64_t>(kMaxStaticViews) * m_stride * sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
    }

    bool SkinnedInstanceCull::dispatchDepthDeclared(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, const CullViewDesc* views, uint32_t viewCount)
    {
        if (!asyncDepthReady() || frameSlot >= kFrameSlots)
            return false;
        const D3D12_GPU_VIRTUAL_ADDRESS base = slotBase(frameSlot);
        if (base == 0)
            return false;
        DeclaredCull r;
        r.root        = m_root.Get();
        r.clear       = m_clearPso.Get();
        r.compact     = m_compact.Get();
        r.argsPso     = m_argsPso.Get();
        r.indices     = m_depthIndices[frameSlot].get();
        r.counters    = m_depthCounters[frameSlot].get();
        r.args        = m_depthArgs[frameSlot].get();
        r.aabbs       = base;
        r.gbuffer     = base + skinnedAabbBytes(m_stride);
        r.depth       = base + skinnedAabbBytes(m_stride) + skinnedRecordBytes(m_stride);
        r.indexStride = m_stride;
        r.batchStride = m_stride;
        if (!recordDeclaredCull(cmd, r, views, viewCount))
            return false;
        // The legacy depth dispatch starts from the states the shadow passes left: their declared reads.
        m_depthArgState[frameSlot]   = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
        m_depthIndexState[frameSlot] = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        return true;
    }

    bool SkinnedInstanceCull::dispatch(ID3D12GraphicsCommandList* cmd, uint32_t frameSlot, const CullViewDesc* views, uint32_t viewCount, CullResourceSet set, DescriptorRingHeap* ring)
    {
        if (!cmd || !isReady() || !views || viewCount == 0 || frameSlot >= kFrameSlots)
            return false;
        if (set == CullResourceSet::Depth && !depthSetReady())
            return false;

        bool any = false;
        for (uint32_t i = 0; i < viewCount; ++i)
        {
            if (views[i].batchCount > 0 && views[i].batchCount <= m_stride && views[i].viewIndex < kMaxStaticViews)
                any = true;
        }
        if (!any)
            return false;

        const D3D12_GPU_VIRTUAL_ADDRESS base = slotBase(frameSlot);
        if (base == 0)
            return false;

        const bool depth = set == CullResourceSet::Depth;
        D3D12_RESOURCE_STATES& argState   = (depth ? m_depthArgState : m_argState)[frameSlot];
        D3D12_RESOURCE_STATES& indexState = (depth ? m_depthIndexState : m_indexState)[frameSlot];
        const D3D12_RESOURCE_STATES argBefore   = argState;
        const D3D12_RESOURCE_STATES indexBefore = indexState;
        if (!computable(argBefore) || !indexComputable(indexBefore))
        {
            static bool logged = false;
            if (!logged)
            {
                logged = true;
                DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: skinned cull skipped; buffer state is not a compute source");
            }
            return false;
        }

        ID3D12Resource* indices  = (depth ? m_depthIndices[frameSlot] : m_indices[frameSlot]).get();
        ID3D12Resource* counters = (depth ? m_depthCounters[frameSlot] : m_counters[frameSlot]).get();
        ID3D12Resource* args     = (depth ? m_depthArgs[frameSlot] : m_args[frameSlot]).get();
        if (!indices || !counters || !args)
            return false;
        if (argBefore != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        {
            transitionBuffer(cmd, args, argBefore, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            argState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        if (indexBefore != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        {
            transitionBuffer(cmd, indices, indexBefore, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            indexState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE gpuCpuStart = depth ? m_depthGpuCpuStart : m_gpuCpuStart;
        D3D12_CPU_DESCRIPTOR_HANDLE cpuStart    = depth ? m_depthCpuStart : m_cpuStart;
        D3D12_GPU_DESCRIPTOR_HANDLE gpuStart    = depth ? m_depthGpuStart : m_gpuStart;
        if (!ring)
        {
            ID3D12DescriptorHeap* heap    = depth ? m_depthHeap.Get() : m_heap.Get();
            ID3D12DescriptorHeap* heaps[] = { heap };
            cmd->SetDescriptorHeaps(1, heaps);
        }
        cmd->SetComputeRootSignature(m_root.Get());
        cmd->SetComputeRootShaderResourceView(kRootAabbs, base);
        cmd->SetComputeRootUnorderedAccessView(kRootIndices, indices->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(kRootCounters, counters->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(kRootArgs, args->GetGPUVirtualAddress());

        for (uint32_t i = 0; i < viewCount; ++i)
        {
            const CullViewDesc& view = views[i];
            if (view.batchCount == 0 || view.batchCount > m_stride || view.viewIndex >= kMaxStaticViews)
                continue;

            const UINT descriptor = frameSlot * kMaxStaticViews + view.viewIndex;
            D3D12_CPU_DESCRIPTOR_HANDLE gpuCpu = gpuCpuStart;
            D3D12_CPU_DESCRIPTOR_HANDLE cpu    = cpuStart;
            D3D12_GPU_DESCRIPTOR_HANDLE gpu    = gpuStart;
            gpuCpu.ptr += static_cast<SIZE_T>(descriptor) * m_increment;
            cpu.ptr += static_cast<SIZE_T>(descriptor) * m_increment;
            gpu.ptr += static_cast<UINT64>(descriptor) * m_increment;

            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format                      = DXGI_FORMAT_R32_UINT;
            uav.ViewDimension               = D3D12_UAV_DIMENSION_BUFFER;
            uav.Buffer.FirstElement         = static_cast<UINT64>(view.viewIndex) * m_stride;
            uav.Buffer.NumElements          = view.batchCount;
            m_device->CreateUnorderedAccessView(counters, nullptr, &uav, cpu);
            D3D12_GPU_DESCRIPTOR_HANDLE clearGpu = gpu;
            if (ring)
            {
                clearGpu = ring->frameTable(&cpu, 1);
                if (clearGpu.ptr == 0)
                    continue;
            }
            else
                m_device->CreateUnorderedAccessView(counters, nullptr, &uav, gpuCpu);

            const UINT zeros[4] = { 0, 0, 0, 0 };
            cmd->ClearUnorderedAccessViewUint(clearGpu, cpu, counters, zeros, 0, nullptr);
            uavBarrier(cmd, counters);

            CullConstants constants{};
            for (int plane = 0; plane < 6; ++plane)
            {
                constants.planes[plane][0] = view.planes[plane][0];
                constants.planes[plane][1] = view.planes[plane][1];
                constants.planes[plane][2] = view.planes[plane][2];
                constants.planes[plane][3] = view.planes[plane][3];
            }
            constants.itemCount     = view.itemCount;
            constants.batchCount    = view.batchCount;
            constants.indexBase     = view.viewIndex * m_stride;
            constants.argBase       = view.viewIndex * m_stride;
            constants.counterBase   = view.viewIndex * m_stride;
            constants.useDepthBatch = view.useDepthBatch;
            cmd->SetComputeRoot32BitConstants(kRootConstants, 32, &constants, 0);
            const D3D12_GPU_VIRTUAL_ADDRESS records = view.useDepthBatch != 0 ? base + skinnedAabbBytes(m_stride) + skinnedRecordBytes(m_stride) : base + skinnedAabbBytes(m_stride);
            cmd->SetComputeRootShaderResourceView(kRootBatches, records);

            cmd->SetPipelineState(m_compact.Get());
            if (view.itemCount > 0)
            {
                const UINT groups = (view.itemCount + 63u) / 64u;
                cmd->Dispatch(groups, 1, 1);
            }
            uavBarrier(cmd, counters);

            cmd->SetPipelineState(m_argsPso.Get());
            const UINT argGroups = (view.batchCount + 63u) / 64u;
            cmd->Dispatch(argGroups, 1, 1);
            uavBarrier(cmd, counters);
        }

        {
            EnhancedBarrierList done(cmd);
            done.uav(args, Rg::ResourceKind::Buffer);
            done.uav(indices, Rg::ResourceKind::Buffer);
        }
        transitionBuffer(cmd, args, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        transitionBuffer(cmd, indices, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        argState   = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
        indexState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        return true;
    }

} // namespace Dark
