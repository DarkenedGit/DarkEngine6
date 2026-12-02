#include "Ui/RmlUiRender.h"
#include "Ui/RmlUiPlatform.h"

#include "Assets/Image.h"
#include "Core/Log.h"
#include "Render/EnhancedBarrierEmitter.h"
#include "Render/Renderer.h"
#include "Render/ShaderCompile.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core.h>
#pragma warning(pop)

namespace RmlUiDetail
{

    namespace
    {

        struct GpuVertex
        {
            float x, y;
            float r, g, b, a;
            float u, v;
        };

        static_assert(sizeof(GpuVertex) == 32, "RmlUi vertex stride");

        // GL3 clip mask: color draws test EQUAL. Set/SetInverse replace the stencil ref. Intersect increments.
        D3D12_DEPTH_STENCIL_DESC stencilState(D3D12_COMPARISON_FUNC func, D3D12_STENCIL_OP pass)
        {
            D3D12_DEPTH_STENCIL_DESC desc{};
            desc.DepthEnable                  = FALSE;
            desc.DepthWriteMask               = D3D12_DEPTH_WRITE_MASK_ZERO;
            desc.StencilEnable                = TRUE;
            desc.StencilReadMask              = 0xFF;
            desc.StencilWriteMask             = 0xFF;
            desc.FrontFace.StencilFailOp      = D3D12_STENCIL_OP_KEEP;
            desc.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
            desc.FrontFace.StencilPassOp      = pass;
            desc.FrontFace.StencilFunc        = func;
            desc.BackFace                     = desc.FrontFace;
            return desc;
        }

        void setProjection(float* m, float width, float height)
        {
            std::memset(m, 0, sizeof(float) * 16);
            m[0]  = 2.0f / width;
            m[5]  = -2.0f / height;
            m[10] = 1.0f / 20000.0f;
            m[12] = -1.0f;
            m[13] = 1.0f;
            m[14] = 0.5f;
            m[15] = 1.0f;
        }

        // One persistently mapped upload buffer. UploadPool places geometry and gradient constants in it.
        ComPtr<ID3D12Resource> createUploadPage(ID3D12Device* device, uint64_t size, uint8_t** mappedOut)
        {
            ComPtr<ID3D12Resource> resource;
            *mappedOut = nullptr;
            if (!device || size == 0)
                return resource;
            const char* what = "RmlUi upload page";

            D3D12_HEAP_PROPERTIES heap{};
            heap.Type                 = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width            = size;
            desc.Height           = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.SampleDesc.Count = 1;
            desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            if (failedHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&resource)), what))
            {
                resource.Reset();
                return resource;
            }

            // Upload heaps may stay mapped for the resource's lifetime.
            void* mapped = nullptr;
            if (failedHr(resource->Map(0, nullptr, &mapped), what) || !mapped)
            {
                resource.Reset();
                return resource;
            }
            resource->SetName(L"DE.RmlUiUploadPage");
            *mappedOut = static_cast<uint8_t*>(mapped);
            return resource;
        }

        bool premultiplyStraight(const Dark::Image& image, std::vector<uint8_t>& out)
        {
            if (image.format() != Dark::ImageFormat::RGBA8 || !image.pixels() || image.width() == 0 || image.height() == 0)
                return false;
            const uint32_t w        = image.width();
            const uint32_t h        = image.height();
            const uint32_t srcPitch = image.rowPitchBytes();
            if (srcPitch < w * 4u)
                return false;
            out.resize(static_cast<size_t>(w) * h * 4u);
            const uint8_t* src = image.pixels();
            uint8_t*       dst = out.data();
            for (uint32_t y = 0; y < h; ++y)
            {
                const uint8_t* row = src + static_cast<size_t>(y) * srcPitch;
                for (uint32_t x = 0; x < w; ++x)
                {
                    const uint8_t* p = row + static_cast<size_t>(x) * 4u;
                    const unsigned a = p[3];
                    dst[0]           = static_cast<uint8_t>((p[0] * a) / 255u);
                    dst[1]           = static_cast<uint8_t>((p[1] * a) / 255u);
                    dst[2]           = static_cast<uint8_t>((p[2] * a) / 255u);
                    dst[3]           = p[3];
                    dst += 4;
                }
            }
            return true;
        }

    } // namespace

    bool failedHr(HRESULT hr, const char* what)
    {
        if (SUCCEEDED(hr))
            return false;
        DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: {} failed (HRESULT 0x{:08X})", what, static_cast<unsigned>(hr));
        return true;
    }

    void setIdentity(float* m)
    {
        std::memset(m, 0, sizeof(float) * 16);
        m[0] = m[5] = m[10] = m[15] = 1.0f;
    }

    // Column-major: index = column * 4 + row. out = a * b.
    void multiply(const float* a, const float* b, float* out)
    {
        float result[16];
        for (int col = 0; col < 4; ++col)
        {
            for (int row = 0; row < 4; ++row)
            {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k)
                    sum += a[k * 4 + row] * b[col * 4 + k];
                result[col * 4 + row] = sum;
            }
        }
        std::memcpy(out, result, sizeof(result));
    }

    bool RmlRender::createPipeline(Dark::Renderer& renderer)
    {
        releaseGpu(renderer);
        ID3D12Device* device = renderer.device();
        if (!device)
        {
            DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: renderer has no device");
            return false;
        }

        D3D12_DESCRIPTOR_RANGE srvRanges[2]{};
        srvRanges[0].RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRanges[0].NumDescriptors                    = 1;
        srvRanges[0].BaseShaderRegister                = 0;
        srvRanges[0].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        srvRanges[1]                                   = srvRanges[0];
        srvRanges[1].BaseShaderRegister                = 1;

        D3D12_ROOT_PARAMETER params[4]{};
        params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.Num32BitValues = 32;

        params[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges   = &srvRanges[0];

        params[2].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[2].ShaderVisibility          = D3D12_SHADER_VISIBILITY_PIXEL;
        params[2].Descriptor.ShaderRegister = 1;

        // t1 is the mask-image coverage texture. Shaders that do not sample it leave this table unset.
        params[3].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
        params[3].DescriptorTable.NumDescriptorRanges = 1;
        params[3].DescriptorTable.pDescriptorRanges   = &srvRanges[1];

        D3D12_STATIC_SAMPLER_DESC samp{};
        samp.Filter           = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.AddressV         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.AddressW         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.MaxLOD           = D3D12_FLOAT32_MAX;
        samp.ShaderRegister   = 0;
        samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters     = 4;
        rsDesc.pParameters       = params;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers   = &samp;
        rsDesc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> rsBlob;
        ComPtr<ID3DBlob> rsErr;
        if (failedHr(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr), "D3D12SerializeRootSignature"))
        {
            if (rsErr)
                DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi root signature: {}", static_cast<const char*>(rsErr->GetBufferPointer()));
            return false;
        }
        if (failedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&m_root)), "CreateRootSignature"))
            return false;

        ComPtr<ID3DBlob> vs;
        ComPtr<ID3DBlob> ps;
        if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "VSMain", Dark::ShaderStage::Vertex, vs)
            || !Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSMain", Dark::ShaderStage::Pixel, ps))
        {
            m_root.Reset();
            return false;
        }

        D3D12_INPUT_ELEMENT_DESC layout[3]{};
        layout[0].SemanticName      = "POSITION";
        layout[0].Format            = DXGI_FORMAT_R32G32_FLOAT;
        layout[0].InputSlotClass    = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        layout[1].SemanticName      = "COLOR";
        layout[1].Format            = DXGI_FORMAT_R32G32B32A32_FLOAT;
        layout[1].AlignedByteOffset = 8;
        layout[1].InputSlotClass    = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        layout[2].SemanticName      = "TEXCOORD";
        layout[2].Format            = DXGI_FORMAT_R32G32_FLOAT;
        layout[2].AlignedByteOffset = 24;
        layout[2].InputSlotClass    = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature                        = m_root.Get();
        pso.VS                                    = { vs->GetBufferPointer(), vs->GetBufferSize() };
        pso.PS                                    = { ps->GetBufferPointer(), ps->GetBufferSize() };
        pso.SampleMask                            = UINT_MAX;
        pso.BlendState.RenderTarget[0].BlendEnable           = TRUE;
        pso.BlendState.RenderTarget[0].SrcBlend              = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlend             = D3D12_BLEND_INV_SRC_ALPHA;
        pso.BlendState.RenderTarget[0].BlendOp               = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].SrcBlendAlpha         = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
        pso.BlendState.RenderTarget[0].BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.RasterizerState.FillMode              = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode              = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable       = TRUE;
        pso.DepthStencilState.DepthEnable         = FALSE;
        pso.DepthStencilState.DepthWriteMask      = D3D12_DEPTH_WRITE_MASK_ZERO;
        pso.InputLayout                           = { layout, 3 };
        pso.PrimitiveTopologyType                 = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets                      = 1;
        pso.RTVFormats[0]                         = DXGI_FORMAT_R8G8B8A8_UNORM;
        pso.DSVFormat                             = DXGI_FORMAT_UNKNOWN;
        pso.SampleDesc                            = { 1, 0 };

        if (failedHr(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pso)), "CreateGraphicsPipelineState"))
        {
            m_root.Reset();
            return false;
        }
        m_root->SetName(L"DE.RmlUiRoot");
        m_pso->SetName(L"DE.RmlUiPso");

        const D3D12_DEPTH_STENCIL_DESC depthEqual   = stencilState(D3D12_COMPARISON_FUNC_EQUAL, D3D12_STENCIL_OP_KEEP);
        const D3D12_DEPTH_STENCIL_DESC depthReplace = stencilState(D3D12_COMPARISON_FUNC_ALWAYS, D3D12_STENCIL_OP_REPLACE);
        const D3D12_DEPTH_STENCIL_DESC depthIncr    = stencilState(D3D12_COMPARISON_FUNC_ALWAYS, D3D12_STENCIL_OP_INCR_SAT);
        const bool                     clipOk      = createExtraPso(device, vs.Get(), ps.Get(), layout, static_cast<UINT8>(D3D12_COLOR_WRITE_ENABLE_ALL), depthEqual, m_psoClip, L"DE.RmlUiPsoClip")
            && createExtraPso(device, vs.Get(), ps.Get(), layout, 0, depthReplace, m_psoMaskReplace, L"DE.RmlUiPsoMaskReplace")
            && createExtraPso(device, vs.Get(), ps.Get(), layout, 0, depthIncr, m_psoMaskIncr, L"DE.RmlUiPsoMaskIncr");
        if (!clipOk)
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi clip mask pipeline failed");
            renderer.deferRelease(m_psoClip.Get());
            renderer.deferRelease(m_psoMaskReplace.Get());
            renderer.deferRelease(m_psoMaskIncr.Get());
            m_psoClip.Reset();
            m_psoMaskReplace.Reset();
            m_psoMaskIncr.Reset();
        }
        else
            DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi clip mask ready");

        ComPtr<ID3DBlob> vsFull;
        ComPtr<ID3DBlob> psCopy;
        ComPtr<ID3DBlob> psBlur;
        if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "VSFull", Dark::ShaderStage::Vertex, vsFull)
            || !Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSCopy", Dark::ShaderStage::Pixel, psCopy)
            || !Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSBlur", Dark::ShaderStage::Pixel, psBlur))
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layers shaders failed");
        }
        else
        {
            const bool layersOk = createFullPso(device, vsFull.Get(), psCopy.Get(), true, false, m_psoFullComposite, L"DE.RmlUiPsoLayer")
                && createFullPso(device, vsFull.Get(), psCopy.Get(), false, false, m_psoFullCopy, L"DE.RmlUiPsoLayerCopy")
                && createFullPso(device, vsFull.Get(), psBlur.Get(), false, false, m_psoFullBlur, L"DE.RmlUiPsoLayerBlur")
                && createFullPso(device, vsFull.Get(), psCopy.Get(), true, true, m_psoFullCompositeClip, L"DE.RmlUiPsoLayerClip");
            if (!layersOk)
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layers pipeline failed");
                renderer.deferRelease(m_psoFullComposite.Get());
                renderer.deferRelease(m_psoFullCopy.Get());
                renderer.deferRelease(m_psoFullBlur.Get());
                renderer.deferRelease(m_psoFullCompositeClip.Get());
                m_psoFullComposite.Reset();
                m_psoFullCopy.Reset();
                m_psoFullBlur.Reset();
                m_psoFullCompositeClip.Reset();
            }
            else
            {
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi layers ready");
                ComPtr<ID3DBlob> psMask;
                if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSMask", Dark::ShaderStage::Pixel, psMask)
                    || !createFullPso(device, vsFull.Get(), psMask.Get(), false, false, m_psoFullMask, L"DE.RmlUiPsoMaskImage"))
                {
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi mask image pipeline failed");
                    renderer.deferRelease(m_psoFullMask.Get());
                    m_psoFullMask.Reset();
                }
                else
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi mask image ready");

                ComPtr<ID3DBlob> psColor;
                if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSColor", Dark::ShaderStage::Pixel, psColor)
                    || !createFullPso(device, vsFull.Get(), psColor.Get(), false, false, m_psoFullColor, L"DE.RmlUiPsoColor"))
                {
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi color matrix pipeline failed");
                    renderer.deferRelease(m_psoFullColor.Get());
                    m_psoFullColor.Reset();
                }
                else
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi color matrix ready");

                ComPtr<ID3DBlob> psDrop;
                if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSDrop", Dark::ShaderStage::Pixel, psDrop)
                    || !createFullPso(device, vsFull.Get(), psDrop.Get(), false, false, m_psoFullDrop, L"DE.RmlUiPsoDrop"))
                {
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi drop shadow pipeline failed");
                    renderer.deferRelease(m_psoFullDrop.Get());
                    m_psoFullDrop.Reset();
                }
                else
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi drop shadow ready");
            }
        }

        ComPtr<ID3DBlob> psGradient;
        if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSGradient", Dark::ShaderStage::Pixel, psGradient))
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient shaders failed");
        }
        else
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC gradient = pso;
            gradient.PS                                = { psGradient->GetBufferPointer(), psGradient->GetBufferSize() };
            gradient.DSVFormat                         = DXGI_FORMAT_UNKNOWN;
            bool gradientOk = !failedHr(device->CreateGraphicsPipelineState(&gradient, IID_PPV_ARGS(&m_psoGradient)), "RmlUi gradient PSO");
            if (gradientOk)
            {
                m_psoGradient->SetName(L"DE.RmlUiPsoGradient");
                gradient.DepthStencilState = depthEqual;
                gradient.DSVFormat         = DXGI_FORMAT_D24_UNORM_S8_UINT;
                gradientOk = !failedHr(device->CreateGraphicsPipelineState(&gradient, IID_PPV_ARGS(&m_psoGradientClip)), "RmlUi gradient clip PSO");
                if (gradientOk)
                    m_psoGradientClip->SetName(L"DE.RmlUiPsoGradientClip");
            }
            if (!gradientOk)
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient pipeline failed");
                renderer.deferRelease(m_psoGradient.Get());
                renderer.deferRelease(m_psoGradientClip.Get());
                m_psoGradient.Reset();
                m_psoGradientClip.Reset();
            }
            else
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi gradient ready");
        }

        if (!m_white.createSolidColor(renderer, 255, 255, 255, 255, Dark::Color::TextureUsage::Font))
        {
            DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: white texture failed");
            releaseGpu(renderer);
            return false;
        }
        setIdentity(m_transform);
        DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi pipeline ready");
        return true;
    }

    void RmlRender::releaseGpu(Dark::Renderer& renderer)
    {
        for (GeoSlot& slot : m_geometry)
            releaseGeo(slot);
        for (TexSlot& slot : m_textures)
            releaseTex(renderer, slot);
        for (ShaderSlot& slot : m_shaders)
            releaseShaderSlot(slot);
        m_geometry.clear();
        m_textures.clear();
        m_shaders.clear();
        for (UploadPage& page : m_uploadPages)
            renderer.deferRelease(page.res.Get());
        m_uploadPages.clear();
        m_upload.reset();
        if (m_white.valid())
            m_white.deferRelease(renderer);
        renderer.deferRelease(m_pso.Get());
        renderer.deferRelease(m_psoClip.Get());
        renderer.deferRelease(m_psoMaskReplace.Get());
        renderer.deferRelease(m_psoMaskIncr.Get());
        renderer.deferRelease(m_psoFullComposite.Get());
        renderer.deferRelease(m_psoFullCopy.Get());
        renderer.deferRelease(m_psoFullBlur.Get());
        renderer.deferRelease(m_psoFullCompositeClip.Get());
        renderer.deferRelease(m_psoFullMask.Get());
        renderer.deferRelease(m_psoFullColor.Get());
        renderer.deferRelease(m_psoFullDrop.Get());
        renderer.deferRelease(m_psoGradient.Get());
        renderer.deferRelease(m_psoGradientClip.Get());
        renderer.deferRelease(m_stencil.Get());
        releaseLayerTextures(renderer);
        renderer.deferRelease(m_root.Get());
        m_pso.Reset();
        m_psoClip.Reset();
        m_psoMaskReplace.Reset();
        m_psoMaskIncr.Reset();
        m_psoFullComposite.Reset();
        m_psoFullCopy.Reset();
        m_psoFullBlur.Reset();
        m_psoFullCompositeClip.Reset();
        m_psoFullMask.Reset();
        m_psoFullColor.Reset();
        m_psoFullDrop.Reset();
        m_psoGradient.Reset();
        m_psoGradientClip.Reset();
        m_stencil.Reset();
        m_dsvHeap.Reset();
        m_dsvCpu       = {};
        m_stencilW     = 0;
        m_stencilH     = 0;
        m_stencilFailW = 0;
        m_stencilFailH = 0;
        m_clipOn       = false;
        m_maskDraw     = MaskDraw::None;
        m_layerCount   = 0;
        m_root.Reset();
    }

    void RmlRender::begin(Dark::Renderer& renderer)
    {
        m_renderer = &renderer;
        m_cmd      = renderer.commandList();
        m_viewW    = renderer.width() > 0 ? static_cast<int>(renderer.width()) : 1;
        m_viewH    = renderer.height() > 0 ? static_cast<int>(renderer.height()) : 1;
        setProjection(m_projection, static_cast<float>(m_viewW), static_cast<float>(m_viewH));
        // RmlUiHost::render calls begin at most once per renderer frame, so each call ages retired spans by one frame.
        m_upload.beginFrame(m_freedPages);
        for (uint32_t page : m_freedPages)
        {
            if (page < m_uploadPages.size())
            {
                renderer.deferRelease(m_uploadPages[page].res.Get());
                m_uploadPages[page] = UploadPage{};
            }
        }
        m_scissorEnabled = false;
        m_clipOn         = false;
        m_maskDraw       = MaskDraw::None;
        m_stencilRef     = 0;
        m_maskWriteRef   = 0;
        m_layerCount     = 0;
        if (!m_cmd)
            return;
        renderer.bindBackBuffer();
        const D3D12_VIEWPORT viewport = renderer.viewport();
        m_cmd->RSSetViewports(1, &viewport);
        applyScissor();
    }

    void RmlRender::end()
    {
        m_clipOn         = false;
        m_maskDraw       = MaskDraw::None;
        m_layerCount     = 0;
        m_scissorEnabled = false;
        applyScissor();
        if (m_renderer)
            m_renderer->bindBackBuffer();
        m_cmd = nullptr;
    }

    Rml::CompiledGeometryHandle RmlRender::CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices)
    {
        if (!m_renderer || !m_renderer->device() || vertices.size() == 0 || indices.size() == 0)
            return 0;

        std::vector<GpuVertex> gpu(vertices.size());
        constexpr float        scale = 1.0f / 255.0f;
        for (size_t i = 0; i < vertices.size(); ++i)
        {
            const Rml::Vertex& src = vertices[i];
            GpuVertex&         dst = gpu[i];
            dst.x                  = src.position.x;
            dst.y                  = src.position.y;
            dst.r                  = static_cast<float>(src.colour.red) * scale;
            dst.g                  = static_cast<float>(src.colour.green) * scale;
            dst.b                  = static_cast<float>(src.colour.blue) * scale;
            dst.a                  = static_cast<float>(src.colour.alpha) * scale;
            dst.u                  = src.tex_coord.x;
            dst.v                  = src.tex_coord.y;
        }
        std::vector<uint32_t> index32(indices.size());
        for (size_t i = 0; i < indices.size(); ++i)
            index32[i] = static_cast<uint32_t>(indices[i]);

        // Buffer views take UINT sizes.
        const uint64_t vertexBytes = static_cast<uint64_t>(gpu.size()) * sizeof(GpuVertex);
        const uint64_t indexBytes  = static_cast<uint64_t>(index32.size()) * sizeof(uint32_t);
        if (vertexBytes > UINT32_MAX || indexBytes > UINT32_MAX)
            return 0;
        Dark::Ui::UploadSpan span;
        uint8_t*             cpu = nullptr;
        if (!reserveUpload(vertexBytes + indexBytes, 16, span, cpu))
            return 0;
        std::memcpy(cpu, gpu.data(), static_cast<size_t>(vertexBytes));
        std::memcpy(cpu + vertexBytes, index32.data(), static_cast<size_t>(indexBytes));

        const Rml::CompiledGeometryHandle handle = allocGeo();
        GeoSlot&                          slot   = m_geometry[static_cast<size_t>(handle - 1)];
        slot.span                                = span;
        slot.vertexBytes                         = static_cast<UINT>(vertexBytes);
        slot.indexCount                          = static_cast<UINT>(index32.size());
        return handle;
    }

    void RmlRender::RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture)
    {
        if (!m_cmd || !m_pso || !m_root || geometry == 0 || geometry > m_geometry.size())
            return;
        GeoSlot& slot = m_geometry[static_cast<size_t>(geometry - 1)];
        if (!slot.live || !slot.span.valid() || slot.indexCount == 0)
            return;

        float flipV = 0.0f;
        const Dark::Texture2D* sampled = &m_white;
        ID3D12DescriptorHeap* copyHeap = nullptr;
        D3D12_GPU_DESCRIPTOR_HANDLE copySrv{};
        if (texture != 0 && texture <= m_textures.size())
        {
            TexSlot& tex = m_textures[static_cast<size_t>(texture - 1)];
            if (tex.live && tex.copy && tex.srvHeap)
            {
                copyHeap = tex.srvHeap.Get();
                copySrv  = tex.srv;
                flipV    = tex.flipV;
            }
            else if (tex.live && tex.texture.valid())
            {
                sampled = &tex.texture;
                flipV   = tex.flipV;
            }
        }
        if (!copyHeap && !sampled->valid())
            return;

        float translate[16];
        setIdentity(translate);
        translate[12] = translation.x;
        translate[13] = translation.y;
        float world[16];
        multiply(m_transform, translate, world);
        float finalM[16];
        multiply(m_projection, world, finalM);

        float constants[17];
        std::memcpy(constants, finalM, sizeof(finalM));
        constants[16] = flipV;

        ID3D12PipelineState* pso = m_pso.Get();
        if (m_maskDraw == MaskDraw::Replace)
            pso = m_psoMaskReplace.Get();
        else if (m_maskDraw == MaskDraw::Increment)
            pso = m_psoMaskIncr.Get();
        else if (m_clipOn)
            pso = m_psoClip.Get();
        if (!pso)
            return;

        m_cmd->SetGraphicsRootSignature(m_root.Get());
        m_cmd->SetPipelineState(pso);
        if (m_clipOn || m_maskDraw != MaskDraw::None)
            m_cmd->OMSetStencilRef(m_maskDraw == MaskDraw::None ? m_stencilRef : m_maskWriteRef);
        m_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_cmd->SetGraphicsRoot32BitConstants(0, 17, constants, 0);
        if (copyHeap)
        {
            ID3D12DescriptorHeap* heaps[] = { copyHeap };
            m_cmd->SetDescriptorHeaps(1, heaps);
            m_cmd->SetGraphicsRootDescriptorTable(1, copySrv);
        }
        else
            sampled->bind(m_cmd, 1);

        setGeometryViews(slot);
        m_cmd->DrawIndexedInstanced(slot.indexCount, 1, 0, 0, 0);
    }

    void RmlRender::ReleaseGeometry(Rml::CompiledGeometryHandle geometry)
    {
        if (!m_renderer || geometry == 0 || geometry > m_geometry.size())
            return;
        releaseGeo(m_geometry[static_cast<size_t>(geometry - 1)]);
    }

    Rml::TextureHandle RmlRender::LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source)
    {
        texture_dimensions = Rml::Vector2i(0, 0);
        if (!m_renderer)
            return 0;
        const std::filesystem::path path = resolveRmlContentFile(source);
        if (path.empty())
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture not found: {}", source);
            return 0;
        }
        Dark::Image image;
        if (!image.createFromFile(path))
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture decode failed: {}", source);
            return 0;
        }
        std::vector<uint8_t> premul;
        if (!premultiplyStraight(image, premul))
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture is not RGBA8: {}", source);
            return 0;
        }
        const Rml::TextureHandle handle = allocTex(0.0f);
        TexSlot&                 slot   = m_textures[static_cast<size_t>(handle - 1)];
        if (!slot.texture.createFromRGBA(*m_renderer, premul.data(), image.width(), image.height(), image.width() * 4u, Dark::Color::TextureUsage::Font))
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture upload failed: {}", source);
            slot.live = false;
            return 0;
        }
        texture_dimensions = Rml::Vector2i(static_cast<int>(image.width()), static_cast<int>(image.height()));
        return handle;
    }

    Rml::TextureHandle RmlRender::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions)
    {
        if (!m_renderer || source_dimensions.x <= 0 || source_dimensions.y <= 0)
            return 0;
        const size_t need = static_cast<size_t>(source_dimensions.x) * static_cast<size_t>(source_dimensions.y) * 4u;
        if (source.size() < need || !source.data())
            return 0;
        // Font rows are stored top to bottom, matching this UNORM upload. Do not flip V.
        const Rml::TextureHandle handle = allocTex(0.0f);
        TexSlot&                 slot   = m_textures[static_cast<size_t>(handle - 1)];
        if (!slot.texture.createFromRGBA(*m_renderer, source.data(), static_cast<uint32_t>(source_dimensions.x), static_cast<uint32_t>(source_dimensions.y),
                static_cast<uint32_t>(source_dimensions.x) * 4u, Dark::Color::TextureUsage::Font))
        {
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: generated texture upload failed");
            slot.live = false;
            return 0;
        }
        return handle;
    }

    void RmlRender::ReleaseTexture(Rml::TextureHandle texture)
    {
        if (!m_renderer || texture == 0 || texture > m_textures.size())
            return;
        releaseTex(*m_renderer, m_textures[static_cast<size_t>(texture - 1)]);
    }

    void RmlRender::EnableScissorRegion(bool enable)
    {
        m_scissorEnabled = enable;
        applyScissor();
    }

    void RmlRender::SetScissorRegion(Rml::Rectanglei region)
    {
        m_region = region;
        if (m_scissorEnabled)
            applyScissor();
    }

    void RmlRender::SetTransform(const Rml::Matrix4f* transform)
    {
        if (!transform)
            setIdentity(m_transform);
        else
            std::memcpy(m_transform, transform->data(), sizeof(m_transform));
    }

    void RmlRender::EnableClipMask(bool enable)
    {
        if (!enable)
        {
            m_clipOn   = false;
            m_maskDraw = MaskDraw::None;
            bindColorTarget();
            return;
        }
        if (!ensureStencil())
        {
            m_clipOn = false;
            return;
        }
        m_clipOn = true;
        bindStencilTarget();
        if (m_cmd)
            m_cmd->OMSetStencilRef(m_stencilRef);
    }

    void RmlRender::RenderToClipMask(Rml::ClipMaskOperation operation, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation)
    {
        if (!m_clipOn || geometry == 0 || !ensureStencil())
            return;
        bindStencilTarget();
        m_maskWriteRef = 1;
        if (operation == Rml::ClipMaskOperation::Set)
        {
            clearStencil(0);
            m_stencilRef   = 1;
            m_maskDraw     = MaskDraw::Replace;
            m_maskWriteRef = 1;
        }
        else if (operation == Rml::ClipMaskOperation::SetInverse)
        {
            clearStencil(1);
            m_stencilRef   = 1;
            m_maskDraw     = MaskDraw::Replace;
            m_maskWriteRef = 0;
        }
        else
        {
            if (m_stencilRef < 255u)
                ++m_stencilRef;
            m_maskDraw     = MaskDraw::Increment;
            m_maskWriteRef = 1;
        }
        RenderGeometry(geometry, translation, 0);
        m_maskDraw = MaskDraw::None;
        if (m_cmd)
            m_cmd->OMSetStencilRef(m_stencilRef);
    }

    Rml::CompiledGeometryHandle RmlRender::allocGeo()
    {
        for (size_t i = 0; i < m_geometry.size(); ++i)
        {
            if (!m_geometry[i].live)
            {
                m_geometry[i]      = GeoSlot{};
                m_geometry[i].live = true;
                return static_cast<Rml::CompiledGeometryHandle>(i + 1);
            }
        }
        m_geometry.push_back(GeoSlot{});
        m_geometry.back().live = true;
        return static_cast<Rml::CompiledGeometryHandle>(m_geometry.size());
    }

    Rml::TextureHandle RmlRender::allocTex(float flipV)
    {
        for (size_t i = 0; i < m_textures.size(); ++i)
        {
            if (!m_textures[i].live)
            {
                m_textures[i]       = TexSlot{};
                m_textures[i].live  = true;
                m_textures[i].flipV = flipV;
                return static_cast<Rml::TextureHandle>(i + 1);
            }
        }
        m_textures.push_back(TexSlot{});
        m_textures.back().live  = true;
        m_textures.back().flipV = flipV;
        return static_cast<Rml::TextureHandle>(m_textures.size());
    }

    void RmlRender::releaseGeo(GeoSlot& slot)
    {
        if (slot.live)
            m_upload.retire(slot.span);
        slot = GeoSlot{};
    }

    void RmlRender::releaseShaderSlot(ShaderSlot& slot)
    {
        if (slot.live)
            m_upload.retire(slot.cb);
        slot = ShaderSlot{};
    }

    bool RmlRender::reserveUpload(uint64_t bytes, uint64_t align, Dark::Ui::UploadSpan& span, uint8_t*& cpu)
    {
        cpu = nullptr;
        if (!m_renderer || !m_renderer->device())
            return false;
        bool fresh = false;
        if (!m_upload.allocate(bytes, align, span, fresh))
            return false;
        if (span.page >= m_uploadPages.size())
            m_uploadPages.resize(span.page + 1);
        UploadPage& page = m_uploadPages[span.page];
        if (fresh)
        {
            page     = UploadPage{};
            page.res = createUploadPage(m_renderer->device(), m_upload.pageBytes(span.page), &page.mapped);
            if (!page.res || !page.mapped)
            {
                page = UploadPage{};
                m_upload.dropPage(span.page);
                span = Dark::Ui::UploadSpan{};
                return false;
            }
            page.gpu = page.res->GetGPUVirtualAddress();
        }
        cpu = page.mapped + span.offset;
        return true;
    }

    D3D12_GPU_VIRTUAL_ADDRESS RmlRender::uploadAddress(const Dark::Ui::UploadSpan& span) const
    {
        return m_uploadPages[span.page].gpu + span.offset;
    }

    void RmlRender::setGeometryViews(const GeoSlot& slot)
    {
        D3D12_VERTEX_BUFFER_VIEW vbv{};
        vbv.BufferLocation = uploadAddress(slot.span);
        vbv.SizeInBytes    = slot.vertexBytes;
        vbv.StrideInBytes  = sizeof(GpuVertex);
        D3D12_INDEX_BUFFER_VIEW ibv{};
        ibv.BufferLocation = uploadAddress(slot.span) + slot.vertexBytes;
        ibv.SizeInBytes    = slot.indexCount * static_cast<UINT>(sizeof(uint32_t));
        ibv.Format         = DXGI_FORMAT_R32_UINT;
        m_cmd->IASetVertexBuffers(0, 1, &vbv);
        m_cmd->IASetIndexBuffer(&ibv);
    }

    void RmlRender::releaseTex(Dark::Renderer& renderer, TexSlot& slot)
    {
        if (slot.texture.valid())
            slot.texture.deferRelease(renderer);
        if (slot.copy)
        {
            Dark::forgetResource(slot.copy.Get());
            renderer.deferRelease(slot.copy.Get());
            slot.copy.Reset();
        }
        if (slot.srvHeap)
        {
            renderer.deferRelease(slot.srvHeap.Get());
            slot.srvHeap.Reset();
        }
        slot.srv   = {};
        slot.live  = false;
        slot.flipV = 0.0f;
    }

    bool RmlRender::createExtraPso(ID3D12Device* device, ID3DBlob* vs, ID3DBlob* ps, const D3D12_INPUT_ELEMENT_DESC* layout, UINT8 colorWrite,
        const D3D12_DEPTH_STENCIL_DESC& depth, ComPtr<ID3D12PipelineState>& out, const wchar_t* name)
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature                                = m_root.Get();
        pso.VS                                            = { vs->GetBufferPointer(), vs->GetBufferSize() };
        pso.PS                                            = { ps->GetBufferPointer(), ps->GetBufferSize() };
        pso.SampleMask                                    = UINT_MAX;
        pso.BlendState.RenderTarget[0].BlendEnable       = colorWrite != 0;
        pso.BlendState.RenderTarget[0].SrcBlend          = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlend         = D3D12_BLEND_INV_SRC_ALPHA;
        pso.BlendState.RenderTarget[0].BlendOp           = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].SrcBlendAlpha     = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlendAlpha    = D3D12_BLEND_INV_SRC_ALPHA;
        pso.BlendState.RenderTarget[0].BlendOpAlpha      = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = colorWrite;
        pso.RasterizerState.FillMode                      = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode                      = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable               = TRUE;
        pso.DepthStencilState                             = depth;
        pso.InputLayout                                   = { layout, 3 };
        pso.PrimitiveTopologyType                         = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets                              = 1;
        pso.RTVFormats[0]                                 = DXGI_FORMAT_R8G8B8A8_UNORM;
        pso.DSVFormat                                     = DXGI_FORMAT_D24_UNORM_S8_UINT;
        pso.SampleDesc                                    = { 1, 0 };
        if (failedHr(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&out)), "RmlUi clip mask PSO"))
            return false;
        out->SetName(name);
        return true;
    }

    bool RmlRender::createFullPso(ID3D12Device* device, ID3DBlob* vs, ID3DBlob* ps, bool blend, bool stencil, ComPtr<ID3D12PipelineState>& out, const wchar_t* name)
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature                                    = m_root.Get();
        pso.VS                                                = { vs->GetBufferPointer(), vs->GetBufferSize() };
        pso.PS                                                = { ps->GetBufferPointer(), ps->GetBufferSize() };
        pso.SampleMask                                        = UINT_MAX;
        pso.BlendState.RenderTarget[0].BlendEnable           = blend;
        pso.BlendState.RenderTarget[0].SrcBlend              = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlend             = D3D12_BLEND_INV_SRC_ALPHA;
        pso.BlendState.RenderTarget[0].BlendOp               = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].SrcBlendAlpha         = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
        pso.BlendState.RenderTarget[0].BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.RasterizerState.FillMode                          = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode                          = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable                   = TRUE;
        pso.DepthStencilState                                 = stencil ? stencilState(D3D12_COMPARISON_FUNC_EQUAL, D3D12_STENCIL_OP_KEEP) : D3D12_DEPTH_STENCIL_DESC{};
        pso.DepthStencilState.DepthEnable                     = FALSE;
        pso.DepthStencilState.DepthWriteMask                  = D3D12_DEPTH_WRITE_MASK_ZERO;
        pso.PrimitiveTopologyType                             = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets                                  = 1;
        pso.RTVFormats[0]                                     = DXGI_FORMAT_R8G8B8A8_UNORM;
        pso.DSVFormat                                         = stencil ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_UNKNOWN;
        pso.SampleDesc                                        = { 1, 0 };
        if (failedHr(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&out)), "RmlUi layer PSO"))
            return false;
        out->SetName(name);
        return true;
    }

    bool RmlRender::ensureStencil()
    {
        if (!m_renderer || !m_renderer->device() || !m_psoClip || m_viewW <= 0 || m_viewH <= 0)
            return false;
        const UINT w = static_cast<UINT>(m_viewW);
        const UINT h = static_cast<UINT>(m_viewH);
        if (m_stencil && m_stencilW == w && m_stencilH == h)
            return true;
        if (m_stencilFailW == w && m_stencilFailH == h)
            return false;

        ID3D12Device* device = m_renderer->device();
        if (!m_dsvHeap)
        {
            D3D12_DESCRIPTOR_HEAP_DESC heap{};
            heap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
            heap.NumDescriptors = 1;
            if (failedHr(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_dsvHeap)), "RmlUi clip mask heap"))
            {
                m_stencilFailW = w;
                m_stencilFailH = h;
                return false;
            }
            m_dsvHeap->SetName(L"DE.RmlUiClipDsvHeap");
            m_dsvCpu = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
        }

        if (m_stencil)
        {
            m_renderer->deferRelease(m_stencil.Get());
            m_stencil.Reset();
        }

        D3D12_HEAP_PROPERTIES heapProps{};
        heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width              = w;
        desc.Height             = h;
        desc.DepthOrArraySize   = 1;
        desc.MipLevels          = 1;
        desc.Format             = DXGI_FORMAT_R24G8_TYPELESS;
        desc.SampleDesc.Count   = 1;
        desc.Flags              = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        desc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        D3D12_CLEAR_VALUE clear{};
        clear.Format               = DXGI_FORMAT_D24_UNORM_S8_UINT;
        clear.DepthStencil.Depth   = 1.0f;
        clear.DepthStencil.Stencil = 0;

        if (failedHr(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                IID_PPV_ARGS(&m_stencil)),
                "RmlUi clip mask stencil"))
        {
            m_stencilFailW = w;
            m_stencilFailH = h;
            return false;
        }
        m_stencil->SetName(L"DE.RmlUiClipStencil");

        D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
        dsv.Format        = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(m_stencil.Get(), &dsv, m_dsvCpu);
        m_stencilW     = w;
        m_stencilH     = h;
        m_stencilFailW = 0;
        m_stencilFailH = 0;
        DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi clip mask stencil {}x{}", w, h);
        return true;
    }

    void RmlRender::bindStencilTarget()
    {
        bindColorTarget();
    }

    void RmlRender::bindColorTarget()
    {
        if (m_layerCount > 0)
            bindLayerSlot(m_layerCount - 1, m_clipOn);
        else
            bindLayerHandle(0, m_clipOn);
    }

    D3D12_RECT RmlRender::scissorRect() const
    {
        D3D12_RECT rect{};
        if (!m_scissorEnabled)
        {
            rect.right  = m_viewW;
            rect.bottom = m_viewH;
            return rect;
        }
        int left   = m_region.Left();
        int top    = m_region.Top();
        int right  = m_region.Right();
        int bottom = m_region.Bottom();
        if (left < 0)
            left = 0;
        if (top < 0)
            top = 0;
        if (right > m_viewW)
            right = m_viewW;
        if (bottom > m_viewH)
            bottom = m_viewH;
        if (right < left)
            right = left;
        if (bottom < top)
            bottom = top;
        rect.left   = left;
        rect.top    = top;
        rect.right  = right;
        rect.bottom = bottom;
        return rect;
    }

    void RmlRender::applyScissor()
    {
        if (!m_cmd)
            return;
        const D3D12_RECT rect = scissorRect();
        m_cmd->RSSetScissorRects(1, &rect);
    }

} // namespace RmlUiDetail
