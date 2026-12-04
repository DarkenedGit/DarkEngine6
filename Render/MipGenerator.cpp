#include "Render/MipGenerator.h"

#include "Render/EnhancedBarrierEmitter.h"
#include "Render/ShaderCompile.h"
#include "Core/Log.h"

namespace Dark
{
    namespace
    {

        bool FailedHr(HRESULT hr, const char* what)
        {
            if (SUCCEEDED(hr))
                return false;
            DE_LOG_ERROR(LogCategory::Render, "{} failed (HRESULT 0x{:08X})", what, static_cast<unsigned>(hr));
            return true;
        }

        constexpr UINT kRootConstants = 0;
        constexpr UINT kRootTable     = 1;

    } // namespace

    bool MipGenerator::init(ID3D12Device* device)
    {
        m_root.Reset();
        for (ComPtr<ID3D12PipelineState>& pso : m_pso)
            pso.Reset();
        if (!device)
            return false;

        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        ranges[0].RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[0].NumDescriptors                    = 1;
        ranges[0].BaseShaderRegister                = 0;
        ranges[0].OffsetInDescriptorsFromTableStart = 0;
        ranges[1].RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ranges[1].NumDescriptors                    = 1;
        ranges[1].BaseShaderRegister                = 0;
        ranges[1].OffsetInDescriptorsFromTableStart = 1;

        D3D12_ROOT_PARAMETER params[2]{};
        params[kRootConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[kRootConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootConstants].Constants.ShaderRegister = 0;
        params[kRootConstants].Constants.Num32BitValues = 4;
        params[kRootTable].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[kRootTable].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootTable].DescriptorTable.NumDescriptorRanges = 2;
        params[kRootTable].DescriptorTable.pDescriptorRanges   = ranges;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = 2;
        rsDesc.pParameters   = params;
        rsDesc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_NONE;

        ComPtr<ID3DBlob> rsBlob;
        ComPtr<ID3DBlob> rsErr;
        if (FailedHr(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr), "D3D12SerializeRootSignature (mip gen)"))
        {
            if (rsErr)
                DE_LOG_ERROR(LogCategory::Render, "MipGen RS: {}", static_cast<const char*>(rsErr->GetBufferPointer()));
            return false;
        }
        ComPtr<ID3D12RootSignature> root;
        if (FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&root)), "CreateRootSignature (mip gen)"))
            return false;
        root->SetName(L"DE.MipGenRoot");

        const D3D_SHADER_MACRO srgb[]   = { { "MIP_SRGB", "1" }, { nullptr, nullptr } };
        const D3D_SHADER_MACRO normal[] = { { "MIP_NORMAL", "1" }, { nullptr, nullptr } };
        const D3D_SHADER_MACRO fp[]     = { { "MIP_FLOAT", "1" }, { nullptr, nullptr } };
        const D3D_SHADER_MACRO* defines[kKernelCount] = {};
        defines[static_cast<uint32_t>(MipGenKernel::Srgb)]   = srgb;
        defines[static_cast<uint32_t>(MipGenKernel::Normal)] = normal;
        defines[static_cast<uint32_t>(MipGenKernel::Float)]  = fp;

        ComPtr<ID3D12PipelineState> pso[kKernelCount];
        for (uint32_t k = static_cast<uint32_t>(MipGenKernel::Unorm); k < kKernelCount; ++k)
        {
            ComPtr<ID3DBlob> cs;
            if (!compileShaderFromContent("shaders/MipGen.hlsl", "CSMain", ShaderStage::Compute, cs, defines[k]))
                return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.CS             = { cs->GetBufferPointer(), cs->GetBufferSize() };
            if (FailedHr(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso[k])), "CreateComputePipelineState (mip gen)"))
                return false;
            pso[k]->SetName(L"DE.MipGenPso");
        }

        for (uint32_t k = 0; k < kKernelCount; ++k)
            m_pso[k] = pso[k];
        m_root = root;
        return true;
    }

    bool MipGenerator::typedUavStoreSupported(ID3D12Device* device, DXGI_FORMAT viewFormat)
    {
        for (uint32_t i = 0; i < m_supportCount; ++i)
        {
            if (m_support[i].format == viewFormat)
                return m_support[i].supported;
        }
        if (!device)
            return false;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
        support.Format = viewFormat;
        bool ok        = false;
        if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
        {
            const bool typed = (support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0;
            const bool store = (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
            ok               = typed && store;
        }
        if (!ok)
            DE_LOG_INFO(LogCategory::Render, "MipGen: format {} has no typed UAV store; textures in it use CPU mips", static_cast<int>(viewFormat));
        if (m_supportCount < 4)
            m_support[m_supportCount++] = { viewFormat, ok };
        return ok;
    }

    bool MipGenerator::record(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, ID3D12Resource* texture, DXGI_FORMAT viewFormat, MipGenKernel kernel,
                              const std::vector<MipGenStep>& steps, ComPtr<ID3D12DescriptorHeap>& heapOut)
    {
        heapOut.Reset();
        const uint32_t k = static_cast<uint32_t>(kernel);
        if (!ready() || !device || !cmd || !texture || steps.empty() || kernel == MipGenKernel::None || k >= kKernelCount || !m_pso[k])
            return false;

        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.NumDescriptors = static_cast<UINT>(steps.size() * 2u);
        heapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        ComPtr<ID3D12DescriptorHeap> heap;
        if (FailedHr(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap (mip gen)"))
            return false;

        const UINT                  incr = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE cpu  = heap->GetCPUDescriptorHandleForHeapStart();
        for (const MipGenStep& s : steps)
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format                    = viewFormat;
            srv.ViewDimension             = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping   = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MostDetailedMip = s.srcMip;
            srv.Texture2D.MipLevels       = 1;
            device->CreateShaderResourceView(texture, &srv, cpu);
            cpu.ptr += incr;

            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format             = viewFormat;
            uav.ViewDimension      = D3D12_UAV_DIMENSION_TEXTURE2D;
            uav.Texture2D.MipSlice = s.srcMip + 1u;
            device->CreateUnorderedAccessView(texture, nullptr, &uav, cpu);
            cpu.ptr += incr;
        }

        constexpr D3D12_RESOURCE_STATES kPixel   = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr D3D12_RESOURCE_STATES kCompute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr D3D12_RESOURCE_STATES kUav     = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

        ID3D12DescriptorHeap* heaps[] = { heap.Get() };
        cmd->SetDescriptorHeaps(1, heaps);
        cmd->SetComputeRootSignature(m_root.Get());
        cmd->SetPipelineState(m_pso[k].Get());

        D3D12_GPU_DESCRIPTOR_HANDLE gpu = heap->GetGPUDescriptorHandleForHeapStart();
        recordTransition(cmd, texture, kPixel, kCompute, steps.front().srcMip);
        for (const MipGenStep& s : steps)
        {
            const uint32_t dst = s.srcMip + 1u;
            recordTransition(cmd, texture, kPixel, kUav, dst);
            const uint32_t constants[4] = { s.srcWidth, s.srcHeight, s.dstWidth, s.dstHeight };
            cmd->SetComputeRoot32BitConstants(kRootConstants, 4, constants, 0);
            cmd->SetComputeRootDescriptorTable(kRootTable, gpu);
            cmd->Dispatch(s.groupsX, s.groupsY, 1);
            gpu.ptr += static_cast<UINT64>(incr) * 2u;
            // The next step reads this level; the level just read goes back to sampling.
            recordTransition(cmd, texture, kUav, kCompute, dst);
            recordTransition(cmd, texture, kCompute, kPixel, s.srcMip);
        }
        recordTransition(cmd, texture, kCompute, kPixel, steps.back().srcMip + 1u);

        heapOut = heap;
        return true;
    }

} // namespace Dark
