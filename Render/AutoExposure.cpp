#include "Render/AutoExposure.h"

#include "Core/Log.h"
#include "Math/MathHelper.h"
#include "Render/GraphTargets.h"
#include "Render/Renderer.h"
#include "Render/ShaderCompile.h"

#include <cmath>
#include <cstring>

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

const char* const kLevelNames[AutoExposurePipeline::kMaxLevels] = {
    "DE.AutoExposure.L0",  "DE.AutoExposure.L1",  "DE.AutoExposure.L2",  "DE.AutoExposure.L3",
    "DE.AutoExposure.L4",  "DE.AutoExposure.L5",  "DE.AutoExposure.L6",  "DE.AutoExposure.L7",
    "DE.AutoExposure.L8",  "DE.AutoExposure.L9",  "DE.AutoExposure.L10", "DE.AutoExposure.L11",
    "DE.AutoExposure.L12", "DE.AutoExposure.L13", "DE.AutoExposure.L14", "DE.AutoExposure.L15",
};

bool createSrvRoot(ID3D12Device* device, UINT srvCount, UINT constantCount, const char* label, ComPtr<ID3D12RootSignature>& out)
{
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors                    = srvCount;
    range.BaseShaderRegister                = 0;
    range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_PIXEL;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = constantCount;

    params[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges   = &range;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 2;
    rsDesc.pParameters   = params;

    ComPtr<ID3DBlob> rsBlob;
    ComPtr<ID3DBlob> rsErr;
    if (FailedHr(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr), label))
    {
        if (rsErr)
            DE_LOG_ERROR(LogCategory::Render, "AutoExposure RS: {}", static_cast<const char*>(rsErr->GetBufferPointer()));
        return false;
    }
    return !FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&out)), label);
}

bool createPso(ID3D12Device* device, ID3D12RootSignature* root, ID3DBlob* vs, ID3DBlob* ps, const char* label, ComPtr<ID3D12PipelineState>& out)
{
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature                                   = root;
    pso.VS                                               = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pso.PS                                               = { ps->GetBufferPointer(), ps->GetBufferSize() };
    pso.SampleMask                                       = UINT_MAX;
    pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.RasterizerState.FillMode                         = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode                         = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable                  = TRUE;
    pso.DepthStencilState.DepthEnable                    = FALSE;
    pso.DepthStencilState.StencilEnable                  = FALSE;
    pso.InputLayout                                      = { nullptr, 0 };
    pso.PrimitiveTopologyType                            = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets                                 = 1;
    pso.RTVFormats[0]                                    = DXGI_FORMAT_R32G32_FLOAT;
    pso.DSVFormat                                        = DXGI_FORMAT_UNKNOWN;
    pso.SampleDesc                                       = { 1, 0 };
    return !FailedHr(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&out)), label);
}

} // namespace

float measuredLumaFromSums(float logSum, float weight)
{
    if (!(weight > 1.0e-6f))
        return 0.0f;
    return std::exp2(logSum / weight);
}

float logAverageLuma(const LumaSample* samples, int count)
{
    if (!samples || count <= 0)
        return 0.0f;
    float logSum = 0.0f;
    float weight = 0.0f;
    for (int i = 0; i < count; ++i)
    {
        const float w = samples[i].weight;
        if (!(w > 0.0f))
            continue;
        const float luma = samples[i].luma > 1.0e-4f ? samples[i].luma : 1.0e-4f;
        logSum += std::log2(luma) * w;
        weight += w;
    }
    return measuredLumaFromSums(logSum, weight);
}

AutoExposureResult adaptExposure(AutoExposureState& state, float measuredLuma, float envExposure, float dt, const AutoExposureSettings& settings)
{
    AutoExposureResult result;
    result.measuredLuma = measuredLuma > 0.0f ? measuredLuma : 0.0f;

    if (settings.mode != ExposureMode::Auto)
    {
        result.evCorrection  = 0.0f;
        result.finalExposure = envExposure;
        return result;
    }

    if (!(measuredLuma > 0.0f))
    {
        result.evCorrection  = state.ev;
        result.finalExposure = envExposure * std::exp2(state.ev);
        return result;
    }

    const float measured = measuredLuma > 1.0e-4f ? measuredLuma : 1.0e-4f;
    const float env      = envExposure > 1.0e-4f ? envExposure : 1.0e-4f;
    const float metered  = measured * env;
    if (settings.key <= 0.0f && !(state.key > 0.0f))
        state.key = metered;
    const float rawKey   = settings.key > 0.0f ? settings.key : state.key;
    const float key      = rawKey > 1.0e-4f ? rawKey : 1.0e-4f;
    const float evTarget = std::log2(key / metered) + settings.evBias;
    const float rawSpeed = evTarget < state.ev ? settings.adaptBright : settings.adaptDark;
    const float speed    = rawSpeed > 0.0f ? rawSpeed : 0.0f;
    const float stepDt   = dt > 0.0f ? dt : 0.0f;
    const float t        = 1.0f - std::exp(-stepDt * speed);
    state.ev             = Math::Lerp(state.ev, evTarget, t);
    const float maxEv    = settings.maxEv > 0.0f ? settings.maxEv : 0.0f;
    state.ev             = Math::Clamp(state.ev, -maxEv, maxEv);

    result.evCorrection  = state.ev;
    result.finalExposure = envExposure * std::exp2(state.ev);
    return result;
}

AutoExposurePipeline::~AutoExposurePipeline()
{
    release();
}

void AutoExposurePipeline::release()
{
    resetReadbacks();
    m_psoReduce.Reset();
    m_psoDownsample.Reset();
    m_rootReduce.Reset();
    m_rootDownsample.Reset();
    m_loggedSkip = false;
}

void AutoExposurePipeline::resetReadbacks()
{
    for (UINT i = 0; i < kFrameCount; ++i)
    {
        if (m_readback[i] && m_readbackMapped[i])
            m_readback[i].get()->Unmap(0, nullptr);
        m_readbackMapped[i] = nullptr;
        // The GPU may still copy into it: Renderer defers the release (resource and its D3D12MA
        // allocation) behind the frame fence.
        if (m_renderer && m_readback[i])
        {
            m_renderer->deferRelease(m_readback[i].get());
            if (IUnknown* allocation = m_readback[i].allocation())
                m_renderer->deferRelease(allocation);
        }
        m_readback[i].reset();
        m_slotWritten[i] = false;
    }
}

bool AutoExposurePipeline::isValid() const
{
    return m_psoReduce != nullptr && m_psoDownsample != nullptr && m_readback[0] && m_readback[1];
}

const char* AutoExposurePipeline::levelName(UINT index)
{
    return index < kMaxLevels ? kLevelNames[index] : "DE.AutoExposure.?";
}

Rg::TextureDesc AutoExposurePipeline::levelDesc(UINT index)
{
    Rg::TextureDesc d;
    d.scale  = 1.0f / static_cast<float>(4u << (index < kMaxLevels ? index : kMaxLevels - 1));
    d.format = static_cast<uint32_t>(DXGI_FORMAT_R32G32_FLOAT);
    return d;
}

uint32_t AutoExposurePipeline::levelCount(uint32_t outputWidth, uint32_t outputHeight)
{
    // Level k is max(floor(w / (4 * 2^k)), 1); the pyramid ends at the first 1x1 level.
    for (UINT i = 0; i < kMaxLevels; ++i)
        if ((outputWidth >> (i + 2)) <= 1u && (outputHeight >> (i + 2)) <= 1u)
            return i + 1u;
    return 0;
}

bool AutoExposurePipeline::canMeter(const GraphTargets* targets, bool logSkip) const
{
    if (isValid() && targets && targets->transientsReady())
        return true;
    if (logSkip && !m_loggedSkip)
    {
        DE_LOG_ERROR(LogCategory::Render, "AutoExposurePipeline: {} — metering skipped", isValid() ? "no transient heap" : "not valid");
        m_loggedSkip = true;
    }
    return false;
}

bool AutoExposurePipeline::noteOutputSize(uint32_t width, uint32_t height)
{
    const bool changed = m_outputWidth != 0 && (m_outputWidth != width || m_outputHeight != height);
    m_outputWidth      = width;
    m_outputHeight     = height;
    if (changed)
        invalidateReadback();
    return changed;
}

void AutoExposurePipeline::invalidateReadback()
{
    m_slotWritten[0] = false;
    m_slotWritten[1] = false;
}

bool AutoExposurePipeline::createPsos(ID3D12Device* device)
{
    m_rootReduce.Reset();
    m_rootDownsample.Reset();
    m_psoReduce.Reset();
    m_psoDownsample.Reset();

    if (!createSrvRoot(device, 2, kConstantCount, "CreateRootSignature (auto exposure reduce)", m_rootReduce))
        return false;
    if (!createSrvRoot(device, 1, kConstantCount, "CreateRootSignature (auto exposure downsample)", m_rootDownsample))
    {
        m_rootReduce.Reset();
        return false;
    }

    const D3D_SHADER_MACRO reduceMacros[] = {
        { "AE_REDUCE", "1" },
        { nullptr, nullptr },
    };
    ComPtr<ID3DBlob> vs;
    ComPtr<ID3DBlob> psReduce;
    ComPtr<ID3DBlob> psDown;
    if (!compileShaderFromContent("shaders/AutoExposure.hlsl", "VSMain", ShaderStage::Vertex, vs)
        || !compileShaderFromContent("shaders/AutoExposure.hlsl", "PSReduce", ShaderStage::Pixel, psReduce, reduceMacros)
        || !compileShaderFromContent("shaders/AutoExposure.hlsl", "PSDownsample", ShaderStage::Pixel, psDown))
    {
        m_rootReduce.Reset();
        m_rootDownsample.Reset();
        return false;
    }

    if (!createPso(device, m_rootReduce.Get(), vs.Get(), psReduce.Get(), "CreateGraphicsPipelineState (auto exposure reduce)", m_psoReduce))
    {
        m_rootReduce.Reset();
        m_rootDownsample.Reset();
        return false;
    }
    if (!createPso(device, m_rootDownsample.Get(), vs.Get(), psDown.Get(), "CreateGraphicsPipelineState (auto exposure downsample)", m_psoDownsample))
    {
        m_psoReduce.Reset();
        m_rootReduce.Reset();
        m_rootDownsample.Reset();
        return false;
    }
    return true;
}

bool AutoExposurePipeline::createReadbacks(GraphTargets& targets)
{
    resetReadbacks();

    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
    support.Format = DXGI_FORMAT_R32G32_FLOAT;
    const bool formatOk = SUCCEEDED(targets.device()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) && (support.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) != 0 &&
                          (support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD) != 0;
    if (!formatOk)
    {
        DE_LOG_ERROR(LogCategory::Render, "AutoExposurePipeline: R32G32_FLOAT is not supported as a render target");
        return false;
    }

    // Size independent: survives every resize (the host still drops the samples, see noteOutputSize).
    const wchar_t* readNames[kFrameCount] = { L"DE.AutoExposure.Read0", L"DE.AutoExposure.Read1" };
    for (UINT i = 0; i < kFrameCount; ++i)
    {
        if (!targets.allocator().createBuffer(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, readNames[i], m_readback[i]))
        {
            DE_LOG_ERROR(LogCategory::Render, "AutoExposurePipeline: readback buffer allocation failed");
            resetReadbacks();
            return false;
        }
        if (FailedHr(m_readback[i].get()->Map(0, nullptr, &m_readbackMapped[i]), "Map auto exposure readback"))
        {
            resetReadbacks();
            return false;
        }
        std::memset(m_readbackMapped[i], 0, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    }
    return true;
}

bool AutoExposurePipeline::create(GraphTargets& targets, Renderer* renderer)
{
    ID3D12Device* device = targets.device();
    if (!device)
    {
        DE_LOG_ERROR(LogCategory::Render, "AutoExposurePipeline::create: null device");
        release();
        return false;
    }
    m_renderer = renderer;
    if (!m_psoReduce && !createPsos(device))
    {
        resetReadbacks();
        return false;
    }
    if (!createReadbacks(targets))
        return false;

    DE_LOG_INFO(LogCategory::Render, "AutoExposurePipeline: ready (graph transient levels)");
    m_outputWidth  = 0;
    m_outputHeight = 0;
    m_loggedSkip   = false;
    return true;
}

void AutoExposurePipeline::drawLevel(ID3D12GraphicsCommandList* cmd, ID3D12RootSignature* root, ID3D12PipelineState* pso, D3D12_GPU_DESCRIPTOR_HANDLE table,
                                     D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW, uint32_t srcH) const
{
    D3D12_VIEWPORT vp{};
    vp.Width    = static_cast<float>(dstW);
    vp.Height   = static_cast<float>(dstH);
    vp.MaxDepth = 1.0f;
    D3D12_RECT sc{ 0, 0, static_cast<LONG>(dstW), static_cast<LONG>(dstH) };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sc);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd->SetGraphicsRootSignature(root);
    cmd->SetPipelineState(pso);
    cmd->SetGraphicsRootDescriptorTable(kRootSrv, table);
    const float constants[kConstantCount] = {
        1.0f / static_cast<float>(Math::Max(dstW, 1u)),
        1.0f / static_cast<float>(Math::Max(dstH, 1u)),
        static_cast<float>(Math::Max(srcW, 1u)),
        static_cast<float>(Math::Max(srcH, 1u)),
    };
    cmd->SetGraphicsRoot32BitConstants(kRootConstants, kConstantCount, constants, 0);
    cmd->DrawInstanced(3, 1, 0, 0);
}

void AutoExposurePipeline::drawReduce(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE hdrDepth, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW,
                                      uint32_t srcH) const
{
    if (!cmd || !m_psoReduce || hdrDepth.ptr == 0 || rtv.ptr == 0)
        return;
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    drawLevel(cmd, m_rootReduce.Get(), m_psoReduce.Get(), hdrDepth, rtv, dstW, dstH, srcW, srcH);
}

void AutoExposurePipeline::drawDownsample(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE src, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW,
                                          uint32_t srcH) const
{
    if (!cmd || !m_psoDownsample || src.ptr == 0 || rtv.ptr == 0)
        return;
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    drawLevel(cmd, m_rootDownsample.Get(), m_psoDownsample.Get(), src, rtv, dstW, dstH, srcW, srcH);
}

void AutoExposurePipeline::copyToReadback(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex, ID3D12Resource* last)
{
    const UINT frame = frameIndex % kFrameCount;
    if (!cmd || !last || !m_readback[frame])
        return;
    // The 1x1 was the downsample's render target; leave nothing bound to it.
    cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource       = m_readback[frame].get();
    dst.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R32G32_FLOAT;
    dst.PlacedFootprint.Footprint.Width    = 1;
    dst.PlacedFootprint.Footprint.Height   = 1;
    dst.PlacedFootprint.Footprint.Depth    = 1;
    dst.PlacedFootprint.Footprint.RowPitch = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource        = last;
    src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    D3D12_BOX box{};
    box.right  = 1;
    box.bottom = 1;
    box.back   = 1;
    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    m_slotWritten[frame] = true;
}

float AutoExposurePipeline::readMeasuredLuma(uint32_t frameIndex) const
{
    const UINT slot = frameIndex % kFrameCount;
    if (!m_slotWritten[slot] || !m_readbackMapped[slot])
        return 0.0f;
    const float* pair = static_cast<const float*>(m_readbackMapped[slot]);
    return measuredLumaFromSums(pair[0], pair[1]);
}

} // namespace Dark
