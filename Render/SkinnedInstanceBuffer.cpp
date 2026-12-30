#include "Render/SkinnedInstanceBuffer.h"
#include "Render/GpuAllocator.h"

#include "Animation/Pose.h"
#include "Assets/Material.h"
#include "Core/HrCheck.h"
#include "Core/Log.h"
#include "Render/DepthState.h"
#include "Render/DrawList.h"
#include "Render/InstanceCull.h"
#include "Render/GpuMaterial.h"
#include "Render/GpuResourceCache.h"
#include "Render/MaterialSurface.h"
#include "Render/Mesh.h"
#include "Render/MeshPipeline.h"
#include "Render/Renderer.h"
#include "Render/SkinningRingConfig.h"
#include "Render/ShaderCompile.h"

#include <algorithm>
#include <cstring>
#include <d3d12.h>
#include <numeric>
#include <utility>
#include <vector>

namespace Dark
{

    namespace
    {

        bool hasPose(const std::vector<const AnimPose*>& poses, const AnimPose* pose)
        {
            return std::find(poses.begin(), poses.end(), pose) != poses.end();
        }

        bool hasPoseBefore(const std::vector<const AnimPose*>& poses, size_t end, const AnimPose* pose)
        {
            for (size_t i = 0; i < end; ++i)
            {
                if (poses[i] == pose)
                    return true;
            }
            return false;
        }

        void forgetPose(std::vector<const AnimPose*>& poses, const AnimPose* pose)
        {
            poses.erase(std::remove(poses.begin(), poses.end(), pose), poses.end());
        }

        void logOnce(bool& logged, const char* message)
        {
            if (logged)
                return;
            DE_LOG_WARN(LogCategory::Render, "{}", message);
            logged = true;
        }

        GpuResource CreateUpload(GpuAllocator& allocator, UINT64 size, const wchar_t* name)
        {
            GpuResource out;
            allocator.createBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, name, out);
            return out;
        }

        GpuAllocator* allocatorFrom(ID3D12Device* device, Renderer* retireTo)
        {
            if (retireTo)
            {
                if (GpuAllocator* allocator = retireTo->gpuAllocator())
                    return allocator;
            }
            return GpuAllocator::fromDevice(device);
        }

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

        void fillIdentity(float m[16])
        {
            std::memset(m, 0, 16 * sizeof(float));
            m[0] = m[5] = m[10] = m[15] = 1.0f;
        }

        BonePaletteCB copyPalette(const AnimPose& pose)
        {
            BonePaletteCB cb{};
            const uint32_t n = pose.boneCount > AnimPose::kMaxBones ? AnimPose::kMaxBones : pose.boneCount;
            for (uint32_t i = 0; i < AnimPose::kMaxBones; ++i)
            {
                if (i < n)
                {
                    std::memcpy(cb.curr[i], pose.palette[i].m_afEntry, sizeof(cb.curr[i]));
                    std::memcpy(cb.prev[i], pose.prevPalette[i].m_afEntry, sizeof(cb.prev[i]));
                }
                else
                {
                    fillIdentity(cb.curr[i]);
                    fillIdentity(cb.prev[i]);
                }
            }
            return cb;
        }

        void fillBatchScalars(GpuResourceCache& gpu, AssetID material, MeshBatchConstants& cb)
        {
            MeshGBufferConstants surface{};
            if (const AssetRef<Material> mat = gpu.cpuMaterial(material))
                applyMaterialSurface(*mat, surface);
            else
            {
                surface.roughness     = 1.0f;
                surface.metallic      = 0.0f;
                surface.ao            = 1.0f;
                surface.normalScale   = 1.0f;
                surface.alphaCutoff   = 0.5f;
                surface.alphaModeMask = 0.0f;
            }
            cb.roughness     = surface.roughness;
            cb.metallic      = surface.metallic;
            cb.ao            = surface.ao;
            cb.normalScale   = surface.normalScale;
            cb.alphaCutoff   = surface.alphaCutoff;
            cb.alphaModeMask = surface.alphaModeMask;
        }

    } // namespace

    static_assert(sizeof(SkinnedInstanceGpu) == 160u, "skinned instance");
    // SkinnedInstance.hlsli: DE_PALETTE_CHUNKS = 2 * kMaxBones / 32.
    static_assert(sizeof(BonePaletteCB) == (2u * AnimPose::kMaxBones / 32u) * 2048u, "palette chunks");
    static_assert(40u + 1u + 2u + 2u + 2u == 47u, "skinned gbuffer root");
    static_assert(20u + 2u + 2u + 2u == 26u, "skinned depth root");
    static_assert(SkinnedInstanceBuffer::kFrameSlots == Renderer::kFrameCount, "skinned slots");

    struct SkinnedInstanceBuffer::Gpu
    {
        GpuResource instances;
        GpuResource palettes;
        GpuResource indices;
        uint8_t*               instancesMapped = nullptr;
        uint8_t*               palettesMapped  = nullptr;
        uint8_t*               indicesMapped   = nullptr;

        ComPtr<ID3D12RootSignature> gbRoot;
        ComPtr<ID3D12PipelineState> gbPso;
        ComPtr<ID3D12PipelineState> gbSurfaceTag;
        bool                        writeSurfaceTag = false;
        ComPtr<ID3D12RootSignature> depthRoot;
        ComPtr<ID3D12PipelineState> depthPso;

        bool createPipelines(ID3D12Device* device);
        void bindGBuffer(ID3D12GraphicsCommandList* cmd) const;
        void setGBufferConstants(ID3D12GraphicsCommandList* cmd, const MeshBatchConstants& constants) const;
        void setGBufferBuffers(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS instanceVa, D3D12_GPU_VIRTUAL_ADDRESS indexVa, D3D12_GPU_VIRTUAL_ADDRESS paletteVa) const;
        void bindDepth(ID3D12GraphicsCommandList* cmd) const;
        void setDepthConstants(ID3D12GraphicsCommandList* cmd, const MeshDepthBatchConstants& constants) const;
        void setDepthBuffers(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS instanceVa, D3D12_GPU_VIRTUAL_ADDRESS indexVa, D3D12_GPU_VIRTUAL_ADDRESS paletteVa) const;
    };

    bool SkinnedInstanceBuffer::Gpu::createPipelines(ID3D12Device* device)
    {
        // UV is t0 space1 so instances stay t4. The table is still one root DWORD.
        D3D12_DESCRIPTOR_RANGE mapRanges[2]{};
        fillGBufferMapRanges(mapRanges);

        D3D12_ROOT_PARAMETER gbParams[5]{};
        gbParams[SkinnedInstanceBuffer::kGbConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        gbParams[SkinnedInstanceBuffer::kGbConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
        gbParams[SkinnedInstanceBuffer::kGbConstants].Constants.ShaderRegister = 0;
        gbParams[SkinnedInstanceBuffer::kGbConstants].Constants.RegisterSpace  = 0;
        gbParams[SkinnedInstanceBuffer::kGbConstants].Constants.Num32BitValues = static_cast<UINT>(sizeof(MeshBatchConstants) / 4);

        gbParams[SkinnedInstanceBuffer::kGbMaterial].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        gbParams[SkinnedInstanceBuffer::kGbMaterial].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
        gbParams[SkinnedInstanceBuffer::kGbMaterial].DescriptorTable.NumDescriptorRanges = 2;
        gbParams[SkinnedInstanceBuffer::kGbMaterial].DescriptorTable.pDescriptorRanges   = mapRanges;

        gbParams[SkinnedInstanceBuffer::kGbInstances].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        gbParams[SkinnedInstanceBuffer::kGbInstances].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        gbParams[SkinnedInstanceBuffer::kGbInstances].Descriptor.ShaderRegister = 4;
        gbParams[SkinnedInstanceBuffer::kGbInstances].Descriptor.RegisterSpace  = 0;

        gbParams[SkinnedInstanceBuffer::kGbIndices].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        gbParams[SkinnedInstanceBuffer::kGbIndices].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        gbParams[SkinnedInstanceBuffer::kGbIndices].Descriptor.ShaderRegister = 5;
        gbParams[SkinnedInstanceBuffer::kGbIndices].Descriptor.RegisterSpace  = 0;

        gbParams[SkinnedInstanceBuffer::kGbPalettes].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        gbParams[SkinnedInstanceBuffer::kGbPalettes].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        gbParams[SkinnedInstanceBuffer::kGbPalettes].Descriptor.ShaderRegister = 6;
        gbParams[SkinnedInstanceBuffer::kGbPalettes].Descriptor.RegisterSpace  = 0;

        D3D12_STATIC_SAMPLER_DESC samp{};
        samp.Filter           = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samp.AddressV         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samp.AddressW         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samp.MaxLOD           = D3D12_FLOAT32_MAX;
        samp.ShaderRegister   = 0;
        samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC gbDesc{};
        gbDesc.NumParameters     = 5;
        gbDesc.pParameters       = gbParams;
        gbDesc.NumStaticSamplers = 1;
        gbDesc.pStaticSamplers   = &samp;
        gbDesc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> rsBlob;
        if (!serializeRoot(gbDesc, "D3D12SerializeRootSignature (skinned gbuffer)", rsBlob))
            return false;
        if (FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&gbRoot)), "CreateRootSignature (skinned gbuffer)"))
            return false;

        ComPtr<ID3DBlob> vs;
        ComPtr<ID3DBlob> ps;
        if (!compileShaderFromContent("shaders/SkinnedMeshGBufferInstanced.hlsl", "VSMain", ShaderStage::Vertex, vs)
            || !compileShaderFromContent("shaders/SkinnedMeshGBufferInstanced.hlsl", "PSMain", ShaderStage::Pixel, ps))
            return false;

        D3D12_INPUT_ELEMENT_DESC colorLayout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "BLENDWEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 52, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        D3D12_GRAPHICS_PIPELINE_STATE_DESC gbPsoDesc{};
        gbPsoDesc.pRootSignature                                   = gbRoot.Get();
        gbPsoDesc.VS                                               = { vs->GetBufferPointer(), vs->GetBufferSize() };
        gbPsoDesc.PS                                               = { ps->GetBufferPointer(), ps->GetBufferSize() };
        gbPsoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        gbPsoDesc.BlendState.RenderTarget[1].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        gbPsoDesc.BlendState.RenderTarget[2].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        gbPsoDesc.BlendState.RenderTarget[3].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        gbPsoDesc.SampleMask                                       = UINT_MAX;
        gbPsoDesc.RasterizerState.FillMode                         = D3D12_FILL_MODE_SOLID;
        gbPsoDesc.RasterizerState.CullMode                         = D3D12_CULL_MODE_BACK;
        gbPsoDesc.RasterizerState.FrontCounterClockwise            = TRUE;
        gbPsoDesc.RasterizerState.DepthClipEnable                  = TRUE;
        gbPsoDesc.DepthStencilState.DepthEnable                    = TRUE;
        gbPsoDesc.DepthStencilState.DepthWriteMask                 = D3D12_DEPTH_WRITE_MASK_ALL;
        gbPsoDesc.DepthStencilState.DepthFunc                      = sceneDepthFunc();
        gbPsoDesc.DepthStencilState.StencilEnable                  = FALSE;
        gbPsoDesc.InputLayout                                      = { colorLayout, _countof(colorLayout) };
        gbPsoDesc.PrimitiveTopologyType                            = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        gbPsoDesc.NumRenderTargets                                 = 4;
        gbPsoDesc.RTVFormats[0]                                    = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        gbPsoDesc.RTVFormats[1]                                    = DXGI_FORMAT_R8G8B8A8_UNORM;
        gbPsoDesc.RTVFormats[2]                                    = DXGI_FORMAT_R16G16_FLOAT;
        gbPsoDesc.RTVFormats[3]                                    = DXGI_FORMAT_R8_UNORM;
        gbPsoDesc.DSVFormat                                        = DXGI_FORMAT_D32_FLOAT;
        gbPsoDesc.SampleDesc                                       = { 1, 0 };

        if (FailedHr(device->CreateGraphicsPipelineState(&gbPsoDesc, IID_PPV_ARGS(&gbPso)), "CreateGraphicsPipelineState (skinned gbuffer)"))
            return false;
        {
            if (!createSurfaceTagPipelineState(device, gbPsoDesc, "shaders/SkinnedMeshGBufferInstanced.hlsl", "1", gbSurfaceTag,
                                               "CreateGraphicsPipelineState (skinned instanced surface tag)"))
                return false;
        }

        D3D12_ROOT_PARAMETER depthParams[4]{};
        depthParams[SkinnedInstanceBuffer::kDepthConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        depthParams[SkinnedInstanceBuffer::kDepthConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_VERTEX;
        depthParams[SkinnedInstanceBuffer::kDepthConstants].Constants.ShaderRegister = 0;
        depthParams[SkinnedInstanceBuffer::kDepthConstants].Constants.RegisterSpace  = 0;
        depthParams[SkinnedInstanceBuffer::kDepthConstants].Constants.Num32BitValues = static_cast<UINT>(sizeof(MeshDepthBatchConstants) / 4);

        depthParams[SkinnedInstanceBuffer::kDepthInstances].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        depthParams[SkinnedInstanceBuffer::kDepthInstances].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        depthParams[SkinnedInstanceBuffer::kDepthInstances].Descriptor.ShaderRegister = 4;
        depthParams[SkinnedInstanceBuffer::kDepthInstances].Descriptor.RegisterSpace  = 0;

        depthParams[SkinnedInstanceBuffer::kDepthIndices].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        depthParams[SkinnedInstanceBuffer::kDepthIndices].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        depthParams[SkinnedInstanceBuffer::kDepthIndices].Descriptor.ShaderRegister = 5;
        depthParams[SkinnedInstanceBuffer::kDepthIndices].Descriptor.RegisterSpace  = 0;

        depthParams[SkinnedInstanceBuffer::kDepthPalettes].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        depthParams[SkinnedInstanceBuffer::kDepthPalettes].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        depthParams[SkinnedInstanceBuffer::kDepthPalettes].Descriptor.ShaderRegister = 6;
        depthParams[SkinnedInstanceBuffer::kDepthPalettes].Descriptor.RegisterSpace  = 0;

        D3D12_ROOT_SIGNATURE_DESC depthDesc{};
        depthDesc.NumParameters = 4;
        depthDesc.pParameters   = depthParams;
        depthDesc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        rsBlob.Reset();
        if (!serializeRoot(depthDesc, "D3D12SerializeRootSignature (skinned depth)", rsBlob))
            return false;
        if (FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&depthRoot)), "CreateRootSignature (skinned depth)"))
            return false;

        ComPtr<ID3DBlob> depthVs;
        if (!compileShaderFromContent("shaders/SkinnedShadowDepthInstanced.hlsl", "VSMain", ShaderStage::Vertex, depthVs))
            return false;

        D3D12_INPUT_ELEMENT_DESC shadowLayout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "BLENDWEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 52, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        D3D12_GRAPHICS_PIPELINE_STATE_DESC depthPsoDesc{};
        depthPsoDesc.pRootSignature                        = depthRoot.Get();
        depthPsoDesc.VS                                    = { depthVs->GetBufferPointer(), depthVs->GetBufferSize() };
        depthPsoDesc.PS                                    = { nullptr, 0 };
        depthPsoDesc.SampleMask                            = UINT_MAX;
        depthPsoDesc.RasterizerState.FillMode              = D3D12_FILL_MODE_SOLID;
        depthPsoDesc.RasterizerState.CullMode              = D3D12_CULL_MODE_BACK;
        depthPsoDesc.RasterizerState.FrontCounterClockwise = TRUE;
        depthPsoDesc.RasterizerState.DepthClipEnable       = TRUE;
        depthPsoDesc.RasterizerState.DepthBias             = -4000;
        depthPsoDesc.RasterizerState.SlopeScaledDepthBias  = -2.5f;
        depthPsoDesc.RasterizerState.DepthBiasClamp        = 0.0f;
        depthPsoDesc.DepthStencilState.DepthEnable         = TRUE;
        depthPsoDesc.DepthStencilState.DepthWriteMask      = D3D12_DEPTH_WRITE_MASK_ALL;
        depthPsoDesc.DepthStencilState.DepthFunc           = shadowDepthFunc();
        depthPsoDesc.DepthStencilState.StencilEnable       = FALSE;
        depthPsoDesc.InputLayout                           = { shadowLayout, _countof(shadowLayout) };
        depthPsoDesc.PrimitiveTopologyType                 = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        depthPsoDesc.NumRenderTargets                      = 0;
        depthPsoDesc.DSVFormat                             = DXGI_FORMAT_D32_FLOAT;
        depthPsoDesc.SampleDesc                            = { 1, 0 };

        if (FailedHr(device->CreateGraphicsPipelineState(&depthPsoDesc, IID_PPV_ARGS(&depthPso)), "CreateGraphicsPipelineState (skinned depth)"))
            return false;
        return true;
    }

    void SkinnedInstanceBuffer::Gpu::bindGBuffer(ID3D12GraphicsCommandList* cmd) const
    {
        if (!cmd || !gbPso)
            return;
        cmd->SetGraphicsRootSignature(gbRoot.Get());
        cmd->SetPipelineState((writeSurfaceTag && gbSurfaceTag) ? gbSurfaceTag.Get() : gbPso.Get());
    }

    void SkinnedInstanceBuffer::Gpu::setGBufferConstants(ID3D12GraphicsCommandList* cmd, const MeshBatchConstants& constants) const
    {
        if (!cmd || !gbRoot)
            return;
        cmd->SetGraphicsRoot32BitConstants(SkinnedInstanceBuffer::kGbConstants, static_cast<UINT>(sizeof(MeshBatchConstants) / 4), &constants, 0);
    }

    void SkinnedInstanceBuffer::Gpu::setGBufferBuffers(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS instanceVa, D3D12_GPU_VIRTUAL_ADDRESS indexVa,
                                                       D3D12_GPU_VIRTUAL_ADDRESS paletteVa) const
    {
        if (!cmd || !gbRoot)
            return;
        cmd->SetGraphicsRootShaderResourceView(SkinnedInstanceBuffer::kGbInstances, instanceVa);
        cmd->SetGraphicsRootShaderResourceView(SkinnedInstanceBuffer::kGbIndices, indexVa);
        cmd->SetGraphicsRootShaderResourceView(SkinnedInstanceBuffer::kGbPalettes, paletteVa);
    }

    void SkinnedInstanceBuffer::Gpu::bindDepth(ID3D12GraphicsCommandList* cmd) const
    {
        if (!cmd || !depthPso)
            return;
        cmd->SetGraphicsRootSignature(depthRoot.Get());
        cmd->SetPipelineState(depthPso.Get());
    }

    void SkinnedInstanceBuffer::Gpu::setDepthConstants(ID3D12GraphicsCommandList* cmd, const MeshDepthBatchConstants& constants) const
    {
        if (!cmd || !depthRoot)
            return;
        cmd->SetGraphicsRoot32BitConstants(SkinnedInstanceBuffer::kDepthConstants, static_cast<UINT>(sizeof(MeshDepthBatchConstants) / 4), &constants, 0);
    }

    void SkinnedInstanceBuffer::Gpu::setDepthBuffers(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS instanceVa, D3D12_GPU_VIRTUAL_ADDRESS indexVa,
                                                     D3D12_GPU_VIRTUAL_ADDRESS paletteVa) const
    {
        if (!cmd || !depthRoot)
            return;
        cmd->SetGraphicsRootShaderResourceView(SkinnedInstanceBuffer::kDepthInstances, instanceVa);
        cmd->SetGraphicsRootShaderResourceView(SkinnedInstanceBuffer::kDepthIndices, indexVa);
        cmd->SetGraphicsRootShaderResourceView(SkinnedInstanceBuffer::kDepthPalettes, paletteVa);
    }

    SkinnedInstanceBuffer::SkinnedInstanceBuffer()
    {
        const SkinningRingConfig& config = skinningRingConfig();
        m_paletteCapacity = config.initialInstancePalettesPerFrame;
        m_paletteLimit    = config.maxInstancePalettesPerFrame;
        m_partCapacity    = config.initialSkinnedPartsPerFrame;
        m_partLimit       = config.maxSkinnedPartsPerFrame;
    }

    SkinnedInstanceBuffer::~SkinnedInstanceBuffer()
    {
        destroy();
    }

    void SkinnedInstanceBuffer::destroy()
    {
        m_cull.reset();
        if (!m_gpu)
            return;
        if (m_gpu->instances && m_gpu->instancesMapped)
            m_gpu->instances->Unmap(0, nullptr);
        if (m_gpu->palettes && m_gpu->palettesMapped)
            m_gpu->palettes->Unmap(0, nullptr);
        if (m_gpu->indices && m_gpu->indicesMapped)
            m_gpu->indices->Unmap(0, nullptr);
        m_gpu->instancesMapped = nullptr;
        m_gpu->palettesMapped  = nullptr;
        m_gpu->indicesMapped   = nullptr;
        m_gpu.reset();
    }

    namespace
    {
        bool createMappedUpload(GpuAllocator& allocator, UINT64 bytes, const char* what, const wchar_t* name, GpuResource& buffer, uint8_t*& mapped)
        {
            buffer.reset();
            mapped = nullptr;
            if (!allocator.createBuffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, name, buffer))
                return false;
            void* m = nullptr;
            if (FailedHr(buffer->Map(0, nullptr, &m), what))
            {
                buffer.reset();
                return false;
            }
            mapped = static_cast<uint8_t*>(m);
            std::memset(mapped, 0, static_cast<size_t>(bytes));
            return true;
        }

        bool createPaletteUpload(GpuAllocator& allocator, uint32_t capacity, GpuResource& buffer, uint8_t*& mapped)
        {
            buffer.reset();
            mapped = nullptr;
            const UINT64 bytes = static_cast<UINT64>(SkinnedInstanceBuffer::kFrameSlots) * capacity * sizeof(BonePaletteCB);
            if (!allocator.createBuffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.Skinned.Palettes", buffer))
                return false;
            void* m = nullptr;
            if (FailedHr(buffer->Map(0, nullptr, &m), "Map skinned palettes"))
            {
                buffer.reset();
                return false;
            }
            mapped = static_cast<uint8_t*>(m);
            std::memset(mapped, 0, static_cast<size_t>(bytes));
            return true;
        }
    } // namespace

    bool SkinnedInstanceBuffer::create(ID3D12Device* device, Renderer* retireTo)
    {
        destroy();
        m_device   = device;
        m_retireTo = retireTo;
        if (!device)
        {
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer::create: null device");
            return false;
        }

        GpuAllocator* allocator = allocatorFrom(device, retireTo);
        if (!allocator)
        {
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer::create: no GpuAllocator");
            return false;
        }

        m_gpu = std::make_unique<Gpu>();
        const UINT64 instanceBytes = static_cast<UINT64>(kFrameSlots) * m_partCapacity * sizeof(SkinnedInstanceGpu);
        const SkinningRingConfig& config = skinningRingConfig();
        m_paletteLimit    = config.maxInstancePalettesPerFrame;
        m_paletteCapacity = config.initialInstancePalettesPerFrame;
        m_partLimit       = config.maxSkinnedPartsPerFrame;
        m_partCapacity    = config.initialSkinnedPartsPerFrame;
        const UINT64 paletteBytes  = static_cast<UINT64>(kFrameSlots) * m_paletteCapacity * sizeof(BonePaletteCB);
        const UINT64 indexBytes    = static_cast<UINT64>(kFrameSlots) * m_partCapacity * 2u * sizeof(uint32_t);
        m_gpu->instances = CreateUpload(*allocator, instanceBytes, L"DE.Skinned.Instances");
        m_gpu->palettes  = CreateUpload(*allocator, paletteBytes, L"DE.Skinned.Palettes");
        m_gpu->indices   = CreateUpload(*allocator, indexBytes, L"DE.Skinned.Indices");
        if (!m_gpu->instances || !m_gpu->palettes || !m_gpu->indices)
        {
            destroy();
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: skinned instancing unavailable");
            return false;
        }

        void* mapped = nullptr;
        if (FailedHr(m_gpu->instances->Map(0, nullptr, &mapped), "Map skinned instances"))
        {
            destroy();
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: skinned instancing unavailable");
            return false;
        }
        m_gpu->instancesMapped = static_cast<uint8_t*>(mapped);
        mapped                 = nullptr;
        if (FailedHr(m_gpu->palettes->Map(0, nullptr, &mapped), "Map skinned palettes"))
        {
            destroy();
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: skinned instancing unavailable");
            return false;
        }
        m_gpu->palettesMapped = static_cast<uint8_t*>(mapped);
        mapped                = nullptr;
        if (FailedHr(m_gpu->indices->Map(0, nullptr, &mapped), "Map skinned indices"))
        {
            destroy();
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: skinned instancing unavailable");
            return false;
        }
        m_gpu->indicesMapped = static_cast<uint8_t*>(mapped);

        std::memset(m_gpu->instancesMapped, 0, static_cast<size_t>(instanceBytes));
        std::memset(m_gpu->palettesMapped, 0, static_cast<size_t>(paletteBytes));
        std::memset(m_gpu->indicesMapped, 0, static_cast<size_t>(indexBytes));

        if (!m_gpu->createPipelines(device))
        {
            destroy();
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: skinned instancing unavailable");
            return false;
        }

        m_cull = std::make_unique<SkinnedInstanceCull>();
        if (!m_cull->create(device, *allocator, m_partCapacity))
        {
            m_cull.reset();
            DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: skinned cull unavailable; draws stay direct");
        }

        DE_LOG_INFO(LogCategory::Render, "SkinnedInstanceBuffer: ready (gbuffer 47 DWORDs, depth 26 DWORDs, {} palettes, limit {}, {} parts, parts limit {})", m_paletteCapacity, m_paletteLimit,
                    m_partCapacity, m_partLimit);
        return true;
    }

    bool SkinnedInstanceBuffer::isValid() const
    {
        return m_gpu && m_gpu->gbPso && m_gpu->depthPso && m_gpu->instancesMapped && m_gpu->palettesMapped && m_gpu->indicesMapped;
    }

    void SkinnedInstanceBuffer::setWriteSurfaceTag(bool on)
    {
        if (m_gpu)
            m_gpu->writeSurfaceTag = on;
    }

    bool SkinnedInstanceBuffer::cullReady() const
    {
        return m_cull && m_cull->isReady();
    }

    bool SkinnedInstanceBuffer::depthResourceSetReady() const
    {
        return m_cull && m_cull->depthSetReady();
    }

    void SkinnedInstanceBuffer::growPalettesIfNeeded()
    {
        // Palette demand is every distinct pose this frame asked for: poses of stored parts, poses
        // refused for the palette, and poses of parts a rollback dropped. One count per pose pointer.
        size_t demand64 = m_poseKeys.size();
        for (size_t i = 0; i < m_refusedPoses.size(); ++i)
        {
            const AnimPose* refused = m_refusedPoses[i];
            if (!hasPose(m_poseKeys, refused) && !hasPoseBefore(m_refusedPoses, i, refused))
                ++demand64;
        }
        for (size_t i = 0; i < m_rolledBackParts.size(); ++i)
        {
            const AnimPose* dropped = m_rolledBackParts[i].pose;
            bool counted            = !dropped || hasPose(m_poseKeys, dropped) || hasPose(m_refusedPoses, dropped);
            for (size_t j = 0; !counted && j < i; ++j)
                counted = m_rolledBackParts[j].pose == dropped;
            if (!counted)
                ++demand64;
        }
        const uint32_t demand = demand64 > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(demand64);
        const uint32_t next     = nextSkinningRingCapacity(m_paletteCapacity, demand, m_paletteLimit);
        if (next <= m_paletteCapacity)
            return;

        if (m_gpu && m_gpu->palettes && m_device)
        {
            GpuAllocator* allocator = allocatorFrom(m_device, m_retireTo);
            if (!allocator)
            {
                DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: no GpuAllocator; keeping the palette upload at {} poses per frame", m_paletteCapacity);
                return;
            }
            GpuResource buffer;
            uint8_t*    mapped = nullptr;
            if (!createPaletteUpload(*allocator, next, buffer, mapped))
            {
                DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: could not grow the palette upload from {} to {} poses per frame; keeping the current size",
                                 m_paletteCapacity, next);
                return;
            }
            // The old upload may still be read by in-flight frames. deferRelease holds it until the
            // graphics fence passes this frame's signal.
            if (m_retireTo)
                m_retireTo->deferRelease(std::move(m_gpu->palettes));
            else
                m_gpu->palettes->Unmap(0, nullptr);
            m_gpu->palettes       = std::move(buffer);
            m_gpu->palettesMapped = mapped;
        }
        DE_LOG_INFO(LogCategory::Render, "SkinnedInstanceBuffer: palette upload grew from {} to {} poses per frame (last frame asked for {})", m_paletteCapacity, next,
                        demand);
        m_paletteCapacity = next;
    }

    void SkinnedInstanceBuffer::growPartsIfNeeded()
    {
        const size_t   demand64 = m_parts.size() + m_refusedParts.size() + m_rolledBackParts.size();
        const uint32_t demand   = demand64 > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(demand64);
        const uint32_t next     = nextSkinningRingCapacity(m_partCapacity, demand, m_partLimit);
        if (next <= m_partCapacity)
            return;

        // The instance and index uploads and the cull buffers are all sized by the part capacity.
        // Build the new uploads first; if the cull cannot grow, drop them and keep the current size.
        GpuResource instances;
        GpuResource indices;
        uint8_t*    instancesMapped = nullptr;
        uint8_t*    indicesMapped   = nullptr;
        const bool  onDevice        = m_gpu && m_device;
        if (onDevice)
        {
            GpuAllocator* allocator = allocatorFrom(m_device, m_retireTo);
            if (!allocator)
            {
                DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: no GpuAllocator; keeping the part uploads at {} parts per frame", m_partCapacity);
                return;
            }
            const UINT64 instanceBytes = static_cast<UINT64>(kFrameSlots) * next * sizeof(SkinnedInstanceGpu);
            const UINT64 indexBytes    = static_cast<UINT64>(kFrameSlots) * next * 2u * sizeof(uint32_t);
            if (!createMappedUpload(*allocator, instanceBytes, "Map skinned instances", L"DE.Skinned.Instances", instances, instancesMapped)
                || !createMappedUpload(*allocator, indexBytes, "Map skinned indices", L"DE.Skinned.Indices", indices, indicesMapped))
            {
                DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: could not grow the part uploads from {} to {} parts per frame; keeping the current size",
                                 m_partCapacity, next);
                return;
            }
            if (m_cull && !m_cull->grow(next, m_retireTo))
            {
                DE_LOG_ERROR(LogCategory::Render, "SkinnedInstanceBuffer: could not grow the skinned cull from {} to {} parts per frame; keeping the current size",
                                 m_partCapacity, next);
                return;
            }
            // The old uploads may still be read by in-flight frames. deferRelease holds them until the
            // graphics fence passes this frame's signal.
            if (m_retireTo)
            {
                m_retireTo->deferRelease(std::move(m_gpu->instances));
                m_retireTo->deferRelease(std::move(m_gpu->indices));
            }
            else
            {
                if (m_gpu->instances && m_gpu->instancesMapped)
                    m_gpu->instances->Unmap(0, nullptr);
                if (m_gpu->indices && m_gpu->indicesMapped)
                    m_gpu->indices->Unmap(0, nullptr);
            }
            m_gpu->instances       = std::move(instances);
            m_gpu->instancesMapped = instancesMapped;
            m_gpu->indices         = std::move(indices);
            m_gpu->indicesMapped   = indicesMapped;
        }
        DE_LOG_INFO(LogCategory::Render, "SkinnedInstanceBuffer: parts grew from {} to {} per frame (last frame asked for {})", m_partCapacity, next, demand);
        m_partCapacity = next;
    }

    void SkinnedInstanceBuffer::beginFrame(uint32_t frameIndex)
    {
        growPalettesIfNeeded();
        growPartsIfNeeded();
        m_frameIndex   = frameIndex;
        m_culledMask   = 0;
        m_cullUploaded = false;
        m_cullUploadOk = false;
        m_depthCulledMask.store(0, std::memory_order_relaxed);
        m_parts.clear();
        m_poseKeys.clear();
        m_refusedPoses.clear();
        m_refusedParts.clear();
        m_rolledBackParts.clear();
        m_compiled = false;
        m_instances.clear();
        m_palettes.clear();
        m_gbufferIndices.clear();
        m_depthIndices.clear();
        m_gbuffer.clear();
        m_depth.clear();
        m_cullAabbs.clear();
    }

    uint32_t SkinnedInstanceBuffer::mark() const
    {
        return static_cast<uint32_t>(m_parts.size());
    }

    void SkinnedInstanceBuffer::rollback(uint32_t mark)
    {
        if (mark > m_parts.size())
            mark = static_cast<uint32_t>(m_parts.size());
        for (size_t i = mark; i < m_parts.size(); ++i)
        {
            const Part&       dropped = m_parts[i];
            SkinnedPartSubmit kept;
            kept.mesh       = dropped.mesh;
            kept.material   = dropped.material;
            kept.world      = dropped.world;
            kept.prevWorld  = dropped.prevWorld;
            kept.population = dropped.population;
            kept.alphaMask  = dropped.alphaMask;
            kept.castShadow = dropped.castShadow;
            kept.pose       = dropped.pose;
            std::memcpy(kept.color, dropped.color, sizeof(kept.color));
            m_rolledBackParts.push_back(kept);
        }
        m_parts.resize(mark);
        rebuildPoseKeys();
        m_compiled   = false;
        m_culledMask = 0;
        m_depthCulledMask.store(0, std::memory_order_relaxed);
    }

    void SkinnedInstanceBuffer::rebuildPoseKeys()
    {
        m_poseKeys.clear();
        for (const Part& part : m_parts)
        {
            bool known = false;
            for (const AnimPose* pose : m_poseKeys)
            {
                if (pose == part.pose)
                {
                    known = true;
                    break;
                }
            }
            if (!known)
                m_poseKeys.push_back(part.pose);
        }
    }

    namespace
    {
        // Two submits are the same part when every field matches. A rollback drops stored parts and
        // the caller may submit them again; a part refused for capacity may be submitted again later
        // in the frame. Matching by content counts such a part once.
        bool samePart(const SkinnedPartSubmit& a, const SkinnedPartSubmit& b)
        {
            return a.mesh == b.mesh && a.material == b.material && a.pose == b.pose && a.population == b.population && a.alphaMask == b.alphaMask
                && a.castShadow == b.castShadow && std::memcmp(a.world.m_afEntry, b.world.m_afEntry, sizeof(a.world.m_afEntry)) == 0
                && std::memcmp(a.prevWorld.m_afEntry, b.prevWorld.m_afEntry, sizeof(a.prevWorld.m_afEntry)) == 0 && std::memcmp(a.color, b.color, sizeof(a.color)) == 0;
        }

        bool takeSamePart(std::vector<SkinnedPartSubmit>& list, const SkinnedPartSubmit& part)
        {
            for (size_t i = 0; i < list.size(); ++i)
            {
                if (samePart(list[i], part))
                {
                    list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                    return true;
                }
            }
            return false;
        }
    } // namespace

    bool SkinnedInstanceBuffer::submit(const SkinnedPartSubmit& part)
    {
        static bool loggedMissing = false;
        static bool loggedParts   = false;
        static bool loggedPalette = false; // configured limit, once per session
        if (!part.mesh || !part.pose)
        {
            logOnce(loggedMissing, "SkinnedInstanceBuffer: part missing mesh or pose");
            return false;
        }
        if (m_parts.size() >= m_partCapacity)
        {
            bool seen = false;
            for (const SkinnedPartSubmit& refused : m_refusedParts)
            {
                if (samePart(refused, part))
                {
                    seen = true;
                    break;
                }
            }
            if (!seen)
            {
                m_refusedParts.push_back(part);
                // Without a limit the next frame boundary grows the buffers, which logs. At the limit
                // they cannot grow, so say so once.
                if (m_partLimit != 0 && m_partCapacity >= m_partLimit)
                    logOnce(loggedParts, "SkinnedInstanceBuffer: skinned parts are at their configured limit");
            }
            // A part refused for the part cap can carry a pose no stored part uses. That pose counts
            // toward palette demand, so the palette grows at the same frame boundary as the parts.
            if (!hasPose(m_poseKeys, part.pose) && !hasPose(m_refusedPoses, part.pose))
                m_refusedPoses.push_back(part.pose);
            return false;
        }

        bool known = false;
        for (const AnimPose* pose : m_poseKeys)
        {
            if (pose == part.pose)
            {
                known = true;
                break;
            }
        }
        if (!known && m_poseKeys.size() >= m_paletteCapacity)
        {
            bool seen = false;
            for (const AnimPose* pose : m_refusedPoses)
            {
                if (pose == part.pose)
                {
                    seen = true;
                    break;
                }
            }
            if (!seen)
            {
                m_refusedPoses.push_back(part.pose);
                // Without a limit the next frame boundary grows the upload, which logs. At the limit
                // it cannot grow, so say so once.
                if (m_paletteLimit != 0 && m_paletteCapacity >= m_paletteLimit)
                    logOnce(loggedPalette, "SkinnedInstanceBuffer: palette upload is at its configured limit");
            }
            return false;
        }

        Part stored;
        stored.mesh       = part.mesh;
        stored.material   = part.material;
        stored.world      = part.world;
        stored.prevWorld  = part.prevWorld;
        stored.population = part.population;
        stored.alphaMask  = part.alphaMask;
        stored.castShadow = part.castShadow;
        stored.pose       = part.pose;
        stored.worldAabb  = part.worldAabb;
        std::memcpy(stored.color, part.color, sizeof(stored.color));
        m_parts.push_back(stored);
        // Stored again after a refusal or a rollback: it is already in the demand.
        if (!takeSamePart(m_refusedParts, part))
            takeSamePart(m_rolledBackParts, part);
        m_culledMask = 0;
        m_depthCulledMask.store(0, std::memory_order_relaxed);
        if (!known)
            m_poseKeys.push_back(part.pose);
        // A stored pose is counted through m_poseKeys; a refusal recorded for it earlier is spent.
        forgetPose(m_refusedPoses, part.pose);
        m_compiled = false;
        return true;
    }

    void SkinnedInstanceBuffer::compile() const
    {
        if (m_compiled)
            return;

        const auto partKey = [](const Part& part) {
            BatchKey key;
            key.population = static_cast<uint32_t>(part.population);
            key.meshKey    = part.mesh ? part.mesh->sortKey() : 0u;
            key.alphaMask  = part.alphaMask ? 1u : 0u;
            key.material   = part.material;
            return key;
        };

        m_instances.resize(m_parts.size());
        m_palettes.clear();
        std::vector<const AnimPose*> poses;
        poses.reserve(m_poseKeys.size());
        std::vector<uint32_t> paletteOf(m_parts.size(), 0u);
        for (uint32_t i = 0; i < static_cast<uint32_t>(m_parts.size()); ++i)
        {
            const AnimPose* pose = m_parts[i].pose;
            uint32_t        slot = static_cast<uint32_t>(poses.size());
            for (uint32_t p = 0; p < static_cast<uint32_t>(poses.size()); ++p)
            {
                if (poses[p] == pose)
                {
                    slot = p;
                    break;
                }
            }
            if (slot == poses.size())
            {
                poses.push_back(pose);
                m_palettes.push_back(copyPalette(*pose));
            }
            paletteOf[i] = slot;

            SkinnedInstanceGpu& gpu = m_instances[i];
            std::memcpy(gpu.world, m_parts[i].world.m_afEntry, sizeof(gpu.world));
            std::memcpy(gpu.prevWorld, m_parts[i].prevWorld.m_afEntry, sizeof(gpu.prevWorld));
            std::memcpy(gpu.color, m_parts[i].color, sizeof(gpu.color));
            gpu.paletteIndex = slot;
            gpu.pad[0] = gpu.pad[1] = gpu.pad[2] = 0u;
        }

        std::vector<uint32_t> order(m_parts.size());
        std::iota(order.begin(), order.end(), 0u);
        std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
            return batchKeyLess(partKey(m_parts[a]), partKey(m_parts[b]));
        });

        std::vector<uint32_t> gbatchOf(m_parts.size(), 0u);
        std::vector<uint32_t> dbatchOf(m_parts.size(), kNoDepthBatch);

        m_gbuffer.clear();
        m_gbufferIndices.resize(order.size());
        for (uint32_t i = 0; i < static_cast<uint32_t>(order.size()); ++i)
        {
            const uint32_t submitIndex = order[i];
            m_gbufferIndices[i]        = submitIndex;
            const BatchKey key         = partKey(m_parts[submitIndex]);
            if (m_gbuffer.empty() || !batchKeyEqual(m_gbuffer.back().key, key))
            {
                GBufferBatch batch;
                batch.key       = key;
                batch.itemBegin = i;
                batch.itemCount = 1;
                batch.mesh      = m_parts[submitIndex].mesh;
                m_gbuffer.push_back(batch);
            }
            else
                m_gbuffer.back().itemCount += 1;
            gbatchOf[submitIndex] = static_cast<uint32_t>(m_gbuffer.size() - 1);
        }

        m_depth.clear();
        m_depthIndices.clear();
        for (uint32_t submitIndex : order)
        {
            const Part& part = m_parts[submitIndex];
            if (!part.castShadow)
                continue;
            const BatchKey key     = partKey(part);
            const bool     newSpan = m_depth.empty() || m_depth.back().population != key.population || m_depth.back().meshKey != key.meshKey;
            if (newSpan)
            {
                DepthBatch batch;
                batch.population = key.population;
                batch.meshKey    = key.meshKey;
                batch.itemBegin  = static_cast<uint32_t>(m_depthIndices.size());
                batch.itemCount  = 1;
                batch.mesh       = part.mesh;
                m_depth.push_back(batch);
            }
            else
                m_depth.back().itemCount += 1;
            m_depthIndices.push_back(submitIndex);
            dbatchOf[submitIndex] = static_cast<uint32_t>(m_depth.size() - 1);
        }

        if (m_gpu && m_gpu->instancesMapped && m_gpu->palettesMapped && m_gpu->indicesMapped)
        {
            const uint32_t slot = m_frameIndex % kFrameSlots;
            if (!m_instances.empty())
            {
                auto* dst = reinterpret_cast<SkinnedInstanceGpu*>(m_gpu->instancesMapped) + static_cast<size_t>(slot) * m_partCapacity;
                std::memcpy(dst, m_instances.data(), m_instances.size() * sizeof(SkinnedInstanceGpu));
            }
            if (!m_palettes.empty())
            {
                auto* dst = reinterpret_cast<BonePaletteCB*>(m_gpu->palettesMapped) + static_cast<size_t>(slot) * m_paletteCapacity;
                std::memcpy(dst, m_palettes.data(), m_palettes.size() * sizeof(BonePaletteCB));
            }
            auto* indices = reinterpret_cast<uint32_t*>(m_gpu->indicesMapped) + static_cast<size_t>(slot) * m_partCapacity * 2u;
            if (!m_gbufferIndices.empty())
                std::memcpy(indices, m_gbufferIndices.data(), m_gbufferIndices.size() * sizeof(uint32_t));
            if (!m_depthIndices.empty())
                std::memcpy(indices + m_partCapacity, m_depthIndices.data(), m_depthIndices.size() * sizeof(uint32_t));
        }

        m_cullAabbs.resize(m_parts.size());
        for (uint32_t i = 0; i < static_cast<uint32_t>(m_parts.size()); ++i)
        {
            encodeCullAabb(m_parts[i].worldAabb, m_parts[i].castShadow, m_cullAabbs[i]);
            m_cullAabbs[i].gbufferBatch = gbatchOf[i];
            m_cullAabbs[i].depthBatch   = dbatchOf[i];
        }

        m_compiled = true;
    }

    uint32_t SkinnedInstanceBuffer::paletteCount() const
    {
        compile();
        return static_cast<uint32_t>(m_palettes.size());
    }

    uint32_t SkinnedInstanceBuffer::gbufferBatchCount() const
    {
        compile();
        return static_cast<uint32_t>(m_gbuffer.size());
    }

    uint32_t SkinnedInstanceBuffer::depthBatchCount() const
    {
        compile();
        return static_cast<uint32_t>(m_depth.size());
    }

    const GBufferBatch& SkinnedInstanceBuffer::gbufferBatch(uint32_t index) const
    {
        compile();
        static const GBufferBatch kEmpty{};
        if (index >= m_gbuffer.size())
            return kEmpty;
        return m_gbuffer[index];
    }

    const DepthBatch& SkinnedInstanceBuffer::depthBatch(uint32_t index) const
    {
        compile();
        static const DepthBatch kEmpty{};
        if (index >= m_depth.size())
            return kEmpty;
        return m_depth[index];
    }

    const SkinnedInstanceGpu* SkinnedInstanceBuffer::instances() const
    {
        compile();
        if (m_instances.empty())
            return nullptr;
        return m_instances.data();
    }

    const uint32_t* SkinnedInstanceBuffer::gbufferIndices() const
    {
        compile();
        if (m_gbufferIndices.empty())
            return nullptr;
        return m_gbufferIndices.data();
    }

    const uint32_t* SkinnedInstanceBuffer::depthIndices() const
    {
        compile();
        if (m_depthIndices.empty())
            return nullptr;
        return m_depthIndices.data();
    }

    const BonePaletteCB* SkinnedInstanceBuffer::uploadedPalettes(uint32_t frameSlot) const
    {
        compile();
        if (!m_gpu || !m_gpu->palettesMapped || frameSlot >= kFrameSlots)
            return nullptr;
        return reinterpret_cast<const BonePaletteCB*>(m_gpu->palettesMapped) + static_cast<size_t>(frameSlot) * m_paletteCapacity;
    }

    const SkinnedInstanceGpu* SkinnedInstanceBuffer::uploadedInstances(uint32_t frameSlot) const
    {
        compile();
        if (!m_gpu || !m_gpu->instancesMapped || frameSlot >= kFrameSlots)
            return nullptr;
        return reinterpret_cast<const SkinnedInstanceGpu*>(m_gpu->instancesMapped) + static_cast<size_t>(frameSlot) * m_partCapacity;
    }

    const MeshCullAabb* SkinnedInstanceBuffer::cullAabbs() const
    {
        compile();
        if (m_cullAabbs.empty())
            return nullptr;
        return m_cullAabbs.data();
    }

    uint32_t SkinnedInstanceBuffer::cullAabbCount() const
    {
        compile();
        return static_cast<uint32_t>(m_cullAabbs.size());
    }

    ID3D12Resource* SkinnedInstanceBuffer::cullArgumentResource(uint32_t frameSlot) const
    {
        if (!m_cull || frameSlot >= kFrameSlots)
            return nullptr;
        return m_cull->argumentResource(frameSlot);
    }

    ID3D12Resource* SkinnedInstanceBuffer::cullIndexResource(uint32_t frameSlot) const
    {
        if (!m_cull || frameSlot >= kFrameSlots)
            return nullptr;
        return m_cull->indexResource(frameSlot);
    }

    bool SkinnedInstanceBuffer::indirectFor(uint32_t viewIndex, uint64_t& indexVa, ID3D12Resource*& args, ID3D12CommandSignature*& signature) const
    {
        indexVa   = 0;
        args      = nullptr;
        signature = nullptr;
        if (!m_cull || viewIndex >= kMaxStaticViews)
            return false;
        const uint32_t bit = 1u << viewIndex;
        // Depth bit first so a cascade record does not read the camera mask main is updating.
        const bool depth = (m_depthCulledMask.load(std::memory_order_acquire) & bit) != 0;
        if (!depth && (m_culledMask & bit) == 0)
            return false;
        const CullResourceSet set = depth ? CullResourceSet::Depth : CullResourceSet::Camera;
        const uint32_t slot = m_frameIndex % kFrameSlots;
        indexVa             = m_cull->indexAddress(slot, viewIndex, set);
        args                = m_cull->argumentResource(slot, set);
        signature           = m_cull->signature();
        return indexVa != 0 && args != nullptr && signature != nullptr;
    }

    bool SkinnedInstanceBuffer::uploadCullFrame()
    {
        if (!cullReady())
            return false;

        compile();
        const uint32_t parts = static_cast<uint32_t>(m_cullAabbs.size());
        const uint32_t gb    = static_cast<uint32_t>(m_gbuffer.size());
        const uint32_t db    = static_cast<uint32_t>(m_depth.size());

        std::vector<GpuBatchRecord> gbuffer(gb);
        std::vector<GpuBatchRecord> depth(db);
        for (uint32_t i = 0; i < gb; ++i)
        {
            const GBufferBatch& batch = m_gbuffer[i];
            gbuffer[i].indexCount     = batch.mesh ? batch.mesh->indexCount() : 0u;
            gbuffer[i].itemBegin      = batch.itemBegin;
            gbuffer[i].itemCount      = batch.itemCount;
            gbuffer[i]._pad           = 0;
        }
        for (uint32_t i = 0; i < db; ++i)
        {
            const DepthBatch& batch = m_depth[i];
            depth[i].indexCount     = batch.mesh ? batch.mesh->indexCount() : 0u;
            depth[i].itemBegin      = batch.itemBegin;
            depth[i].itemCount      = batch.itemCount;
            depth[i]._pad           = 0;
        }

        const uint32_t        slot    = m_frameIndex % kFrameSlots;
        const MeshCullAabb*   aabbPtr = m_cullAabbs.empty() ? nullptr : m_cullAabbs.data();
        const GpuBatchRecord* gbPtr   = gbuffer.empty() ? nullptr : gbuffer.data();
        const GpuBatchRecord* dbPtr   = depth.empty() ? nullptr : depth.data();
        return m_cull->upload(slot, aabbPtr, parts, gbPtr, gb, dbPtr, db);
    }

    bool SkinnedInstanceBuffer::dispatchPreparedCull(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount, CullResourceSet set)
    {
        if (!cmd || !cullReady() || !views || viewCount == 0)
            return false;

        CullViewDesc   local[kMaxStaticViews];
        uint32_t       mask       = 0;
        const uint32_t localCount = prepareCullViews(views, viewCount, ViewKind::All, local, mask);
        if (localCount == 0)
            return false;

        const uint32_t slot = m_frameIndex % kFrameSlots;
        if (!m_cull->dispatch(cmd, slot, local, localCount, set, m_frameRing))
            return false;
        if (set == CullResourceSet::Depth)
            m_depthCulledMask.fetch_or(mask, std::memory_order_release);
        else
            m_culledMask |= mask;
        return true;
    }

    uint32_t SkinnedInstanceBuffer::prepareCullViews(const CullViewDesc* views, uint32_t viewCount, ViewKind kind, CullViewDesc* out, uint32_t& mask) const
    {
        mask = 0;
        if (!views || !out)
            return 0;
        compile();
        const uint32_t parts = static_cast<uint32_t>(m_cullAabbs.size());
        const uint32_t gb    = static_cast<uint32_t>(m_gbuffer.size());
        const uint32_t db    = static_cast<uint32_t>(m_depth.size());
        uint32_t       count = 0;
        for (uint32_t i = 0; i < viewCount && count < kMaxStaticViews; ++i)
        {
            if (views[i].viewIndex >= kMaxStaticViews)
                continue;
            const bool depth = views[i].useDepthBatch != 0;
            if ((kind == ViewKind::Camera && depth) || (kind == ViewKind::Depth && !depth))
                continue;
            const uint32_t batches = depth ? db : gb;
            if (batches == 0 || batches > m_partCapacity)
                continue;
            const uint32_t bit = 1u << views[i].viewIndex;
            if ((mask & bit) != 0)
                continue;
            CullViewDesc desc = views[i];
            desc.batchCount   = batches;
            desc.itemCount    = parts;
            out[count++]      = desc;
            mask |= bit;
        }
        return count;
    }

    bool SkinnedInstanceBuffer::uploadCullFrameOnce()
    {
        if (!m_cullUploaded)
        {
            m_cullUploaded = true;
            m_cullUploadOk = uploadCullFrame();
        }
        return m_cullUploadOk;
    }

    bool SkinnedInstanceBuffer::asyncShadowCullReady() const
    {
        return cullReady() && m_cull->asyncDepthReady();
    }

    uint32_t SkinnedInstanceBuffer::shadowCullViewCount(const CullViewDesc* views, uint32_t viewCount) const
    {
        if (!asyncShadowCullReady())
            return 0;
        CullViewDesc local[kMaxStaticViews];
        uint32_t     mask = 0;
        return prepareCullViews(views, viewCount, ViewKind::Depth, local, mask);
    }

    CullDepthBuffers SkinnedInstanceBuffer::depthCullBuffers() const
    {
        CullDepthBuffers out;
        if (!asyncShadowCullReady())
            return out;
        const uint32_t slot = m_frameIndex % kFrameSlots;
        out.args            = { m_cull->argumentResource(slot, CullResourceSet::Depth), m_cull->argumentBytes() };
        out.indices         = { m_cull->depthIndexResource(slot), m_cull->indexBytes() };
        out.counters        = { m_cull->depthCounterResource(slot), m_cull->counterBytes() };
        return out;
    }

    bool SkinnedInstanceBuffer::dispatchShadowCullDeclared(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount)
    {
        if (!cmd || !asyncShadowCullReady())
            return false;
        CullViewDesc   local[kMaxStaticViews];
        uint32_t       mask  = 0;
        const uint32_t count = prepareCullViews(views, viewCount, ViewKind::Depth, local, mask);
        if (count == 0 || !uploadCullFrameOnce())
            return false;
        if (!m_cull->dispatchDepthDeclared(cmd, m_frameIndex % kFrameSlots, local, count))
            return false;
        m_depthCulledMask.fetch_or(mask, std::memory_order_release);
        return true;
    }

    bool SkinnedInstanceBuffer::dispatchCameraCull(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount)
    {
        if (!cmd || !cullReady())
            return false;
        CullViewDesc   local[kMaxStaticViews];
        uint32_t       mask  = 0;
        const uint32_t count = prepareCullViews(views, viewCount, ViewKind::Camera, local, mask);
        if (count == 0 || !uploadCullFrameOnce())
            return false;
        return dispatchPreparedCull(cmd, local, count, CullResourceSet::Camera);
    }

    bool SkinnedInstanceBuffer::dispatchShadowCullLegacy(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount)
    {
        if (!cmd || !cullReady())
            return false;
        CullViewDesc   local[kMaxStaticViews];
        uint32_t       mask  = 0;
        const uint32_t count = prepareCullViews(views, viewCount, ViewKind::Depth, local, mask);
        if (count == 0 || !uploadCullFrameOnce())
            return false;
        return dispatchPreparedCull(cmd, local, count, CullResourceSet::Camera);
    }

    bool SkinnedInstanceBuffer::dispatchCull(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount)
    {
        m_culledMask = 0;
        m_depthCulledMask.store(0, std::memory_order_relaxed);
        if (!cmd || !cullReady() || !views || viewCount == 0)
            return false;
        if (!uploadCullFrame())
            return false;
        return dispatchPreparedCull(cmd, views, viewCount);
    }

    void SkinnedInstanceBuffer::recordGBuffer(ID3D12GraphicsCommandList* cmd, GpuResourceCache& gpu, StaticPopulation population, const float viewProj[16], const float prevViewProj[16]) const
    {
        if (!cmd || !isValid() || !viewProj || !prevViewProj)
            return;
        compile();
        const uint32_t populationId = static_cast<uint32_t>(population);
        bool           any          = false;
        for (const GBufferBatch& batch : m_gbuffer)
        {
            if (batch.key.population == populationId && batch.mesh && batch.mesh->valid() && batch.itemCount > 0)
            {
                any = true;
                break;
            }
        }
        if (!any)
            return;

        const uint32_t                  slot       = m_frameIndex % kFrameSlots;
        const D3D12_GPU_VIRTUAL_ADDRESS instances = m_gpu->instances->GetGPUVirtualAddress() + static_cast<UINT64>(slot) * m_partCapacity * sizeof(SkinnedInstanceGpu);
        D3D12_GPU_VIRTUAL_ADDRESS       indices   = m_gpu->indices->GetGPUVirtualAddress() + static_cast<UINT64>(slot) * m_partCapacity * 2u * sizeof(uint32_t);
        const D3D12_GPU_VIRTUAL_ADDRESS palettes  = m_gpu->palettes->GetGPUVirtualAddress() + static_cast<UINT64>(slot) * m_paletteCapacity * sizeof(BonePaletteCB);
        uint64_t                        culled    = 0;
        ID3D12Resource*                 args      = nullptr;
        ID3D12CommandSignature*         sig       = nullptr;
        // Camera view is view 0, the same index the static cull uses for the G-buffer.
        const bool indirect = indirectFor(0, culled, args, sig);
        if (indirect)
            indices = static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(culled);
        m_gpu->bindGBuffer(cmd);
        m_gpu->setGBufferBuffers(cmd, instances, indices, palettes);
        for (uint32_t i = 0; i < static_cast<uint32_t>(m_gbuffer.size()); ++i)
        {
            const GBufferBatch& batch = m_gbuffer[i];
            if (batch.key.population != populationId || !batch.mesh || !batch.mesh->valid() || batch.itemCount == 0)
                continue;
            MeshBatchConstants cb{};
            std::memcpy(cb.viewProj, viewProj, sizeof(cb.viewProj));
            std::memcpy(cb.prevViewProj, prevViewProj, sizeof(cb.prevViewProj));
            fillBatchScalars(gpu, batch.key.material, cb);
            cb.baseIndex = batch.itemBegin;
            cb.pad       = 0u;
            m_gpu->setGBufferConstants(cmd, cb);
            gpu.bindMaterial(cmd, batch.key.material, SkinnedInstanceBuffer::kGbMaterial);
            if (indirect)
                batch.mesh->drawIndirect(cmd, sig, args, m_cull->argumentOffset(0, i));
            else
                batch.mesh->drawInstanced(cmd, batch.itemCount);
        }
    }

    void SkinnedInstanceBuffer::recordDepth(ID3D12GraphicsCommandList* cmd, uint32_t viewIndex, const float lightViewProj[16]) const
    {
        if (!cmd || !isValid() || !lightViewProj)
            return;
        compile();
        bool any = false;
        for (const DepthBatch& batch : m_depth)
        {
            if (batch.mesh && batch.mesh->valid() && batch.itemCount > 0)
            {
                any = true;
                break;
            }
        }
        if (!any)
            return;

        const uint32_t                  slot      = m_frameIndex % kFrameSlots;
        const D3D12_GPU_VIRTUAL_ADDRESS instances = m_gpu->instances->GetGPUVirtualAddress() + static_cast<UINT64>(slot) * m_partCapacity * sizeof(SkinnedInstanceGpu);
        D3D12_GPU_VIRTUAL_ADDRESS       indices   = m_gpu->indices->GetGPUVirtualAddress() + (static_cast<UINT64>(slot) * m_partCapacity * 2u + m_partCapacity) * sizeof(uint32_t);
        const D3D12_GPU_VIRTUAL_ADDRESS palettes  = m_gpu->palettes->GetGPUVirtualAddress() + static_cast<UINT64>(slot) * m_paletteCapacity * sizeof(BonePaletteCB);
        uint64_t                        culled    = 0;
        ID3D12Resource*                 args      = nullptr;
        ID3D12CommandSignature*         sig       = nullptr;
        const bool                      indirect  = indirectFor(viewIndex, culled, args, sig);
        if (indirect)
            indices = static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(culled);
        m_gpu->bindDepth(cmd);
        m_gpu->setDepthBuffers(cmd, instances, indices, palettes);
        for (uint32_t i = 0; i < static_cast<uint32_t>(m_depth.size()); ++i)
        {
            const DepthBatch& batch = m_depth[i];
            if (!batch.mesh || !batch.mesh->valid() || batch.itemCount == 0)
                continue;
            MeshDepthBatchConstants cb{};
            std::memcpy(cb.lightViewProj, lightViewProj, sizeof(cb.lightViewProj));
            cb.baseIndex = batch.itemBegin;
            cb.pad[0] = cb.pad[1] = cb.pad[2] = 0u;
            m_gpu->setDepthConstants(cmd, cb);
            if (indirect)
                batch.mesh->drawIndirect(cmd, sig, args, m_cull->argumentOffset(viewIndex, i));
            else
                batch.mesh->drawInstanced(cmd, batch.itemCount);
        }
    }

} // namespace Dark
