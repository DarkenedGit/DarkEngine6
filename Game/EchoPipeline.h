#pragma once

#include "Render/GraphTargets.h"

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

    static constexpr const char* kBeautyCopyName = "DE.Echo.BeautyCopy";

    static_assert(kSnapshotDivisor >= 1u, "snapshot scale");

    EchoPipeline() = default;
    ~EchoPipeline();
    EchoPipeline(const EchoPipeline&)            = delete;
    EchoPipeline& operator=(const EchoPipeline&) = delete;

    bool create(ID3D12Device* device);
    void release();
    bool capture(ID3D12GraphicsCommandList* cmd, Renderer& renderer, const EchoSnapshotFrame& frame);
    // Samples the beauty copy: it must already hold this frame's HDR (the core's declared copy,
    // CoreFrameInputs::beforePostCopy with beautyCopy()). Records no copy; transitions it from the
    // tracked state to a pixel-shader resource before the draw.
    void composite(ID3D12GraphicsCommandList* cmd, Renderer& renderer, const EchoCompositeFrame& frame);
    // The persistent copy target for the core's copy pass (registered on first use), or null.
    ID3D12Resource* beautyCopy(Renderer& renderer);

    bool isValid() const { return m_snapPso != nullptr && m_compositePso != nullptr; }
    bool hasSnapshot() const;

private:
    static constexpr UINT kBufferedFrames     = 2;
    static constexpr UINT kCaptureSrvCount    = 2; // attrib + depth
    static constexpr UINT kCompositeSrvCount  = 3; // snapshot + depth + beauty copy
    static constexpr UINT kSrvStride          = kCaptureSrvCount + kCompositeSrvCount;
    static constexpr UINT kSnapConstantCount  = 24;
    static constexpr UINT kViewConstantCount  = 44;

    // Snapshot (floor(w / kSnapshotDivisor)) and beauty copy are graph targets (render-graph plan
    // Phase 5), registered on first use.
    bool ensureTargets(Renderer& renderer);

    ComPtr<ID3D12RootSignature>  m_snapRoot;
    ComPtr<ID3D12RootSignature>  m_compositeRoot;
    ComPtr<ID3D12PipelineState>  m_snapPso;
    ComPtr<ID3D12PipelineState>  m_compositePso;
    ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    D3D12_CPU_DESCRIPTOR_HANDLE  m_gpuCpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE  m_gpu{};
    UINT                         m_srvIncr = 0;
    GraphTargets*                m_targets = nullptr;
    GraphTarget                  m_snap;
    GraphTarget                  m_copy;
    uint64_t                     m_snapshotGeneration = 0;
    bool                         m_haveSnapshot       = false;
};

} // namespace Dark
