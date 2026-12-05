#include "Game/EchoPipeline.h"
#include "Render/GraphTargets.h"

#include "Core/Log.h"
#include "Game/GameShaders.h"
#include "Math/MathHelper.h"
#include "Render/HdrPassViews.h"
#include "Render/Renderer.h"
#include "Render/RgViews.h"
#include "Render/ShaderCompile.h"

#include <cstring>

namespace Dark
{

namespace
{

// The echo passes' profiler colour.
constexpr uint32_t kEchoProfileColor = 0xFF00B8D4;

bool FailedHr(HRESULT hr, const char* what)
{
    if (SUCCEEDED(hr))
        return false;
    DE_LOG_ERROR(LogCategory::Render, "{} failed (HRESULT 0x{:08X})", what, static_cast<unsigned>(hr));
    return true;
}

bool CreateRoot(ID3D12Device* device, UINT constantCount, UINT srvCount, bool pointSampler, const char* label, ComPtr<ID3D12RootSignature>& out)
{
    D3D12_DESCRIPTOR_RANGE srvRange{};
    srvRange.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors                    = srvCount;
    srvRange.BaseShaderRegister                = 0;
    srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_PIXEL;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = constantCount;

    params[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges   = &srvRange;

    D3D12_STATIC_SAMPLER_DESC samp{};
    samp.Filter           = D3D12_FILTER_MIN_MAG_MIP_POINT;
    samp.AddressU         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.AddressV         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.AddressW         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.MaxLOD           = D3D12_FLOAT32_MAX;
    samp.ShaderRegister   = 0;
    samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters     = 2;
    rsDesc.pParameters       = params;
    rsDesc.NumStaticSamplers = pointSampler ? 1u : 0u;
    rsDesc.pStaticSamplers   = pointSampler ? &samp : nullptr;

    ComPtr<ID3DBlob> rsBlob;
    ComPtr<ID3DBlob> rsErr;
    if (FailedHr(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr), label))
    {
        if (rsErr)
            DE_LOG_ERROR(LogCategory::Render, "{}: {}", label, static_cast<const char*>(rsErr->GetBufferPointer()));
        return false;
    }
    return !FailedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&out)), label);
}

D3D12_GRAPHICS_PIPELINE_STATE_DESC FullscreenPso(ID3D12RootSignature* root, ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv)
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
    pso.PrimitiveTopologyType                            = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets                                 = 1;
    pso.RTVFormats[0]                                    = rtv;
    pso.DSVFormat                                        = DXGI_FORMAT_UNKNOWN;
    pso.SampleDesc                                       = { 1, 0 };
    return pso;
}

} // namespace

EchoPipeline::~EchoPipeline()
{
    release();
}

void EchoPipeline::release()
{
    if (m_targets)
    {
        m_targets->unregisterTarget(m_snap);
        m_targets->unregisterTarget(m_copy);
    }
    m_snap    = {};
    m_copy    = {};
    m_targets = nullptr;
    m_snapRoot.Reset();
    m_compositeRoot.Reset();
    m_snapPso.Reset();
    m_compositePso.Reset();
    m_haveSnapshot       = false;
    m_snapshotGeneration = 0;
}

bool EchoPipeline::hasSnapshot() const
{
    // A resize recreates the snapshot (new generation): the old chirp is gone with it.
    return m_haveSnapshot && m_targets && m_targets->resource(m_snap.id) && m_targets->generation(m_snap.id) == m_snapshotGeneration;
}

bool EchoPipeline::create(ID3D12Device* device)
{
    release();
    if (!device)
    {
        DE_LOG_ERROR(LogCategory::Render, "EchoPipeline::create: null device");
        return false;
    }

    if (!CreateRoot(device, kSnapConstantCount, kCaptureSrvCount, false, "CreateRootSignature (echo snapshot)", m_snapRoot)
        || !CreateRoot(device, kViewConstantCount, kCompositeSrvCount, true, "CreateRootSignature (echo composite)", m_compositeRoot))
        return false;

    ComPtr<ID3DBlob> vs;
    ComPtr<ID3DBlob> snapPs;
    ComPtr<ID3DBlob> compositePs;
    D3D_SHADER_MACRO snapMacro[2] = { { "ECHO_SNAPSHOT", "1" }, { nullptr, nullptr } };
    if (!addGameShaderRoot() || !compileShaderFromContent("game/shaders/Echo.hlsl", "VSMain", ShaderStage::Vertex, vs)
        || !compileShaderFromContent("game/shaders/Echo.hlsl", "PSSnapshot", ShaderStage::Pixel, snapPs, snapMacro)
        || !compileShaderFromContent("game/shaders/Echo.hlsl", "PSComposite", ShaderStage::Pixel, compositePs))
    {
        m_snapRoot.Reset();
        m_compositeRoot.Reset();
        return false;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC snapDesc = FullscreenPso(m_snapRoot.Get(), vs.Get(), snapPs.Get(), DXGI_FORMAT_R16G16_FLOAT);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC viewDesc = FullscreenPso(m_compositeRoot.Get(), vs.Get(), compositePs.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (FailedHr(device->CreateGraphicsPipelineState(&snapDesc, IID_PPV_ARGS(&m_snapPso)), "CreateGraphicsPipelineState (echo snapshot)")
        || FailedHr(device->CreateGraphicsPipelineState(&viewDesc, IID_PPV_ARGS(&m_compositePso)), "CreateGraphicsPipelineState (echo composite)"))
    {
        m_snapPso.Reset();
        m_compositePso.Reset();
        m_snapRoot.Reset();
        m_compositeRoot.Reset();
        return false;
    }

    DE_LOG_INFO(LogCategory::Render, "EchoPipeline: ready");
    return true;
}

bool EchoPipeline::ensureTargets(Renderer& renderer)
{
    // Registered on first use (only echolocation pays for them); Renderer::resize keeps them at the
    // output size, so there is no lazy resize and no GPU wait here.
    if (m_targets && m_snap.id.valid() && m_copy.id.valid())
        return m_targets->resource(m_snap.id) && m_targets->resource(m_copy.id);
    GraphTargets* targets = renderer.targets();
    if (!targets || !targets->valid())
        return false;
    m_targets = targets;
    if (!m_snap.id.valid())
    {
        const float zero4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_snap = targets->registerTarget(kSnapshotName, colorTargetDesc(DXGI_FORMAT_R16G16_FLOAT, Rg::TargetSize::OutputFloor, kSnapshotDivisor, D3D12_RESOURCE_STATE_RENDER_TARGET, zero4));
    }
    if (!m_copy.id.valid())
        m_copy = targets->registerTarget(kHdrName, colorTargetDesc(DXGI_FORMAT_R16G16B16A16_FLOAT, Rg::TargetSize::OutputFloor, 1, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr));
    return m_snap.id.valid() && m_copy.id.valid();
}

Rg::TextureHandle EchoPipeline::importHdr(Rg::RenderGraph& g, Renderer& renderer)
{
    if (!ensureTargets(renderer))
        return {};
    return importTracked(g, kHdrName, m_targets->resource(m_copy.id), textureViews(m_targets->srv(m_copy.id), m_targets->rtv(m_copy.id)));
}

Rg::TextureHandle EchoPipeline::importSnapshot(Rg::RenderGraph& g, Renderer& renderer)
{
    if (!ensureTargets(renderer))
        return {};
    return importTracked(g, kSnapshotName, m_targets->resource(m_snap.id), textureViews(m_targets->srv(m_snap.id), m_targets->rtv(m_snap.id)));
}

EchoSnapshotPass EchoPipeline::declareSnapshot(Rg::PassBuilder& pb, Rg::TextureHandle attrib, Rg::TextureHandle depth, Rg::TextureHandle snapshot)
{
    pb.scope("Echo Snapshot", kEchoProfileColor);
    EchoSnapshotPass d;
    d.attrib   = pb.read(attrib, Rg::Use::PixelSrv);
    d.depth    = pb.read(depth, Rg::Use::PixelSrv);
    d.snapshot = pb.write(snapshot, Rg::Use::RenderTarget);
    return d;
}

EchoCompositePass EchoPipeline::declareComposite(Rg::PassBuilder& pb, Rg::TextureHandle snapshot, Rg::TextureHandle depth, Rg::TextureHandle beauty, Rg::TextureHandle target)
{
    pb.scope("Echo Composite", kEchoProfileColor);
    EchoCompositePass d;
    d.snapshot = pb.read(snapshot, Rg::Use::PixelSrv);
    d.depth    = pb.read(depth, Rg::Use::PixelSrv);
    d.beauty   = pb.read(beauty, Rg::Use::PixelSrv);
    d.hdr      = pb.write(target, Rg::Use::RenderTarget);
    return d;
}

bool EchoPipeline::drawSnapshot(Rg::PassContext& c, const EchoSnapshotPass& d, const Renderer& renderer, const EchoSnapshotFrame& frame)
{
    ID3D12GraphicsCommandList* const cmd = c.cmd();
    if (!cmd || !m_snapPso || !m_snapRoot || !m_targets)
        return false;
    const D3D12_GPU_DESCRIPTOR_HANDLE table = rgSrvTable(c, { d.attrib, d.depth });
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv   = rgRtv(c, d.snapshot);
    const uint32_t                    snapW = c.width(d.snapshot);
    const uint32_t                    snapH = c.height(d.snapshot);
    if (table.ptr == 0 || rtv.ptr == 0 || snapW == 0 || snapH == 0)
        return false;

    D3D12_VIEWPORT vp{};
    vp.Width    = static_cast<float>(snapW);
    vp.Height   = static_cast<float>(snapH);
    vp.MaxDepth = 1.0f;
    const D3D12_RECT sc{ 0, 0, static_cast<LONG>(snapW), static_cast<LONG>(snapH) };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sc);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

    float constants[kSnapConstantCount]{};
    std::memcpy(constants, frame.invViewProj, sizeof(float) * 16);
    constants[16] = frame.cameraPos[0];
    constants[17] = frame.cameraPos[1];
    constants[18] = frame.cameraPos[2];
    constants[19] = static_cast<float>(Math::Max(renderer.width(), 1u));
    constants[20] = static_cast<float>(Math::Max(renderer.height(), 1u));
    constants[21] = static_cast<float>(snapW);
    constants[22] = static_cast<float>(snapH);

    cmd->SetGraphicsRootSignature(m_snapRoot.Get());
    cmd->SetPipelineState(m_snapPso.Get());
    cmd->SetGraphicsRoot32BitConstants(kRootConstants, kSnapConstantCount, constants, 0);
    cmd->SetGraphicsRootDescriptorTable(kRootSrv, table);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);

    m_haveSnapshot       = true;
    m_snapshotGeneration = m_targets->generation(m_snap.id);
    return true;
}

bool EchoPipeline::drawComposite(Rg::PassContext& c, const EchoCompositePass& d, const Renderer& renderer, const EchoCompositeFrame& frame) const
{
    ID3D12GraphicsCommandList* const cmd = c.cmd();
    const D3D12_GPU_DESCRIPTOR_HANDLE table = (cmd && m_compositePso && m_compositeRoot) ? rgSrvTable(c, { d.snapshot, d.depth, d.beauty }) : D3D12_GPU_DESCRIPTOR_HANDLE{};
    if (!cmd || !m_compositePso || !m_compositeRoot || table.ptr == 0 || rgRtv(c, d.hdr).ptr == 0)
        return copyHdrSrvToRt(c, d.beauty, d.hdr);
    // Pass-through: strength 0 and a zero chirp matrix (clip.w == 0 skips the snapshot taps, which
    // may be uninitialized) leave lerp(beauty, 0, 0) == beauty.
    const bool live = hasSnapshot() && frame.strength > 0.0f;
    bindHdr(c, renderer, d.hdr);

    const float fullW = static_cast<float>(Math::Max(renderer.width(), 1u));
    const float fullH = static_cast<float>(Math::Max(renderer.height(), 1u));
    float constants[kViewConstantCount]{};
    std::memcpy(constants, frame.currInvViewProj, sizeof(float) * 16);
    if (live)
        std::memcpy(constants + 16, frame.chirpViewProj, sizeof(float) * 16);
    constants[32] = frame.chirpCamera[0];
    constants[33] = frame.chirpCamera[1];
    constants[34] = frame.chirpCamera[2];
    constants[35] = frame.radius;
    constants[36] = live ? frame.strength : 0.0f;
    constants[37] = fullW;
    constants[38] = fullH;
    constants[39] = kRangeTolerance;
    constants[40] = kEdgeMeters;
    constants[41] = frame.maxRange > 0.0f ? frame.maxRange : kRangeMeters;
    constants[42] = static_cast<float>(c.width(d.snapshot));
    constants[43] = static_cast<float>(c.height(d.snapshot));

    cmd->SetGraphicsRootSignature(m_compositeRoot.Get());
    cmd->SetPipelineState(m_compositePso.Get());
    cmd->SetGraphicsRoot32BitConstants(kRootConstants, kViewConstantCount, constants, 0);
    cmd->SetGraphicsRootDescriptorTable(kRootSrv, table);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);
    return true;
}

} // namespace Dark
