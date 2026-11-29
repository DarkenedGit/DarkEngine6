#include "Render/AutoExposure.h"

#include "Core/Log.h"
#include "Math/MathHelper.h"
#include "Render/GraphTargets.h"
#include "Render/Profile.h"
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

uint32_t aeHistogramBin(float log2Luma)
{
    // floor((ev - min) * bins / range), clamped to the end bins (the shader's HistogramBin).
    const float t = std::floor((log2Luma - kAeHistogramMinEv) * (static_cast<float>(kAeHistogramBins) / (kAeHistogramMaxEv - kAeHistogramMinEv)));
    if (!(t > 0.0f))
        return 0u;
    return t >= static_cast<float>(kAeHistogramBins - 1u) ? kAeHistogramBins - 1u : static_cast<uint32_t>(t);
}

float aeHistogramBinEv(uint32_t bin)
{
    const float width = (kAeHistogramMaxEv - kAeHistogramMinEv) / static_cast<float>(kAeHistogramBins);
    return kAeHistogramMinEv + (static_cast<float>(bin < kAeHistogramBins ? bin : kAeHistogramBins - 1u) + 0.5f) * width;
}

bool aeHistogramPercentileEv(const uint32_t* bins, float fraction, float& outEv)
{
    if (!bins)
        return false;
    uint64_t total = 0;
    for (uint32_t i = 0; i < kAeHistogramBins; ++i)
        total += bins[i];
    if (total == 0)
        return false;
    const double f      = fraction > 0.0f ? (fraction < 1.0f ? static_cast<double>(fraction) : 1.0) : 0.0;
    const double target = f * static_cast<double>(total);
    uint64_t     run    = 0;
    for (uint32_t i = 0; i < kAeHistogramBins; ++i)
    {
        run += bins[i];
        if (bins[i] != 0 && static_cast<double>(run) >= target)
        {
            outEv = aeHistogramBinEv(i);
            return true;
        }
    }
    outEv = aeHistogramBinEv(kAeHistogramBins - 1u);
    return true;
}

AeHistogramReadout aeHistogramReadout(AeMeterSource source, const uint32_t* bins)
{
    AeHistogramReadout r;
    r.source    = source;
    r.hasMedian = source == AeMeterSource::Compute && aeHistogramPercentileEv(bins, 0.5f, r.medianEv);
    return r;
}

AutoExposureResult adaptExposure(AutoExposureState& state, float measuredLuma, float envExposure, float expectedMetered, float dt, const AutoExposureSettings& settings)
{
    AutoExposureResult result;
    result.measuredLuma = measuredLuma > 0.0f ? measuredLuma : 0.0f;

    if (settings.mode != ExposureMode::Auto)
    {
        result.evCorrection  = 0.0f;
        result.finalExposure = envExposure;
        return result;
    }

    if (!(measuredLuma > 0.0f) || !(expectedMetered > 0.0f))
    {
        result.evCorrection  = state.ev;
        result.finalExposure = envExposure * std::exp2(state.ev);
        return result;
    }

    const float measured = measuredLuma > 1.0e-4f ? measuredLuma : 1.0e-4f;
    const float env      = envExposure > 1.0e-4f ? envExposure : 1.0e-4f;
    const float metered  = measured * env;
    const float evTarget = std::log2(expectedMetered / metered) + settings.evBias;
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
    m_csClear.Reset();
    m_csAccumulate.Reset();
    m_csFinalize.Reset();
    m_rootCompute.Reset();
    m_loggedSkip    = false;
    m_loggedCompute = false;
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
        m_slotWritten[i]   = false;
        m_slotHistogram[i] = false;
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
    for (UINT i = 0; i < kFrameCount; ++i)
    {
        m_slotWritten[i]   = false;
        m_slotHistogram[i] = false;
    }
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
        if (!targets.allocator().createBuffer(kReadbackSize, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, readNames[i], m_readback[i]))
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
        std::memset(m_readbackMapped[i], 0, kReadbackSize);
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
    if (!m_csClear)
        (void)createComputePsos(device);

    DE_LOG_INFO(LogCategory::Render, "AutoExposurePipeline: ready (graph transient levels{})", computeValid() ? ", compute meter" : "");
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

void AutoExposurePipeline::copyToReadback(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex, ID3D12Resource* last, ID3D12Resource* histogram)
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
    m_slotWritten[frame]   = true;
    m_slotHistogram[frame] = false;
    if (!histogram)
        return;

    dst.PlacedFootprint.Offset             = kHistogramOffset;
    dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R32_UINT;
    dst.PlacedFootprint.Footprint.Width    = kAeHistogramBins;
    dst.PlacedFootprint.Footprint.RowPitch = kHistogramPitch;
    src.pResource                          = histogram;
    box.right                              = kAeHistogramBins;
    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    m_slotHistogram[frame] = true;
}

float AutoExposurePipeline::readMeasuredLuma(uint32_t frameIndex) const
{
    const UINT slot = frameIndex % kFrameCount;
    if (!m_slotWritten[slot] || !m_readbackMapped[slot])
        return 0.0f;
    const float* pair = static_cast<const float*>(m_readbackMapped[slot]);
    return measuredLumaFromSums(pair[0], pair[1]);
}

bool AutoExposurePipeline::readHistogram(uint32_t frameIndex, uint32_t (&bins)[kAeHistogramBins]) const
{
    const UINT slot = frameIndex % kFrameCount;
    if (!m_slotWritten[slot] || !m_slotHistogram[slot] || !m_readbackMapped[slot])
        return false;
    std::memcpy(bins, static_cast<const uint8_t*>(m_readbackMapped[slot]) + kHistogramOffset, sizeof(bins));
    return true;
}

AeMeterSource AutoExposurePipeline::readbackSource(uint32_t frameIndex) const
{
    const UINT slot = frameIndex % kFrameCount;
    if (!m_slotWritten[slot])
        return AeMeterSource::None;
    return m_slotHistogram[slot] ? AeMeterSource::Compute : AeMeterSource::Pixel;
}

// ---- Compute meter

bool AutoExposurePipeline::computeValid() const
{
    return m_rootCompute != nullptr && m_csClear != nullptr && m_csAccumulate != nullptr && m_csFinalize != nullptr;
}

uint32_t AutoExposurePipeline::gridSize(uint32_t outputTexels)
{
    return outputTexels / 4u > 1u ? outputTexels / 4u : 1u;
}

uint32_t AutoExposurePipeline::groupCount(uint32_t texels)
{
    return (texels + 7u) / 8u;
}

const char* AutoExposurePipeline::histogramName()
{
    return "DE.AutoExposure.Histogram";
}

const char* AutoExposurePipeline::partialsName()
{
    return "DE.AutoExposure.Partials";
}

const char* AutoExposurePipeline::resultName()
{
    return "DE.AutoExposure.Result";
}

Rg::TextureDesc AutoExposurePipeline::histogramDesc()
{
    Rg::TextureDesc d;
    d.sizeMode = Rg::SizeMode::Absolute;
    d.width    = kAeHistogramBins;
    d.height   = 1;
    d.format   = static_cast<uint32_t>(DXGI_FORMAT_R32_UINT);
    return d;
}

Rg::TextureDesc AutoExposurePipeline::partialsDesc(uint32_t outputWidth, uint32_t outputHeight)
{
    Rg::TextureDesc d;
    d.sizeMode = Rg::SizeMode::Absolute;
    d.width    = groupCount(gridSize(outputWidth));
    d.height   = groupCount(gridSize(outputHeight));
    d.format   = static_cast<uint32_t>(DXGI_FORMAT_R32G32_FLOAT);
    return d;
}

Rg::TextureDesc AutoExposurePipeline::resultDesc()
{
    Rg::TextureDesc d;
    d.sizeMode = Rg::SizeMode::Absolute;
    d.width    = 1;
    d.height   = 1;
    d.format   = static_cast<uint32_t>(DXGI_FORMAT_R32G32_FLOAT);
    return d;
}

AeClearData AutoExposurePipeline::declareClear(Rg::PassBuilder& pb, const AutoExposureMeterPlan& plan)
{
    pb.queue(plan.queue);
    pb.scope("AutoExposure.Clear", ProfileColor::AutoExposure);
    AeClearData d;
    d.histogram = pb.write(pb.create(histogramName(), histogramDesc()), Rg::Use::Uav);
    return d;
}

AeAccumulateData AutoExposurePipeline::declareAccumulate(Rg::PassBuilder& pb, const AutoExposureMeterPlan& plan, Rg::TextureHandle hdr, Rg::TextureHandle depth, Rg::TextureHandle histogram,
                                                         uint32_t outputWidth, uint32_t outputHeight)
{
    pb.queue(plan.queue);
    pb.scope("AutoExposure.Histogram", ProfileColor::AutoExposure);
    AeAccumulateData d;
    d.hdr       = pb.read(hdr, Rg::Use::ComputeSrv);
    d.depth     = pb.read(depth, Rg::Use::ComputeSrv);
    d.histogram = pb.readWrite(histogram, Rg::Use::Uav);
    d.partials  = pb.write(pb.create(partialsName(), partialsDesc(outputWidth, outputHeight)), Rg::Use::Uav);
    return d;
}

AeFinalizeData AutoExposurePipeline::declareFinalize(Rg::PassBuilder& pb, const AutoExposureMeterPlan& plan, Rg::TextureHandle partials)
{
    pb.queue(plan.queue);
    pb.scope("AutoExposure.Finalize", ProfileColor::AutoExposure);
    AeFinalizeData d;
    d.partials = pb.read(partials, Rg::Use::ComputeSrv);
    d.result   = pb.write(pb.create(resultName(), resultDesc()), Rg::Use::Uav);
    return d;
}

bool AutoExposurePipeline::createComputePsos(ID3D12Device* device)
{
    m_rootCompute.Reset();
    m_csClear.Reset();
    m_csAccumulate.Reset();
    m_csFinalize.Reset();

    // Accumulate and finalize store RG32F through a typed UAV (an optional format on some hardware).
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
    support.Format = DXGI_FORMAT_R32G32_FLOAT;
    bool ok        = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) && (support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0 &&
              (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
    if (!ok)
        DE_LOG_ERROR(LogCategory::Render, "AutoExposurePipeline: R32G32_FLOAT has no typed UAV store");

    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors                    = 2;
    ranges[0].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    ranges[1].RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors                    = 2;
    ranges[1].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER params[3]{};
    params[kCsRootConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[kCsRootConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
    params[kCsRootConstants].Constants.ShaderRegister = 0;
    params[kCsRootConstants].Constants.Num32BitValues = kCsConstantCount;
    const UINT tables[2]                              = { kCsRootSrv, kCsRootUav };
    for (UINT i = 0; i < 2; ++i)
    {
        params[tables[i]].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[tables[i]].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_ALL;
        params[tables[i]].DescriptorTable.NumDescriptorRanges = 1;
        params[tables[i]].DescriptorTable.pDescriptorRanges   = &ranges[i];
    }
    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 3;
    rsDesc.pParameters   = params;

    ComPtr<ID3DBlob> rsBlob;
    ComPtr<ID3DBlob> rsErr;
    ok = ok && !FailedHr(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr), "D3D12SerializeRootSignature (auto exposure compute)");
    if (!ok && rsErr)
        DE_LOG_ERROR(LogCategory::Render, "AutoExposure compute RS: {}", static_cast<const char*>(rsErr->GetBufferPointer()));
    ok = ok && !FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&m_rootCompute)), "CreateRootSignature (auto exposure compute)");

    const D3D_SHADER_MACRO accumulateMacros[] = {
        { "AE_ACCUMULATE", "1" },
        { nullptr, nullptr },
    };
    const D3D_SHADER_MACRO finalizeMacros[] = {
        { "AE_FINALIZE", "1" },
        { nullptr, nullptr },
    };
    ComPtr<ID3DBlob> csClear;
    ComPtr<ID3DBlob> csAccumulate;
    ComPtr<ID3DBlob> csFinalize;
    ok = ok && compileShaderFromContent("shaders/AutoExposureHistogram.hlsl", "CSClear", ShaderStage::Compute, csClear) &&
         compileShaderFromContent("shaders/AutoExposureHistogram.hlsl", "CSAccumulate", ShaderStage::Compute, csAccumulate, accumulateMacros) &&
         compileShaderFromContent("shaders/AutoExposureHistogram.hlsl", "CSFinalize", ShaderStage::Compute, csFinalize, finalizeMacros);
    const struct
    {
        ID3DBlob*                    cs;
        ComPtr<ID3D12PipelineState>* out;
        const char*                  label;
    } psos[3] = {
        { csClear.Get(), &m_csClear, "CreateComputePipelineState (auto exposure clear)" },
        { csAccumulate.Get(), &m_csAccumulate, "CreateComputePipelineState (auto exposure histogram)" },
        { csFinalize.Get(), &m_csFinalize, "CreateComputePipelineState (auto exposure finalize)" },
    };
    for (const auto& p : psos)
    {
        if (!ok)
            break;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = m_rootCompute.Get();
        pso.CS             = { p.cs->GetBufferPointer(), p.cs->GetBufferSize() };
        ok                 = !FailedHr(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(p.out->ReleaseAndGetAddressOf())), p.label);
    }
    if (ok)
        return true;
    m_csClear.Reset();
    m_csAccumulate.Reset();
    m_csFinalize.Reset();
    m_rootCompute.Reset();
    if (!m_loggedCompute)
    {
        m_loggedCompute = true;
        DE_LOG_ERROR(LogCategory::Render, "AutoExposurePipeline: compute PSOs failed; metering stays on the pixel reduce with async compute on (logs once)");
    }
    return false;
}

void AutoExposurePipeline::dispatch(ID3D12GraphicsCommandList* cmd, ID3D12PipelineState* pso, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_GPU_DESCRIPTOR_HANDLE uavs, uint32_t groupsX, uint32_t groupsY,
                                    uint32_t outputW, uint32_t outputH) const
{
    if (!cmd || !pso || uavs.ptr == 0 || groupsX == 0 || groupsY == 0)
        return;
    const uint32_t gridW = gridSize(outputW);
    const uint32_t gridH = gridSize(outputH);
    struct
    {
        float    invGridWidth, invGridHeight, srcWidth, srcHeight;
        uint32_t gridWidth, gridHeight, groupsX, groupsY;
    } constants{ 1.0f / static_cast<float>(gridW),
                 1.0f / static_cast<float>(gridH),
                 static_cast<float>(Math::Max(outputW, 1u)),
                 static_cast<float>(Math::Max(outputH, 1u)),
                 gridW,
                 gridH,
                 groupCount(gridW),
                 groupCount(gridH) };
    static_assert(sizeof(constants) == kCsConstantCount * sizeof(uint32_t), "matches AutoExposureComputeConstants");
    cmd->SetComputeRootSignature(m_rootCompute.Get());
    cmd->SetPipelineState(pso);
    cmd->SetComputeRoot32BitConstants(kCsRootConstants, kCsConstantCount, &constants, 0);
    if (srvs.ptr != 0)
        cmd->SetComputeRootDescriptorTable(kCsRootSrv, srvs);
    cmd->SetComputeRootDescriptorTable(kCsRootUav, uavs);
    cmd->Dispatch(groupsX, groupsY, 1);
}

void AutoExposurePipeline::dispatchClear(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE uavs) const
{
    // One group of kAeHistogramBins threads; the shader reads no constants or SRVs.
    if (computeValid())
        dispatch(cmd, m_csClear.Get(), {}, uavs, 1, 1, 0, 0);
}

void AutoExposurePipeline::dispatchAccumulate(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_GPU_DESCRIPTOR_HANDLE uavs, uint32_t outputW, uint32_t outputH) const
{
    if (computeValid() && srvs.ptr != 0)
        dispatch(cmd, m_csAccumulate.Get(), srvs, uavs, groupCount(gridSize(outputW)), groupCount(gridSize(outputH)), outputW, outputH);
}

void AutoExposurePipeline::dispatchFinalize(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_GPU_DESCRIPTOR_HANDLE uavs, uint32_t outputW, uint32_t outputH) const
{
    if (computeValid() && srvs.ptr != 0)
        dispatch(cmd, m_csFinalize.Get(), srvs, uavs, 1, 1, outputW, outputH);
}

} // namespace Dark
