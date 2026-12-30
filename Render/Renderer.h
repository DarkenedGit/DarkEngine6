#pragma once
#include "Render/DebugRenderState.h"
#include "Render/DepthState.h"
#include "Render/FrameQueues.h"
#include "Render/GpuRetireQueue.h"
#include "Render/LightingViews.h"
#include "Render/RenderTargetPool.h"
#include "Render/PresentStatus.h"
#include "Render/ResourceStateTracker.h"
#include "Render/RhiDevice.h"
#include "Core/UiPalette.h"

#include <cstdint>
#include <d3d12.h>
#include <filesystem>
#include <dxgi1_6.h>
#include <memory>
#include <unknwn.h>
#include <wrl/client.h>

namespace Dark
{

    class Window;
    class DescriptorRingHeap;
    class GraphTargets;
    class GpuAllocator;
    class GpuResource;
    class SceneBuffers;
    class Texture2D;
    class GpuResourceCache;
    class MipGenerator;
    enum class MipFilter : uint8_t;

    // No device and no window. debugState() and frameIndex() stay usable.
    struct RendererTestDevice
    {
    };

    using Microsoft::WRL::ComPtr;

    struct FrameStats
    {
        uint32_t drawCalls = 0;
        uint32_t triangles = 0;
    };

    // completed: fence value that satisfied the wait.
    // waitedValue: m_fenceValues[slot] BEFORE the increment in moveToNextFrame.
    // storedValue: m_fenceValues[slot] AFTER that increment (signaled by this frame's Present).
    // Reset is legal when the wait has happened. completed >= storedValue is the wrong test.
    inline bool allocatorResetAllowed(uint64_t completed, uint64_t waitedValue, uint64_t storedValue)
    {
        return completed >= waitedValue && storedValue == waitedValue + 1;
    }

    // A removed device completes every fence at UINT64_MAX. That is not a successful wait:
    // a drain would look finished and shutdown would Release resources without a DRED dump.
    // deviceRemoved is FAILED(GetDeviceRemovedReason()); a healthy or missing device is false.
    inline bool fenceIndicatesDeviceRemoved(uint64_t completed, bool deviceRemoved = false)
    {
        return deviceRemoved || completed == UINT64_MAX;
    }

    inline bool fenceValueReached(uint64_t completed, uint64_t wanted)
    {
        return !fenceIndicatesDeviceRemoved(completed) && completed >= wanted;
    }

    // WaitForSingleObjectEx is only a wake-up. Success requires fenceValueReached,
    // including after WAIT_OBJECT_0 (the shared auto-reset event can fire for another fence).
    enum class FenceWaitStatus
    {
        Complete = 0,
        KeepWaiting,
        TimedOut,
        Failed
    };

    // wake: 0 = WAIT_OBJECT_0, 1 = WAIT_TIMEOUT, anything else is a wait failure.
    inline FenceWaitStatus fenceWaitStep(uint64_t completed, uint64_t wanted, unsigned wake, bool timeLeft)
    {
        if (fenceIndicatesDeviceRemoved(completed))
            return FenceWaitStatus::Failed;
        if (completed >= wanted)
            return FenceWaitStatus::Complete;
        if (wake == 0)
            return timeLeft ? FenceWaitStatus::KeepWaiting : FenceWaitStatus::TimedOut;
        if (wake == 1 || !timeLeft)
            return FenceWaitStatus::TimedOut;
        return FenceWaitStatus::Failed;
    }

    // SetEventOnCompletion cannot be cancelled. A second arm on the same event is illegal
    // until the armed fence has reached armedValue (callers then poll or leak the handle).
    inline bool fenceEventMayArm(const void* armedFence, uint64_t armedValue, uint64_t armedCompleted)
    {
        return armedFence == nullptr || armedCompleted >= armedValue;
    }

    // DRED (auto-breadcrumbs + page faults) in every build. flag is DE_D3D12_DRED's first
    // character (0 when unset): '0' turns it off, '1' forces it on even under PIX/Nsight,
    // whose captures would otherwise record the breadcrumb writes.
    inline bool dredWanted(wchar_t flag, bool toolAttached)
    {
        return flag == L'1' || (flag != L'0' && !toolAttached);
    }

    // waitForGpu signals one past the last successful graphics-queue Signal, never a
    // smaller leftover slot value (moveToNextFrame may have advanced the index already).
    inline uint64_t graphicsDrainSignalValue(uint64_t lastSubmitted)
    {
        return lastSubmitted + 1;
    }

    // Native Direct3D 12 renderer: device, graphics queue, flip-model swap chain,
    // double-buffered RTVs, depth buffer, the main command list, and one shadow list per slot.
    class Renderer : public FrameQueues
    {
    public:
        static constexpr uint32_t kFrameCount = 2;

        explicit Renderer(Window& window, bool vsync = true);
        explicit Renderer(RendererTestDevice);
        ~Renderer();

        Renderer(const Renderer&)            = delete;
        Renderer& operator=(const Renderer&) = delete;

        bool isValid() const { return m_valid; }
        // Device caps filled at startup (plan §3.15). Zeroed for the RendererTestDevice shell.
        const RhiCaps& caps() const { return m_caps; }

        bool beginFrame();
        bool endFrame();

        // Off: the shadow worker, the only user of the shadow list, stays off.
        void setShadowSeparateList(bool enabled) { m_shadowSeparateList = enabled; }
        bool shadowSeparateList() const { return m_shadowSeparateList; }

        // No Reset. The shadow worker records with these after beginFrame waited the slot.
        ID3D12GraphicsCommandList* shadowCommandList() const;
        ID3D12CommandAllocator*    shadowCommandAllocator() const;
        void noteShadowListReset();
        void adoptClosedShadowList();
        // Waits for the shadow worker of this slot (frameJoinRender). A graphics part submit calls it
        // first: the shadow list must be closed before it can go in front of the first part.
        void setRenderJoin(bool (*join)(void* user), void* user)
        {
            m_renderJoin     = join;
            m_renderJoinUser = user;
        }

        // Frame queues (render-graph plan Phase 10). The compute queue is optional: when it could not
        // be created the renderer logs once and every pass stays on the graphics queue.
        bool asyncComputeReady() const
        {
            return m_computeQueue && m_computeList && m_computeFence && m_graphicsSyncFence && !m_compute.disabled();
        }
        ID3D12GraphicsCommandList* graphicsList() override
        {
            return m_commandList.Get();
        }
        ID3D12GraphicsCommandList* computeList() override;
        // Closes and submits the main list (after the shadow list, once), then reopens it on the same
        // allocator with the frame viewport and scissor; nothing else stays bound.
        bool                submitGraphicsPart() override;
        bool                submitComputePart() override;
        uint64_t            signalQueue(Rg::Queue queue) override;
        bool                waitQueue(Rg::Queue waitQueue, Rg::Queue signalQueue, uint64_t value) override;
        DescriptorRingHeap* frameDescriptorRing() override
        {
            return m_descriptorRing.get();
        }
        uint32_t graphicsPartsSubmitted() const
        {
            return m_submitOrder.partsSubmitted();
        }
        // Ok includes DXGI_STATUS_OCCLUDED. DeviceRemoved is sticky for deviceRemoved().
        PresentStatus presentStatus();
        bool          present();
        // True when a fence wait already gave up, or GetDeviceRemovedReason() fails.
        bool deviceRemoved() const;

        void setVsync(bool vsync) { m_vsync = vsync; }

        // Recreate back buffers + depth for a new client size (no-op if unchanged).
        bool resize(uint32_t width, uint32_t height);

        // After waitForGpu on currentIndex, every in-flight slot must share that next
        // fence value. ResizeBuffers may change GetCurrentBackBufferIndex(); signaling
        // a stale smaller value can hang WaitForSingleObject on the fence.
        static void broadcastFenceValueAfterWait(uint64_t* values, uint32_t count, uint32_t currentIndex);

        // Drain the graphics and compute queues (teardown / resize). Uploads should not call this.
        // True only when the CPU observed the signaled fence value. False leaves in-flight
        // resources alone and sets a sticky unreachable flag; do not Release or ResizeBuffers.
        bool waitForGpu();

        // GPU copy of upload→default buffers. Prefers the COPY queue, then
        // graphics-queue Wait — CPU does not stall. srcA/srcB must stay alive
        // until pumpDeferredReleases (caller should deferRelease them). The
        // allocator/list pair comes from a pool and is reused only after the fence
        // signaled behind it (copy fence, or texUpdateFence without a copy queue).
        bool submitBufferCopies(ID3D12Resource* dstA, ID3D12Resource* srcA, uint64_t bytesA, ID3D12Resource* dstB, ID3D12Resource* srcB, uint64_t bytesB);

        // Copy upload footprints into a texture created in COMMON. Records on the
        // graphics queue: COMMON → COPY_DEST, copy, then PIXEL_SHADER_RESOURCE.
        // A COPY list rejects COPY_DEST (#1334) and did not leave sampled texels.
        // CPU does not stall. upload must stay alive until pumpDeferredReleases
        // (caller should deferRelease it). *queued is set once the GPU may reference
        // dst or upload; on false with queued, keep both alive via deferRelease.
        // The pooled pair is reused only after the texUpdateFence value signaled behind it.
        bool submitTextureCopies(ID3D12Resource* dst, ID3D12Resource* upload, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT* footprints, UINT count, bool* queued = nullptr);

        // generateTextureMips needs both: the generator's pipelines (built at init) and typed UAV
        // stores for the view format (cached per format). Without them, build mips on the CPU.
        bool gpuMipGenReady() const;
        bool typedUavStoreSupported(DXGI_FORMAT viewFormat);

        // Fills mips 1 and lower of texture from mip 0 with a compute downsample on the graphics
        // queue, after any copy already submitted there. Every subresource is in
        // PIXEL_SHADER_RESOURCE before and after. texture has ALLOW_UNORDERED_ACCESS and the full
        // chain for width x height. viewFormat is a typed, non-_SRGB view of it. False submits nothing.
        bool generateTextureMips(ID3D12Resource* texture, DXGI_FORMAT viewFormat, MipFilter filter, uint32_t width, uint32_t height);

        // Per-frame upload into a texture left in COMMON (first use of the slot) or
        // PIXEL_SHADER_RESOURCE. One graphics list: that state → COPY_DEST, copy,
        // then PIXEL_SHADER_RESOURCE, then signal m_texUpdateFence. Does not signal
        // m_fenceValues and does not wait on the CPU. The allocator/list pair comes from
        // m_directUploadLists: a pooled pair is created only when none is free, and is reused only
        // after m_texUpdateFence passes the value signaled behind it.
        bool submitTextureUpdate(ID3D12Resource* dst, D3D12_RESOURCE_STATES before, ID3D12Resource* upload, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint);

        // Frame capture: the next endFrame copies the back buffer (after every pass, ImGui
        // included) to a readback buffer, drains the queue once, and writes an opaque PNG.
        // One shot; a second request before endFrame replaces the path.
        void requestBackBufferCapture(const std::filesystem::path& png);
        // True when the last requested capture was written. Clears the result.
        bool takeBackBufferCaptureResult();

        // Logs the removed reason and, when DRED was on at device creation, the auto-breadcrumb
        // trail and the page-fault allocations. Once per device. Safe with no device.
        void logDeviceRemoved(const char* where);

        // Adapter the device was created on. Zero if the device is not up.
        LUID adapterLuid() const;

        // A DIRECT upload list from the pool shared with submitTextureCopies, fenced by
        // m_texUpdateFence, so repeated tex updates in one frame never reset a list in flight.
        // One record after this, then executeTexUpdateDirect.
        ID3D12GraphicsCommandList* beginTexUpdateDirect();

        // Close the list beginTexUpdateDirect opened, execute it on the graphics queue,
        // signal m_texUpdateFence and return the pair to the pool behind that value.
        bool executeTexUpdateDirect();

        // Graphics-queue upload fence: submitTextureUpdate, executeTexUpdateDirect and the
        // DIRECT copies of submitTextureCopies / submitBufferCopies signal it. Values only grow.
        ID3D12Fence* texUpdateFence() const
        {
            return m_texUpdateFence.Get();
        }
        // Last value signaled on texUpdateFence. 0 if nothing has been signaled.
        UINT64 texUpdateFenceValue() const
        {
            return m_texUpdateFenceValue;
        }

        // Keep a resource/allocator/list until in-flight GPU work that used it is done:
        // held until the graphics fence passes this frame's signal (nextGraphicsSignal()).
        // Copy-queue work recorded before that signal is waited on by the graphics queue.
        void deferRelease(IUnknown* obj);
        // Same fence rule for a GpuAllocator resource (resource, allocation, pool, allocator).
        // Leaves r empty.
        void deferRelease(GpuResource&& r);
        // Persistent ring descriptors. Freed once the graphics fence passes this frame's signal.
        // kInvalid and a zero count are not queued.
        void deferFreeDescriptors(uint32_t offset, uint32_t count);
        // Releases what the graphics fence has passed. Does not depend on frames advancing.
        void pumpDeferredReleases();
        // The value this frame's graphics-queue Signal will use. 0 without a device.
        uint64_t nextGraphicsSignal() const;
        // Graphics fence completed value; UINT64_MAX without a fence (nothing can be in flight)
        // and after device removal.
        uint64_t completedGraphicsFence() const;

        ID3D12Device* device()
        {
            return m_device.Get();
        }
        ID3D12GraphicsCommandList* commandList()
        {
            return m_commandList.Get();
        }
        ID3D12CommandQueue* queue()
        {
            return m_commandQueue.Get();
        }
        IDXGISwapChain3* swapChain()
        {
            return m_swapChain.Get();
        }

        uint32_t width() const
        {
            return m_width;
        }
        uint32_t height() const
        {
            return m_height;
        }
        uint32_t frameIndex() const
        {
            return m_frameIndex;
        }
        void setFrameIndexForTest(uint32_t frame);

        const FrameStats& stats() const
        {
            return m_stats;
        }
        FrameStats& stats()
        {
            return m_stats;
        }

        void bindColorTargetOnly();
        // The back buffer alone (no DSV, no transitions): what ImGui, the HUD and the movie draw into
        // after the graph, which may have cleared the output-merger bindings.
        void                        bindBackBuffer();
        void setClearColor(float r, float g, float b, float a = 1.0f);
        const float* clearColor() const { return m_clearColor; }
        void transitionDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after);
        void transitionHdr(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after);
        D3D12_CPU_DESCRIPTOR_HANDLE depthSrvCpu() const { return m_depthSrvCpu; }
        ID3D12Resource*             depthResource() const;
        D3D12_CPU_DESCRIPTOR_HANDLE depthDsv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE depthReadOnlyDsv() const;
        // Graph-owned persistent targets (render-graph plan Phase 5). Null on a test shell.
        GraphTargets*               targets() const { return m_targets.get(); }
        // The D3D12MA allocator persistent resources come from. Null on a test shell or before init.
        GpuAllocator*               gpuAllocator() const;
        // The shader-visible descriptor ring (render-graph plan §3.9); null when it failed to create.
        DescriptorRingHeap*         descriptorRing() const { return m_descriptorRing.get(); }
        // GPU drains taken by resize(); the Phase 5 gate expects exactly one per resize.
        uint32_t                    resizeDrainCount() const { return m_resizeDrains; }
        ID3D12Resource*             albedoResource() const;
        ID3D12Resource*             attribResource() const;
        // Frame graph imports (render-graph plan Phase 4). Null when the target does not exist.
        ID3D12Resource*             backBufferResource() const;
        D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv() const; // this frame's back buffer
        ID3D12Resource*             velocityResource() const;
        ID3D12Resource*             aoResource() const;
        ID3D12Resource*             surfaceTagResource() const;
        ID3D12Resource*             postResource() const;
        float                       depthClearValue() const { return kDepthClear; }
        const D3D12_VIEWPORT& viewport() const { return m_viewport; }
        const D3D12_RECT&     scissor() const { return m_scissor; }

        // HDR + G-buffer targets for the 3D hosts (Sandbox, Editor). A 3D host treats failure as a fatal init error.
        // 2D hosts never call it and draw straight to the swap chain.
        bool        createSceneTargets();
        bool        hasSceneBuffers() const;
        DXGI_FORMAT sceneColorFormat() const;

        void bindHdr(bool bindDepth);
        void bindHdrColorTarget();
        // The HDR target's optimized clear (linear), for the Decals entry's clear pass.
        const float* hdrClearColor() const;
        void setLocalShadowSrvs(D3D12_CPU_DESCRIPTOR_HANDLE arrayCpu, D3D12_CPU_DESCRIPTOR_HANDLE recordsCpu);
        void setHeightSrv(D3D12_CPU_DESCRIPTOR_HANDLE heightCpu);
        void setIblSrvs(D3D12_CPU_DESCRIPTOR_HANDLE irradianceCpu, D3D12_CPU_DESCRIPTOR_HANDLE prefilterCpu, D3D12_CPU_DESCRIPTOR_HANDLE brdfLutCpu);
        bool iblIrradianceIs(D3D12_CPU_DESCRIPTOR_HANDLE irradianceCpu) const
        {
            return irradianceCpu.ptr != 0 && m_iblIrrCpu.ptr == irradianceCpu.ptr;
        }
        void setLightingAlbedoRaw(bool raw);

        bool ensureIblBrdfLut();
        D3D12_CPU_DESCRIPTOR_HANDLE iblBrdfLutCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE iblDummyCubeCpu() const { return m_iblDummyCubeCpu; }
        D3D12_CPU_DESCRIPTOR_HANDLE iblDummyLutCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE ssrDummyCpu() const;

        GpuResourceCache&       gpuResources();
        const GpuResourceCache& gpuResources() const;

        ID3D12Resource*             hdr() const;
        D3D12_CPU_DESCRIPTOR_HANDLE hdrRtv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE albedoRtv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE attribRtv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE velocityRtv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE aoRtv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE surfaceTagRtv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE hdrSrvCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE postHdrSrvCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE postRtv() const;
        D3D12_CPU_DESCRIPTOR_HANDLE velocitySrvCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE albedoSrvCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE attribSrvCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE aoSrvCpu() const;
        D3D12_CPU_DESCRIPTOR_HANDLE surfaceTagSrvCpu() const;
        // CPU views the declared lighting passes copy into ring tables (render-graph plan Phase 6
        // part 4). Unset views are null SRVs; empty without scene buffers.
        LightingViews lightingViews() const;

        DebugRenderState&       debugState() { return m_debugState; }
        const DebugRenderState& debugState() const { return m_debugState; }

    private:
        bool initD3D12(Window& window);
        bool createRenderTargets();
        bool createDepthResources();
        void refreshDepthViews();
        void updateViewport();
        bool moveToNextFrame();
        bool signalTexUpdate(ID3D12CommandQueue* queue, const char* what);
        // A recording allocator/list pair from pool, or a one-off pair (slot kNone) when the pool is full.
        struct UploadList
        {
            size_t                            slot = UploadListPool::kNone;
            ComPtr<ID3D12CommandAllocator>    alloc;
            ComPtr<ID3D12GraphicsCommandList> list;
        };
        bool acquireUploadList(UploadListPool& pool, ID3D12Fence* fence, D3D12_COMMAND_LIST_TYPE type, const char* what, UploadList& out);
        // Executed. fenceValue is the value signaled behind it, or 0 when that Signal failed.
        void submitUploadList(UploadListPool& pool, UploadList& ul, uint64_t fenceValue);
        void closeProfileFrame();
        void createComputeQueue(); // optional: logs once and leaves async compute off on failure
        void resetComputeQueue();  // creation failure only: nothing was submitted yet
        // Submits the open compute list and has the graphics queue wait for this frame's compute work.
        // False when some of it could not be submitted or signalled: the frame fence does not cover it.
        bool joinComputeWork();
        void ensureIblDummyResources();
        void ensureSsrDummyResources();
        void applyIblSrvs();

        void recordBackBufferCapture();
        void writeBackBufferCapture();
        void configureDiagnostics(); // before CreateDXGIFactory / D3D12CreateDevice
        void attachDebugMessageLog(); // after D3D12CreateDevice: debug-layer and GBV messages -> DarkEngine6.log
        void detachDebugMessageLog(); // logs the message totals
        // Final drain failed: drop every GPU-object reference without Release, so member
        // destructors cannot release objects the GPU may still use. Leaks them until process exit.
        void abandonGpuObjects();

        ComPtr<ID3D12Device>              m_device;
        RhiCaps                           m_caps;
        std::unique_ptr<GraphTargets>     m_targets; // after m_device; shut down explicitly in ~Renderer
        std::unique_ptr<DescriptorRingHeap> m_descriptorRing; // after m_device
        ComPtr<ID3D12CommandQueue>        m_commandQueue;
        ComPtr<ID3D12CommandQueue>        m_copyQueue;
        ComPtr<ID3D12Fence>               m_copyFence;
        UINT64                            m_copyFenceValue = 1;
        GpuRetireQueue                    m_deferredGpu;       // graphics fence values
        UploadListPool                    m_copyUploadLists;   // COPY lists; m_copyFence values
        UploadListPool                    m_directUploadLists; // DIRECT upload lists; m_texUpdateFence values
        // List beginTexUpdateDirect handed out, until executeTexUpdateDirect submits it.
        UploadList m_texUpdateDirect;
        bool       m_texUpdateDirectOpen = false;
        ComPtr<IDXGISwapChain3>           m_swapChain;
        ComPtr<ID3D12DescriptorHeap>      m_rtvHeap;
        // Enhanced-barrier state of the back buffers and every graph target (Phase 6); the main thread's
        // frame tracker from initD3D12 until the destructor.
        ResourceStateTracker              m_stateTracker;
        ComPtr<ID3D12Resource>            m_renderTargets[kFrameCount];
        Rg::TargetId                      m_depthId;
        D3D12_CPU_DESCRIPTOR_HANDLE       m_depthSrvCpu{};
        ComPtr<ID3D12CommandAllocator>    m_commandAllocators[kFrameCount];
        ComPtr<ID3D12GraphicsCommandList> m_commandList;
        ComPtr<ID3D12CommandAllocator>    m_texUpdateCopyAlloc[kFrameCount];
        ComPtr<ID3D12GraphicsCommandList> m_texUpdateCopyList[kFrameCount];
        ComPtr<ID3D12CommandAllocator>    m_shadowAlloc[kFrameCount];
        ComPtr<ID3D12GraphicsCommandList> m_shadowList[kFrameCount];
        ComPtr<ID3D12Fence>               m_texUpdateFence;
        UINT64                            m_texUpdateFenceValue = 0;
        ComPtr<ID3D12Fence>               m_fence;
        // Async compute (Phase 10). The compute allocator of a slot is reset when the slot's frame fence
        // has passed: every frame's last graphics part waits for its compute work first.
        ComPtr<ID3D12CommandQueue>        m_computeQueue;
        ComPtr<ID3D12CommandAllocator>    m_computeAlloc[kFrameCount];
        ComPtr<ID3D12GraphicsCommandList> m_computeList;
        ComPtr<ID3D12Fence>               m_computeFence;
        ComPtr<ID3D12Fence>               m_graphicsSyncFence;
        UINT64                            m_computeFenceValue     = 0;
        UINT64                            m_graphicsSyncValue     = 0;
        ComputeFrameState                 m_compute;
        FrameSubmitOrder                  m_submitOrder;
        bool (*m_renderJoin)(void* user)                       = nullptr;
        void*                              m_renderJoinUser    = nullptr;
        bool                               m_splitShadowLogged = false;
        GpuResource                       m_captureReadback;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_captureFootprint{};
        UINT64                             m_captureBytes = 0; // GetCopyableFootprints total; the Map range
        std::filesystem::path             m_capturePath;
        bool                              m_capturePending = false;
        bool                              m_captureRecorded = false;
        bool                              m_captureWritten = false;
        ComPtr<IUnknown>                  m_infoQueue; // ID3D12InfoQueue1 when the runtime has it
        DWORD                             m_infoQueueCookie = 0;
        bool                              m_debugLayerEnabled = false;
        bool                              m_dredEnabled = false;
        bool                              m_removedLogged = false;

        UINT64 m_fenceValues[kFrameCount] = {};
        HANDLE m_fenceEvent               = nullptr;
        // Last ID3D12Fence* / value passed to SetEventOnCompletion on m_fenceEvent.
        ID3D12Fence* m_fenceEventArmedFence = nullptr;
        UINT64       m_fenceEventArmedValue = 0;
        // Last value successfully Signal()'d on the graphics queue to m_fence.
        UINT64 m_lastGraphicsSignal = 0;
        // Sticky: a bounded fence wait timed out or a graphics Signal failed.
        bool m_gpuUnreachable = false;

        UINT     m_frameIndex        = 0;
        UINT     m_rtvDescriptorSize = 0;
        uint32_t m_resizeDrains      = 0;
        UINT     m_swapChainFlags    = 0;
        uint32_t m_width             = 0;
        uint32_t m_height            = 0;

        D3D12_VIEWPORT m_viewport{};
        D3D12_RECT     m_scissor{};

        FrameStats       m_stats{};
        float            m_clearColor[4]{ UiPalette::kVoid.r, UiPalette::kVoid.g, UiPalette::kVoid.b, UiPalette::kVoid.a };
        bool             m_valid               = false;
        bool             m_testShell       = false;
        bool             m_vsync               = true;
        bool             m_shadowSeparateList  = true;
        bool             m_shadowListOpen      = false;
        bool             m_shadowListRecorded  = false;
        bool             m_frameSubmitted      = false;
        bool             m_profileFrame    = false;
        std::unique_ptr<SceneBuffers>     m_sceneBuffers;
        std::unique_ptr<Texture2D>        m_fogHeightDummy;
        std::unique_ptr<Texture2D>        m_iblBrdfLut;
        std::unique_ptr<Texture2D>        m_iblDummyLut;
        std::unique_ptr<Texture2D>        m_ssrDummy;
        GpuResource                       m_iblDummyCube;
        ComPtr<ID3D12DescriptorHeap>      m_iblDummyCubeCpuHeap;
        D3D12_CPU_DESCRIPTOR_HANDLE       m_iblDummyCubeCpu{};
        std::unique_ptr<GpuResourceCache> m_gpuResources;
        std::unique_ptr<MipGenerator>     m_mipGen; // null when its pipelines failed to build
        D3D12_CPU_DESCRIPTOR_HANDLE   m_heightCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE   m_iblIrrCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE   m_iblPrefCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE   m_iblLutCpu{};
        DebugRenderState m_debugState{};
    };

} // namespace Dark
