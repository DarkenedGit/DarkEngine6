#pragma once

#include "Render/GraphTargets.h"
#include "Render/RenderGraph.h"

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

class Renderer;

using Microsoft::WRL::ComPtr;

// One chirp's view. Sandbox owns the clock; the pipeline only stores the snapshot.
struct EchoSnapshotFrame
{
    float invViewProj[16]{};
    float cameraPos[3]{};
};

// Composite reads the frozen snapshot. strength eases the whole picture, including the black field.
struct EchoCompositeFrame
{
    float currInvViewProj[16]{};
    float chirpViewProj[16]{};
    float chirpCamera[3]{};
    float radius   = 0.0f;
    float strength = 0.0f;
    float maxRange = 0.0f;
};

// The declared uses of the two echo passes (shared by the host and tests). Every resource either pass
// touches is declared, so the graph records all barriers and the passes can share resources with
// async compute readers.
struct EchoSnapshotPass
{
    Rg::TextureHandle attrib, depth, snapshot; // snapshot: the new version this pass wrote
};
struct EchoCompositePass
{
    Rg::TextureHandle snapshot, depth, beauty, hdr; // beauty: HDR as read; hdr: the second HDR target written
};

// Deferred echolocation. A low-resolution G-buffer snapshot once per chirp, then a
// fullscreen composite that replaces HDR. Not a material, and it does not write RT0.a.
class EchoPipeline
{
public:
    static constexpr UINT kRootConstants = 0;
    static constexpr UINT kRootSrv       = 1;

    // Built-in chirp, not the speed of sound. Sandbox loads content/render/echolocation.json
    // over the period, the speed, and the range. Dev Tools can change the live copies. At the
    // built-in speed the shell crosses kRangeMeters in kExpandSeconds, then holds until the next
    // pulse. A shorter period or a faster shell can start the next chirp while the shell is still
    // moving. kEdgeMeters is wide enough to show for about one 60 Hz frame at the built-in speed.
    static constexpr float    kPeriodSeconds     = 1.25f;
    static constexpr float    kRangeMeters       = 40.0f;
    static constexpr float    kSpeedMetersPerSec = 50.0f;
    static constexpr float    kExpandSeconds     = kRangeMeters / kSpeedMetersPerSec;
    static constexpr float    kEdgeMeters        = 8.0f;
    static constexpr float    kRangeTolerance    = 0.75f;
    static constexpr uint32_t kSnapshotDivisor   = 8;

    static constexpr const char* kHdrName        = "DE.Echo.Hdr";
    static constexpr const char* kSnapshotName   = "DE.Echo.Snapshot";

    static_assert(kSnapshotDivisor >= 1u, "snapshot scale");

    EchoPipeline() = default;
    ~EchoPipeline();
    EchoPipeline(const EchoPipeline&)            = delete;
    EchoPipeline& operator=(const EchoPipeline&) = delete;

    bool create(ID3D12Device* device);
    void release();

    // Snapshot: reads the G-buffer attrib and depth, writes the snapshot (a render target). Composite:
    // reads the snapshot, depth and HDR (`beauty`), writes every pixel of the second HDR target
    // (`target`, ping-pong), which is HDR for the passes after it. Pixel-shader reads, graphics queue.
    static EchoSnapshotPass  declareSnapshot(Rg::PassBuilder& pb, Rg::TextureHandle attrib, Rg::TextureHandle depth, Rg::TextureHandle snapshot);
    static EchoCompositePass declareComposite(Rg::PassBuilder& pb, Rg::TextureHandle snapshot, Rg::TextureHandle depth, Rg::TextureHandle beauty, Rg::TextureHandle target);

    // The snapshot target imported into `g` for this frame (tracked, no final layout, SRV and RTV),
    // registered on first use; invalid when it cannot be registered.
    Rg::TextureHandle importSnapshot(Rg::RenderGraph& g, Renderer& renderer);
    // The second HDR target (HDR's format and size, SRV and RTV), imported likewise; invalid when it
    // cannot be registered.
    Rg::TextureHandle importHdr(Rg::RenderGraph& g, Renderer& renderer);

    // Execute inside the declared passes: the tables come from the frame's descriptor ring and the
    // targets from the graph's views; neither records a barrier. drawSnapshot marks the snapshot held.
    bool drawSnapshot(Rg::PassContext& c, const EchoSnapshotPass& d, const Renderer& renderer, const EchoSnapshotFrame& frame);
    // Writes every pixel of d.hdr whenever it records anything. With no held snapshot, or
    // frame.strength <= 0, it is a pass-through of d.beauty. If the composite draw cannot run
    // (no pipeline, list, table or RTV) it copies beauty onto d.hdr so Post still has a written
    // target. False when nothing was recorded; d.hdr is then unwritten.
    bool drawComposite(Rg::PassContext& c, const EchoCompositePass& d, const Renderer& renderer, const EchoCompositeFrame& frame) const;

    bool isValid() const { return m_snapPso != nullptr && m_compositePso != nullptr; }
    bool hasSnapshot() const;

private:
    static constexpr UINT kCaptureSrvCount    = 2; // attrib + depth
    static constexpr UINT kCompositeSrvCount  = 3; // snapshot + depth + beauty copy
    static constexpr UINT kSnapConstantCount  = 24;
    static constexpr UINT kViewConstantCount  = 44;

    // Snapshot (floor(w / kSnapshotDivisor)) and beauty copy are graph targets (render-graph plan
    // Phase 5), registered on first use.
    bool ensureTargets(Renderer& renderer);

    ComPtr<ID3D12RootSignature>  m_snapRoot;
    ComPtr<ID3D12RootSignature>  m_compositeRoot;
    ComPtr<ID3D12PipelineState>  m_snapPso;
    ComPtr<ID3D12PipelineState>  m_compositePso;
    GraphTargets*                m_targets = nullptr;
    GraphTarget                  m_snap;
    GraphTarget                  m_copy;
    uint64_t                     m_snapshotGeneration = 0;
    bool                         m_haveSnapshot       = false;
};

} // namespace Dark
