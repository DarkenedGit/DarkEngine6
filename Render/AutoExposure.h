#pragma once

#include "Render/GraphTargets.h"

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

class Renderer;

using Microsoft::WRL::ComPtr;

enum class ExposureMode : uint8_t
{
    Manual,
    Auto
};

// Correction on top of Environment::exposure(). Manual applies 0.
struct AutoExposureSettings
{
    ExposureMode mode        = ExposureMode::Auto;
    // Target for measured * envExposure, the metered luminance after the artistic exposure.
    // > 0 is a fixed key. <= 0 keys on the first good sample after restartAutoExposure, so Auto
    // starts at the authored look (correction 0) and then holds that brightness.
    float        key         = 0.0f;
    float        evBias      = 0.0f;
    float        maxEv       = 1.5f; // clamp of the correction, not of the artistic exposure
    float        adaptBright = 6.0f; // 1/s, view got brighter, exposure falls
    float        adaptDark   = 1.0f; // 1/s, view got darker, exposure rises
};

struct AutoExposureResult
{
    float measuredLuma  = 0.0f; // 0 = no sample this frame
    float evCorrection  = 0.0f;
    float finalExposure = 1.0f; // envExposure * exp2(evCorrection), or envExposure in Manual
};

struct AutoExposureState
{
    float ev  = 0.0f;
    float key = 0.0f; // the key taken from the first good sample; 0 until then (settings.key <= 0 only)
};

// One weighted luminance. weight <= 0 is ignored, matching a sky pixel in the pyramid.
struct LumaSample
{
    float weight = 0.0f;
    float luma   = 0.0f;
};

// 1×1 pair stored by AutoExposure.hlsl. weight <= 1e-6 → 0 so an all-sky frame is a missing sample.
float measuredLumaFromSums(float logSum, float weight);

// Geometric mean of the samples. A zero-weight sample does not move the result.
float logAverageLuma(const LumaSample* samples, int count);

// Zeroes the correction and keeps the taken key: a resize or a frame without samples must not
// re-key on whatever the view shows next.
inline void resetAutoExposure(AutoExposureState& state)
{
    state.ev = 0.0f;
}

// Zeroes the correction and drops the taken key. Host calls this on scene load and when Auto is turned on.
inline void restartAutoExposure(AutoExposureState& state)
{
    state.ev  = 0.0f;
    state.key = 0.0f;
}

// evTarget = log2(key / (measured * envExposure)) + evBias, so the artistic exposure is not applied twice.
// measured <= 0 keeps state.ev and takes no key. Manual applies correction 0, does not adapt and takes no key.
// Auto with a missing sample still applies the held ev (0 until the first good sample).
AutoExposureResult adaptExposure(AutoExposureState& state, float measuredLuma, float envExposure, float dt, const AutoExposureSettings& settings);

// Quarter-res log/weight pyramid plus a double-buffered 1×1 readback.
// Read the frame-index slot before meter(); that slot was written the last time this
// frame index ran, and the per-frame fence has already waited for it.
class AutoExposurePipeline
{
public:
    static constexpr UINT kFrameCount = 2;
    static constexpr UINT kMaxLevels  = 16;

    AutoExposurePipeline() = default;
    ~AutoExposurePipeline();

    AutoExposurePipeline(const AutoExposurePipeline&)            = delete;
    AutoExposurePipeline& operator=(const AutoExposurePipeline&) = delete;

    // Builds the pipelines and the two readback buffers (D3D12MA, released behind the frame fence
    // through `renderer`; null: released at once, GPU idle; tests). The level chain is graph
    // transients, one per metered frame, so nothing else is registered. The readbacks, their written
    // flags and the host's adapted EV are the only state that outlives a frame.
    bool create(GraphTargets& targets, Renderer* renderer);

    // Level k as a graph transient: output-relative at 1 / (4 * 2^k) (graph sizes floor with a 1 pixel
    // minimum), RG32F. `levelName` is a literal.
    static Rg::TextureDesc levelDesc(UINT index);
    static const char*     levelName(UINT index);
    // Levels drawn for an output of w x h: the pyramid ends at the first 1x1 level. 0 when it never
    // reaches 1x1 within kMaxLevels (metering refuses).
    static uint32_t levelCount(uint32_t outputWidth, uint32_t outputHeight);

    // True when metering can run this frame: a valid pipeline and a transient heap. False otherwise;
    // the host then applies no correction, as with an invalid pipeline. `logSkip`: log the reason
    // once (the frame that asked for metering, not the host's per-frame query).
    bool canMeter(const GraphTargets* targets, bool logSkip = false) const;
    // The output size the pyramid is built for. True (and the readback is dropped) when it differs
    // from the last call: a resize makes the stored 1x1 stale. The first call only records.
    bool noteOutputSize(uint32_t width, uint32_t height);

    // Metering as graph passes: reduce (HDR + depth -> level 0), one downsample per level, then the
    // copy of the last level into this frame's readback slot. No step records a barrier; the passes
    // declare the levels, whose RTVs and extents come from the graph (PassContext).
    // hdrDepth: ring table of the scene HDR and depth SRVs; srcW x srcH is the HDR size.
    void drawReduce(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE hdrDepth, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW, uint32_t srcH) const;
    // Previous level (ring table `src`, srcW x srcH) -> `rtv` (dstW x dstH).
    void drawDownsample(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE src, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW, uint32_t srcH) const;
    // `last` (the 1x1 level, in COPY_SOURCE) -> readback slot frameIndex % kFrameCount.
    void copyToReadback(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex, ID3D12Resource* last);
    // 0 when this slot has not completed a copy, or the weight was 0.
    float readMeasuredLuma(uint32_t frameIndex) const;
    // Next reads return 0 until a later meter() completes. Does not change GPU memory.
    void invalidateReadback();
    bool isValid() const;
    void release();

private:
    static constexpr UINT kRootConstants = 0;
    static constexpr UINT kRootSrv       = 1;
    static constexpr UINT kConstantCount = 4;

    bool createPsos(ID3D12Device* device);
    bool createReadbacks(GraphTargets& targets);
    void resetReadbacks();
    void drawLevel(ID3D12GraphicsCommandList* cmd, ID3D12RootSignature* root, ID3D12PipelineState* pso, D3D12_GPU_DESCRIPTOR_HANDLE table,
                   D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW, uint32_t srcH) const;

    Renderer*                    m_renderer = nullptr; // deferRelease for the readbacks
    ComPtr<ID3D12RootSignature>  m_rootReduce;
    ComPtr<ID3D12RootSignature>  m_rootDownsample;
    ComPtr<ID3D12PipelineState>  m_psoReduce;
    ComPtr<ID3D12PipelineState>  m_psoDownsample;
    GpuResource                  m_readback[kFrameCount]{};
    void*                        m_readbackMapped[kFrameCount]{};
    bool                         m_slotWritten[kFrameCount]{};
    uint32_t                     m_outputWidth  = 0;
    uint32_t                     m_outputHeight = 0;
    mutable bool                 m_loggedSkip   = false;
};

} // namespace Dark
