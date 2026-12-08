#pragma once

#include <cstdint>

struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12GraphicsCommandList;

namespace Dark
{

// ARGB colors shared by PIX (GPU + CPU) and NVTX (CPU). PIX, Nsight Graphics, and
// Nsight Systems all read the GPU events. NVTX is what Nsight shows on the CPU.
namespace ProfileColor
{
constexpr uint32_t Frame            = 0xFF9AA0A6;
constexpr uint32_t EcsUpdate        = 0xFF34A853;
constexpr uint32_t Shadows          = 0xFF6B4C9A;
constexpr uint32_t ShadowCascade    = 0xFF8E6CC0;
constexpr uint32_t GBuffer          = 0xFF1E8E3E;
constexpr uint32_t ForwardOpaque    = 0xFF43A047;
constexpr uint32_t Terrain          = 0xFF6B8E23;
constexpr uint32_t Grass            = 0xFF8BC34A;
constexpr uint32_t TerrainDepth     = 0xFF3D5C1E;
constexpr uint32_t OpaqueMeshes     = 0xFF00897B;
constexpr uint32_t OpaqueModels     = 0xFF00ACC1;
constexpr uint32_t Projectiles      = 0xFFEF6C00;
constexpr uint32_t DeferredLighting = 0xFFF9A825;
constexpr uint32_t LocalLights      = 0xFFFF7043;
constexpr uint32_t Sky              = 0xFF1E88E5;
constexpr uint32_t Water            = 0xFF0277BD;
constexpr uint32_t Underwater       = 0xFF006064;
constexpr uint32_t Clouds           = 0xFF81D4FA;
constexpr uint32_t Translucent      = 0xFFEC407A;
constexpr uint32_t Particles        = 0xFFD81B60;
constexpr uint32_t Blood            = 0xFFC62828;
constexpr uint32_t Post             = 0xFFECEFF1;
constexpr uint32_t AutoExposure     = 0xFFFFD54F;
constexpr uint32_t Bloom            = 0xFFFFEE58;
constexpr uint32_t Taa              = 0xFFB39DDB;
constexpr uint32_t MotionBlur       = 0xFF7E57C2;
constexpr uint32_t Tonemap          = 0xFFFFFFFF;
constexpr uint32_t Gtao             = 0xFF8D6E63;
constexpr uint32_t Ssr              = 0xFF546E7A;
constexpr uint32_t Hud              = 0xFFE53935;
constexpr uint32_t Movie            = 0xFFAD1457;
constexpr uint32_t ImGui            = 0xFF5C6BC0;
constexpr uint32_t DebugOverlay     = 0xFF78909C;
constexpr uint32_t Menu             = 0xFF8E24AA;
constexpr uint32_t Loading          = 0xFF26A69A;
constexpr uint32_t Sprites          = 0xFF26C6DA;
constexpr uint32_t Background       = 0xFF4FC3F7;
constexpr uint32_t Grid             = 0xFF90A4AE;
constexpr uint32_t Gizmos           = 0xFFFFB74D;
constexpr uint32_t Skeleton         = 0xFFAED581;
constexpr uint32_t Collision        = 0xFFFFA726;
} // namespace ProfileColor

// One slot per swap-chain frame, with a graphics and a compute timestamp heap. Neither is reused
// until Renderer has waited for that slot (the slot's graphics work waits for its compute work),
// which is when the previous submission's resolves are safe to map.
constexpr uint32_t kProfileGpuSlots   = 2;
constexpr uint32_t kProfileMaxRanges  = 192;
constexpr uint32_t kProfileNameBytes  = 48;

// gpuMs is negative when the range had no GPU timestamp (CPU-only PIX scope, or a compute range
// on a device whose compute queue has no timestamps). compute: its GPU scope was on the compute
// list; gpuMs then comes from the compute queue's clock.
struct ProfileRange
{
    char     name[kProfileNameBytes]{};
    uint32_t color   = 0;
    float    cpuMs   = 0.0f;
    float    gpuMs   = -1.0f;
    uint16_t depth   = 0;
    bool     compute = false;
};

// The in-game panel reads this. GPU columns match the CPU ranges, so the snapshot
// is the newest frame whose timestamp resolves have been mapped (one or two frames
// behind the one being recorded).
struct ProfileSnapshot
{
    float        fps        = 0.0f;
    float        frameMs    = 0.0f;
    float        cpuMs      = 0.0f;
    float        gpuMs      = 0.0f; // graphics wall time (the "Frame" scope)
    bool         gpuValid   = false;
    float        computeMs  = 0.0f; // compute-queue busy time: the outermost timed compute ranges
    bool         computeValid = false;
    uint32_t     rangeCount = 0;
    ProfileRange ranges[kProfileMaxRanges]{};
};

// Call once after the device exists so the first frame does not pay NVTX init.
void profileStartup();

// Bracket Application's frame, outside Present, so CPU time is work and frameMs is the real interval.
void profileFrameBegin();
void profileFrameEnd(float dtSeconds);

// Timestamp queries for GpuScope. Safe to call again; a failed init leaves CPU timings working.
bool profileTimersInit(ID3D12Device* device, ID3D12CommandQueue* queue);
void profileTimersShutdown();
// As profileTimersShutdown, but drops the query heaps and readbacks without Release: the GPU
// may still use them. For a Renderer teardown whose final drain failed.
void profileTimersAbandon();
// Compute-queue timestamps, after profileTimersInit. Without support (RhiCaps::computeTimestamps)
// compute ranges keep no GPU time and this logs once; graphics timing is unaffected.
bool profileComputeTimersInit(ID3D12Device* device, ID3D12CommandQueue* computeQueue, bool timestampsSupported);
// Read the slot's previous resolves, then start new query cursors. cmd is the graphics list;
// computeCmd the compute list when this frame may record on it.
void profileTimersBeginFrame(uint32_t frameSlot, ID3D12GraphicsCommandList* cmd, ID3D12GraphicsCommandList* computeCmd = nullptr);
// Resolve this frame's timestamps. Call after the last GpuScope and before Close.
void profileTimersResolve(ID3D12GraphicsCommandList* cmd);
// Resolve the compute queries stamped since the last call. Call before every Close of the
// compute list: each submitted part resolves its own queries.
void profileTimersResolveCompute(ID3D12GraphicsCommandList* computeCmd);

enum class ProfileQueue : uint8_t
{
    Graphics,
    Compute,
};

// Test seam: replaces the D3D12 query calls (EndQuery, ResolveQueryData, the readback map) and
// the PIX command-list events, so the slot and range bookkeeping runs without a device.
struct ProfileGpuTestOps
{
    void* user = nullptr;
    void (*stamp)(void* user, ProfileQueue queue, uint32_t slot, uint32_t query)                    = nullptr;
    void (*resolve)(void* user, ProfileQueue queue, uint32_t slot, uint32_t first, uint32_t count)   = nullptr;
    const uint64_t* (*read)(void* user, ProfileQueue queue, uint32_t slot, uint32_t count)          = nullptr;
};
// computeFrequency 0: the compute queue has no timestamps. profileTimersShutdown removes the ops.
void profileTimersInitForTest(const ProfileGpuTestOps* ops, uint64_t graphicsFrequency, uint64_t computeFrequency);

// Milliseconds between two stamps of one queue; negative when either query is missing or
// outside the resolved count, or there are no stamps or frequency.
inline float profileRangeGpuMs(uint32_t begin, uint32_t end, const uint64_t* stamps, uint32_t count, uint64_t frequency)
{
    if (stamps == nullptr || frequency == 0 || begin >= count || end >= count || end < begin)
        return -1.0f;
    const uint64_t delta = stamps[end] >= stamps[begin] ? stamps[end] - stamps[begin] : 0;
    return static_cast<float>(static_cast<double>(delta) * 1000.0 / static_cast<double>(frequency));
}

// Compute-queue busy time: the sum of the timed compute ranges not nested in another timed
// compute range (passes on one queue run one after another). valid is false without any.
inline float profileComputeBusyMs(const ProfileRange* ranges, uint32_t count, bool& valid)
{
    valid          = false;
    float total    = 0.0f;
    int   openDepth = -1;
    for (uint32_t i = 0; ranges != nullptr && i < count; ++i)
    {
        const ProfileRange& r = ranges[i];
        if (openDepth >= 0 && static_cast<int>(r.depth) <= openDepth)
            openDepth = -1;
        if (!r.compute || r.gpuMs < 0.0f || openDepth >= 0)
            continue;
        total += r.gpuMs;
        valid     = true;
        openDepth = static_cast<int>(r.depth);
    }
    return total;
}

const ProfileSnapshot& profileSnapshot();

void profileCpuBegin(const char* name, uint32_t argb);
void profileCpuEnd();
// Main thread only. gpuMs stays negative. A full range array drops this sample and warns once per frame.
void profileAppendCpuRange(const char* name, float cpuMs);
void profileGpuBegin(ID3D12GraphicsCommandList* cmd, const char* name, uint32_t argb);
void profileGpuEnd(ID3D12GraphicsCommandList* cmd);
// A list closed and submitted mid-scope (a cross-queue split): suspend ends the marker events open
// on `cmd` before its Close; resume begins them again on the list that continues the work (`to`,
// which may be the same list after its Reset). Timestamps are not re-stamped: a scope's begin and
// end stamps may sit in different lists of one queue.
void profileGpuSuspend(ID3D12GraphicsCommandList* cmd);
void profileGpuResume(ID3D12GraphicsCommandList* from, ID3D12GraphicsCommandList* to);

class CpuScope
{
public:
    explicit CpuScope(const char* name, uint32_t argb = ProfileColor::EcsUpdate)
    {
        if (!name || !name[0])
            return;
        profileCpuBegin(name, argb);
        m_open = true;
    }

    ~CpuScope()
    {
        if (m_open)
            profileCpuEnd();
    }

    CpuScope(const CpuScope&)            = delete;
    CpuScope& operator=(const CpuScope&) = delete;

private:
    bool m_open = false;
};

// CPU range for the recording cost, plus a command-list event for the GPU timeline.
class GpuScope
{
public:
    GpuScope(ID3D12GraphicsCommandList* cmd, const char* name, uint32_t argb = ProfileColor::Frame)
    {
        if (!cmd || !name || !name[0])
            return;
        profileCpuBegin(name, argb);
        profileGpuBegin(cmd, name, argb);
        m_cmd = cmd;
    }

    ~GpuScope()
    {
        if (!m_cmd)
            return;
        profileGpuEnd(m_cmd);
        profileCpuEnd();
    }

    GpuScope(const GpuScope&)            = delete;
    GpuScope& operator=(const GpuScope&) = delete;

private:
    ID3D12GraphicsCommandList* m_cmd = nullptr;
};

// The GPU marker scopes (PIX begin/end events) open on each command list, innermost last. A
// marker event must begin and end on the same list, so when a list is closed and submitted
// mid-scope (a cross-queue split) its open markers are ended first, innermost first, and begun
// again on the list that continues the work, outermost first. Names are not copied: they must
// stay valid until the scope ends (literals, or graph-arena names during execute).
class GpuMarkerStack
{
public:
    static constexpr uint32_t kMaxDepth = 32;

    struct Marker
    {
        ID3D12GraphicsCommandList* cmd  = nullptr;
        const char*                name = nullptr;
        uint32_t                   argb = 0;
    };

    // False when full: the marker still begins and ends, but a split cannot close it.
    bool push(ID3D12GraphicsCommandList* cmd, const char* name, uint32_t argb)
    {
        if (m_depth >= kMaxDepth)
        {
            ++m_overflow;
            return false;
        }
        m_markers[m_depth++] = Marker{ cmd, name, argb };
        return true;
    }
    // Drops the innermost marker on `cmd` (scopes on one list nest; other lists are left alone).
    void pop(ID3D12GraphicsCommandList* cmd)
    {
        if (m_overflow > 0)
        {
            --m_overflow;
            return;
        }
        for (uint32_t i = m_depth; i-- > 0;)
        {
            if (m_markers[i].cmd != cmd)
                continue;
            for (uint32_t j = i + 1; j < m_depth; ++j)
                m_markers[j - 1] = m_markers[j];
            --m_depth;
            return;
        }
    }
    // Ends every marker open on `cmd`, innermost first. The markers stay on the stack.
    template <class End> uint32_t suspend(ID3D12GraphicsCommandList* cmd, End&& end) const
    {
        uint32_t n = 0;
        for (uint32_t i = m_depth; i-- > 0;)
            if (m_markers[i].cmd == cmd)
            {
                end(m_markers[i]);
                ++n;
            }
        return n;
    }
    // Begins the markers suspended from `from` again on `to`, outermost first, and moves them there.
    template <class Begin> uint32_t resume(ID3D12GraphicsCommandList* from, ID3D12GraphicsCommandList* to, Begin&& begin)
    {
        uint32_t n = 0;
        for (uint32_t i = 0; i < m_depth; ++i)
            if (m_markers[i].cmd == from)
            {
                m_markers[i].cmd = to;
                begin(m_markers[i]);
                ++n;
            }
        return n;
    }
    uint32_t depth() const
    {
        return m_depth;
    }

private:
    Marker   m_markers[kMaxDepth];
    uint32_t m_depth    = 0;
    uint32_t m_overflow = 0; // scopes past kMaxDepth; they end first
};

} // namespace Dark
