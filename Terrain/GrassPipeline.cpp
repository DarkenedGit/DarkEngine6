#include "Terrain/GrassPipeline.h"

#include "Core/HrCheck.h"
#include "Core/Log.h"
#include "Render/DepthState.h"
#include "Render/EnhancedBarrierEmitter.h"
#include "Render/Profile.h"
#include "Render/Renderer.h"
#include "Render/ShaderCompile.h"
#include "Terrain/GrassMesh.h"
#include "Terrain/TerrainLodFile.h"

#include <cstring>

namespace Dark
{
    namespace
    {
        static_assert(Renderer::kFrameCount == Terrain::kGrassFrameSlots, "grass upload slots");

        constexpr uint64_t kCbStride = Terrain::kGrassFrameCbStride;

        ComPtr<ID3D12Resource> createUpload(ID3D12Device* device, UINT64 bytes, const char* what)
        {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width            = bytes;
            desc.Height           = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.SampleDesc       = { 1, 0 };
            desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> res;
            if (FailedHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&res)), what))
                return nullptr;
            return res;
        }

        ComPtr<ID3D12Resource> createDefault(ID3D12Device* device, UINT64 bytes, const char* what)
        {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width            = bytes;
            desc.Height           = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.SampleDesc       = { 1, 0 };
            desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> res;
            // Buffers are created in COMMON; any other initial state is ignored with a warning.
            if (FailedHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&res)), what))
                return nullptr;
            return res;
        }

        constexpr D3D12_RESOURCE_STATES kBladeRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

    } // namespace

    GrassPipeline::GrassPipeline() = default;

    GrassPipeline::~GrassPipeline()
    {
        destroy();
    }

    bool GrassPipeline::fail(const char* why)
    {
        if (why && why[0])
            DE_LOG_ERROR(LogCategory::Render, "GrassPipeline::create: {}", why);
        destroy();
        return false;
    }

    bool GrassPipeline::create(Renderer& renderer)
    {
        destroy();
        ID3D12Device* device = renderer.device();
        if (!device)
        {
            DE_LOG_ERROR(LogCategory::Render, "GrassPipeline::create: null device");
            return false;
        }
        m_renderer = &renderer;

        for (int lod = 0; lod < 3; ++lod)
        {
            MeshData data;
            if (!Terrain::buildGrassBladeMesh(lod, data))
                return fail("blade mesh");
            if (!Mesh::tryCreate(renderer, data, m_mesh[lod]))
                return fail("Mesh::tryCreate");
        }

        D3D12_ROOT_PARAMETER params[5]{};
        params[kRootCb].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[kRootCb].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRootCb].Descriptor.ShaderRegister = 0;
        params[kRootCb].Descriptor.RegisterSpace  = 0;

        params[kRootBlades].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRootBlades].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        params[kRootBlades].Descriptor.ShaderRegister = 0;
        params[kRootBlades].Descriptor.RegisterSpace  = 0;

        params[kRootWind].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRootWind].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        params[kRootWind].Descriptor.ShaderRegister = 1;
        params[kRootWind].Descriptor.RegisterSpace  = 0;

        params[kRootBase].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[kRootBase].ShaderVisibility         = D3D12_SHADER_VISIBILITY_VERTEX;
        params[kRootBase].Constants.ShaderRegister = 1;
        params[kRootBase].Constants.RegisterSpace  = 0;
        params[kRootBase].Constants.Num32BitValues = kRootBaseDwords;

        params[kRootIndices].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRootIndices].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
        params[kRootIndices].Descriptor.ShaderRegister = 2;
        params[kRootIndices].Descriptor.RegisterSpace  = 0;

        D3D12_ROOT_SIGNATURE_DESC rootDesc{};
        rootDesc.NumParameters = 5;
        rootDesc.pParameters   = params;
        rootDesc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> rsBlob;
        ComPtr<ID3DBlob> rsErr;
        if (FailedHr(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr), "D3D12SerializeRootSignature (grass)"))
        {
            if (rsErr)
                DE_LOG_ERROR(LogCategory::Render, "Grass root signature: {}", static_cast<const char*>(rsErr->GetBufferPointer()));
            return fail("root signature");
        }
        if (FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&m_root)), "CreateRootSignature (grass)"))
            return fail("CreateRootSignature");
        m_root->SetName(L"DE.Grass.Root");

        ComPtr<ID3DBlob> ps;
        if (!compileShaderFromContent("shaders/GrassGBuffer.hlsl", "PSMain", ShaderStage::Pixel, ps))
            return fail("pixel shader");
        D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        const wchar_t* psoNames[4] = {
            L"DE.Grass.PsoLod0",
            L"DE.Grass.PsoLod1",
            L"DE.Grass.PsoLod2",
            L"DE.Grass.PsoLod3",
        };
        const char* lodDefs[4] = { "0", "1", "2", "3" };

        for (int lod = 0; lod < 4; ++lod)
        {
            D3D_SHADER_MACRO macros[2]{};
            macros[0].Name       = "GRASS_LOD";
            macros[0].Definition = lodDefs[lod];

            ComPtr<ID3DBlob> vs;
            if (!compileShaderFromContent("shaders/GrassGBuffer.hlsl", "VSMain", ShaderStage::Vertex, vs, macros))
                return fail("vertex shader");

            D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
            psoDesc.pRootSignature                                   = m_root.Get();
            psoDesc.VS                                               = { vs->GetBufferPointer(), vs->GetBufferSize() };
            psoDesc.PS                                               = { ps->GetBufferPointer(), ps->GetBufferSize() };
            psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            psoDesc.BlendState.RenderTarget[1].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            psoDesc.BlendState.RenderTarget[2].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            psoDesc.BlendState.RenderTarget[3].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            psoDesc.SampleMask                                       = UINT_MAX;
            psoDesc.RasterizerState.FillMode                         = D3D12_FILL_MODE_SOLID;
            psoDesc.RasterizerState.CullMode                         = D3D12_CULL_MODE_NONE;
            psoDesc.RasterizerState.FrontCounterClockwise            = TRUE;
            psoDesc.RasterizerState.DepthClipEnable                  = TRUE;
            psoDesc.DepthStencilState.DepthEnable                    = TRUE;
            psoDesc.DepthStencilState.DepthWriteMask                 = D3D12_DEPTH_WRITE_MASK_ALL;
            psoDesc.DepthStencilState.DepthFunc                      = sceneDepthFunc();
            psoDesc.DepthStencilState.StencilEnable                  = FALSE;
            psoDesc.InputLayout                                      = { inputLayout, _countof(inputLayout) };
            psoDesc.PrimitiveTopologyType                            = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            psoDesc.NumRenderTargets                                 = 4;
            psoDesc.RTVFormats[0]                                    = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            psoDesc.RTVFormats[1]                                    = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.RTVFormats[2]                                    = DXGI_FORMAT_R16G16_FLOAT;
            psoDesc.RTVFormats[3]                                    = DXGI_FORMAT_R8_UNORM;
            psoDesc.DSVFormat                                        = DXGI_FORMAT_D32_FLOAT;
            psoDesc.SampleDesc                                       = { 1, 0 };

            if (FailedHr(device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&m_pso[lod])), "CreateGraphicsPipelineState (grass)"))
                return fail("graphics PSO");
            m_pso[lod]->SetName(psoNames[lod]);
            if (!createSurfaceTagPipelineState(device, psoDesc, "shaders/GrassGBuffer.hlsl", "3", m_psoSurfaceTag[lod],
                                               "CreateGraphicsPipelineState (grass surface tag)"))
                return fail("surface tag graphics PSO");
        }

        const Terrain::GrassRegionBudget budget = Terrain::grassRegionBudget();
        m_bladeCap = budget.bladeCap;
        m_windSlots = budget.residentTiles;
        for (int lod = 0; lod < 4; ++lod)
            m_lodSlots[lod] = budget.slots[lod];
        m_bladeSlice = static_cast<uint64_t>(m_bladeCap) * sizeof(Terrain::GrassBlade);
        m_windSlice  = static_cast<uint64_t>(m_windSlots) * sizeof(Terrain::GrassTileWind);
        if (m_bladeCap == 0 || m_windSlots == 0)
            return fail("grass region budget is empty");

        // Blades live once in GPU memory. Only the staging ring, wind and constants are CPU-visible.
        m_blades = createDefault(device, m_bladeSlice, "CreateCommittedResource grass blades");
        m_stage  = createUpload(device, kUploadBytesPerFrame * Renderer::kFrameCount, "CreateCommittedResource grass staging");
        m_wind   = createUpload(device, m_windSlice * Renderer::kFrameCount, "CreateCommittedResource grass wind");
        m_cb     = createUpload(device, kCbStride * Renderer::kFrameCount, "CreateCommittedResource grass constants");
        if (!m_blades || !m_stage || !m_wind || !m_cb)
            return fail("grass buffers");
        m_bladeState = D3D12_RESOURCE_STATE_COMMON;
        // A new buffer holds nothing, so every slot is pending. The first draws trim this to the extent.
        for (int lod = 0; lod < 4; ++lod)
        {
            m_pending[lod].clear();
            m_pending[lod].add(0, m_lodSlots[lod]);
        }

        if (FailedHr(m_stage->Map(0, nullptr, reinterpret_cast<void**>(&m_stageMap)), "Map grass staging") ||
            FailedHr(m_wind->Map(0, nullptr, reinterpret_cast<void**>(&m_windMap)), "Map grass wind") || FailedHr(m_cb->Map(0, nullptr, reinterpret_cast<void**>(&m_cbMap)), "Map grass constants"))
            return fail("map upload");

        std::memset(m_windMap, 0, static_cast<size_t>(m_windSlice * Renderer::kFrameCount));
        std::memset(m_cbMap, 0, static_cast<size_t>(kCbStride * Renderer::kFrameCount));
        m_bladeGpu = m_blades->GetGPUVirtualAddress();
        m_windGpu  = m_wind->GetGPUVirtualAddress();
        m_cbGpu    = m_cb->GetGPUVirtualAddress();

        m_blades->SetName(L"DE.Grass.Blades");
        m_stage->SetName(L"DE.Grass.Staging");
        m_wind->SetName(L"DE.Grass.Wind");
        m_cb->SetName(L"DE.Grass.Constants");

        // LOD-local 0,1,2,... inside each span. The vertex shader adds baseIndex, so a global identity is wrong for LOD 1+.
        const UINT64 identityBytes = static_cast<UINT64>(m_bladeCap) * sizeof(uint32_t);
        m_identity      = createDefault(device, identityBytes, "CreateCommittedResource grass identity");
        m_identityStage = createUpload(device, identityBytes, "CreateCommittedResource grass identity staging");
        if (!m_identity || !m_identityStage)
            return fail("identity indices");
        uint32_t* identity = nullptr;
        if (FailedHr(m_identityStage->Map(0, nullptr, reinterpret_cast<void**>(&identity)), "Map grass identity"))
            return fail("identity indices");
        uint32_t cursor = 0;
        for (int lod = 0; lod < 4; ++lod)
        {
            const uint32_t slots = m_lodSlots[lod];
            for (uint32_t i = 0; i < slots; ++i)
                identity[cursor + i] = i;
            cursor += slots;
        }
        m_identityStage->Unmap(0, nullptr);
        DE_ASSERT(cursor == m_bladeCap);
        m_identityGpu = m_identity->GetGPUVirtualAddress();
        m_identity->SetName(L"DE.Grass.Identity");

        DE_ASSERT(m_mesh[0].indexCount() == 24u);
        DE_ASSERT(m_mesh[1].indexCount() == 12u);
        DE_ASSERT(m_mesh[2].indexCount() == 6u);

        m_valid = true;
        DE_LOG_INFO(
            LogCategory::Render,
            "GrassPipeline: ready ({} blades, tiles {}/{}/{}/{}, resident {}, {} slices)",
            m_bladeCap,
            budget.tiles[0],
            budget.tiles[1],
            budget.tiles[2],
            budget.tiles[3],
            m_windSlots,
            Renderer::kFrameCount);
        return true;
    }

    void GrassPipeline::destroy()
    {
        if (m_stage && m_stageMap)
            m_stage->Unmap(0, nullptr);
        if (m_wind && m_windMap)
            m_wind->Unmap(0, nullptr);
        if (m_cb && m_cbMap)
            m_cb->Unmap(0, nullptr);
        m_stageMap = nullptr;
        m_windMap  = nullptr;
        m_cbMap    = nullptr;

        if (m_renderer)
        {
            for (int i = 0; i < 3; ++i)
                m_mesh[i].deferRelease(*m_renderer);
            m_renderer->deferRelease(m_root.Get());
            for (int i = 0; i < 4; ++i)
            {
                m_renderer->deferRelease(m_pso[i].Get());
                m_renderer->deferRelease(m_psoSurfaceTag[i].Get());
            }
            m_renderer->deferRelease(m_blades.Get());
            m_renderer->deferRelease(m_stage.Get());
            m_renderer->deferRelease(m_identityStage.Get());
            m_renderer->deferRelease(m_wind.Get());
            m_renderer->deferRelease(m_cb.Get());
            m_renderer->deferRelease(m_identity.Get());
        }
        else
        {
            for (int i = 0; i < 3; ++i)
                m_mesh[i] = Mesh{};
        }

        m_root.Reset();
        for (int i = 0; i < 4; ++i)
        {
            m_pso[i].Reset();
            m_psoSurfaceTag[i].Reset();
        }
        m_writeSurfaceTag = false;
        m_blades.Reset();
        m_stage.Reset();
        m_identityStage.Reset();
        m_bladeState = D3D12_RESOURCE_STATE_COMMON;
        for (Terrain::GrassRangeSet& pending : m_pending)
            pending.clear();
        m_wind.Reset();
        m_cb.Reset();
        m_bladeGpu    = 0;
        m_windGpu     = 0;
        m_cbGpu       = 0;
        m_identity.Reset();
        m_identityGpu = 0;
        m_bladeSlice  = 0;
        m_windSlice   = 0;
        m_bladeCap    = 0;
        m_windSlots   = 0;
        for (int i = 0; i < 4; ++i)
            m_lodSlots[i] = 0;
        m_renderer = nullptr;
        m_valid    = false;
    }


    bool GrassPipeline::draw(ID3D12GraphicsCommandList* cmd, Renderer& renderer, const GrassLodSpan lods[4], const Terrain::GrassTileWind* tileWind, uint32_t tileCount,
                             const Terrain::GrassFrameConstants& frame, const Terrain::GrassTileDraw* tiles, uint32_t tileDraws)
    {
        if (!cmd || !m_valid || !lods || !m_stageMap || !m_windMap || !m_cbMap)
            return false;

        // Each tile draw is that tile's contiguous blades. SV_InstanceID starts at 0, so the span
        // begin is added to the identity base. StartInstanceLocation stays 0.
        const uint32_t slot = renderer.frameIndex() % Terrain::kGrassFrameSlots;

        uint32_t                  counts[4]{};
        uint32_t                  lodBase[4]{};
        D3D12_GPU_VIRTUAL_ADDRESS bladeVa[4]{};
        uint32_t                  bladeCursor = 0;
        for (int lod = 0; lod < 4; ++lod)
        {
            const uint32_t slots = m_lodSlots[lod];
            uint32_t       count = lods[lod].blades ? lods[lod].count : 0u;
            if (count > slots)
                count = slots;
            // Slots past the extent hold no tile, so there is nothing to copy for them.
            m_pending[lod].clampTo(count);
            counts[lod]  = count;
            lodBase[lod] = bladeCursor;
            bladeVa[lod] = m_bladeGpu + static_cast<uint64_t>(bladeCursor) * sizeof(Terrain::GrassBlade);
            bladeCursor += slots;
        }

        if (m_identityStage)
        {
            recordTransition(cmd, m_identity.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            cmd->CopyBufferRegion(m_identity.Get(), 0, m_identityStage.Get(), 0, static_cast<UINT64>(m_bladeCap) * sizeof(uint32_t));
            recordTransition(cmd, m_identity.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kBladeRead);
            renderer.deferRelease(m_identityStage.Get());
            m_identityStage.Reset();
        }

        // Near LODs first. Ranges that do not fit stay pending for the next frame. Ranges already pending
        // upload before this frame's dirty set is merged, so a compaction that re-dirties a prefix larger
        // than the budget cannot keep restarting the copy at the front and starve the pending tail.
        constexpr uint32_t kBladeBytes = static_cast<uint32_t>(sizeof(Terrain::GrassBlade));
        const uint64_t     stageBase   = static_cast<uint64_t>(slot) * kUploadBytesPerFrame;
        uint32_t           budget      = static_cast<uint32_t>(kUploadBytesPerFrame / kBladeBytes);
        uint64_t           stageOff    = 0;
        bool               copying     = false;
        const auto         uploadPending = [&]()
        {
            for (int lod = 0; lod < 4 && budget > 0; ++lod)
            {
                Terrain::GrassBladeRange range;
                while (budget > 0 && m_pending[lod].popFront(budget, range))
                {
                    if (!copying)
                    {
                        recordTransition(cmd, m_blades.Get(), m_bladeState, D3D12_RESOURCE_STATE_COPY_DEST);
                        m_bladeState = D3D12_RESOURCE_STATE_COPY_DEST;
                        copying      = true;
                    }
                    const uint64_t bytes = static_cast<uint64_t>(range.count) * kBladeBytes;
                    std::memcpy(m_stageMap + stageBase + stageOff, lods[lod].blades + range.begin, static_cast<size_t>(bytes));
                    const uint64_t dst = static_cast<uint64_t>(lodBase[lod] + range.begin) * kBladeBytes;
                    cmd->CopyBufferRegion(m_blades.Get(), dst, m_stage.Get(), stageBase + stageOff, bytes);
                    stageOff += bytes;
                    budget -= range.count;
                }
            }
        };
        uploadPending();
        for (int lod = 0; lod < 4; ++lod)
        {
            if (const Terrain::GrassRangeSet* dirty = lods[lod].dirty)
            {
                for (uint32_t i = 0; i < dirty->size(); ++i)
                    m_pending[lod].add(dirty->data()[i].begin, dirty->data()[i].count);
            }
            m_pending[lod].clampTo(counts[lod]);
        }
        uploadPending();
        if (m_bladeState != kBladeRead)
        {
            recordTransition(cmd, m_blades.Get(), m_bladeState, kBladeRead);
            m_bladeState = kBladeRead;
        }

        uint32_t windCount = 0;
        uint8_t* windDst   = m_windMap + slot * m_windSlice;
        std::memset(windDst, 0, static_cast<size_t>(m_windSlice));
        if (tileWind && tileCount > 0)
        {
            windCount = tileCount < m_windSlots ? tileCount : m_windSlots;
            std::memcpy(windDst, tileWind, sizeof(Terrain::GrassTileWind) * windCount);
        }

        std::memcpy(m_cbMap + slot * kCbStride, &frame, sizeof(frame));

        const GpuScope scope(cmd, "Grass", ProfileColor::Grass);
        cmd->SetGraphicsRootSignature(m_root.Get());
        cmd->SetGraphicsRootConstantBufferView(kRootCb, m_cbGpu + slot * kCbStride);
        cmd->SetGraphicsRootShaderResourceView(kRootWind, m_windGpu + slot * m_windSlice);
        cmd->SetGraphicsRootShaderResourceView(kRootIndices, m_identityGpu);

        if (!tiles || tileDraws == 0)
            return true;

        for (int lod = 0; lod < 4; ++lod)
        {
            if (counts[lod] == 0)
                continue;
            bool           bound      = false;
            const int      meshIndex  = lod < 2 ? lod : 2;
            for (uint32_t i = 0; i < tileDraws; ++i)
            {
                const Terrain::GrassTileDraw& tile = tiles[i];
                if (tile.lod != lod || tile.count == 0)
                    continue;
                if (tile.begin >= counts[lod] || tile.count > counts[lod] - tile.begin)
                    continue;
                // Its slots are not in GPU memory yet.
                if (m_pending[lod].overlaps(tile.begin, tile.count))
                    continue;
                if (!bound)
                {
                    cmd->SetPipelineState((m_writeSurfaceTag && m_psoSurfaceTag[lod]) ? m_psoSurfaceTag[lod].Get()
                        : m_pso[lod].Get());
                    cmd->SetGraphicsRootShaderResourceView(kRootBlades, bladeVa[lod]);
                    bound = true;
                }
                const uint32_t baseWords[kRootBaseDwords] = { lodBase[lod] + tile.begin, 0u, 0u, 0u };
                cmd->SetGraphicsRoot32BitConstants(kRootBase, kRootBaseDwords, baseWords, 0);
                m_mesh[meshIndex].drawInstanced(cmd, tile.count);
            }
        }
        return true;
    }

} // namespace Dark
