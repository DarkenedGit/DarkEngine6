#include "Particles/GpuParticleSystem.h"
#include "Render/EnhancedBarrierEmitter.h"

#include "Assets/AssetManager.h"
#include "Core/Log.h"
#include "ECS/World.h"
#include "Math/Matrix4f.h"
#include "Particles/ParticleComponents.h"
#include "Particles/ParticleEmitter.h"
#include "Particles/ParticleMaterials.h"
#include "Particles/ParticleSpawn.h"
#include "Particles/ParticleTypes.h"
#include "Render/Camera3D.h"
#include "Render/FrameComposer.h"
#include "Render/GpuResourceCache.h"
#include "Render/GraphTargets.h"
#include "Render/Profile.h"
#include "Render/Renderer.h"
#include "Render/RgViews.h"
#include "Render/Texture2D.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <utility>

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

        bool (*g_testHook)(void* user, int op, uint64_t bytes, ID3D12Resource** out) = nullptr;
        void* g_testHookUser = nullptr;

        ComPtr<ID3D12Resource> hookedResource(UINT64 bytes)
        {
            ID3D12Resource* raw = nullptr;
            if (!g_testHook(g_testHookUser, kGpuParticleTestCommit, bytes, &raw) || !raw)
            {
                if (raw)
                    raw->Release();
                return nullptr;
            }
            ComPtr<ID3D12Resource> res;
            res.Attach(raw);
            return res;
        }

        static_assert(sizeof(GpuParticleConstants) == 576, "gpu particle constants");
        static_assert(offsetof(GpuParticleConstants, sim0) == 224, "gpu particle sim0");
        static_assert(offsetof(GpuParticleConstants, sim2) == 256, "gpu particle sim2");
        static_assert(offsetof(GpuParticleConstants, invViewProj) == 272, "gpu particle invViewProj");
        static_assert(offsetof(GpuParticleConstants, child1) == 496, "gpu particle child1");
        static_assert(offsetof(GpuParticleConstants, collideViewProj) == 512, "gpu particle collideViewProj");
        static_assert(sizeof(GpuParticleConstants) <= GpuParticleSystem::kCbCopyBytes, "gpu particle cb copy");
        static_assert(GpuParticleSystem::kCbCopyBytes % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT == 0, "a CBV starts on a 256-byte boundary");
        static_assert(GpuParticleSystem::kMaxSecondaryPerFrameHard == kMaxSecondaryPerFrameHard, "secondary event cap");

        constexpr uint32_t kCounterBytes = 256;
        constexpr uint32_t kViewBase     = 2;
        constexpr uint32_t kViewsPerPool = 3;

        uint32_t packRgba8(const float c[4])
        {
            // particleBirthSample: R in bits 24..31, A in bits 0..7.
            auto u8 = [](float v) -> uint32_t {
                if (!std::isfinite(v) || v < 0.0f)
                    v = 0.0f;
                if (v > 1.0f)
                    v = 1.0f;
                return static_cast<uint32_t>(v * 255.0f + 0.5f);
            };
            return (u8(c[0]) << 24) | (u8(c[1]) << 16) | (u8(c[2]) << 8) | u8(c[3]);
        }

        bool wantsSecondary(const ParticleEmitterDesc& desc)
        {
            return desc.collision == ParticleCollisionReaction::SpawnSecondary && desc.hasSecondary && desc.secondary.maxParticles > 0;
        }

        bool secondaryMismatch(bool haveResources, uint32_t childCapacity, const ParticleEmitterDesc& desc)
        {
            const bool want = wantsSecondary(desc);
            if (want != haveResources)
                return true;
            return want && childCapacity != desc.secondary.maxParticles;
        }

        ComPtr<ID3D12Resource> createDefaultBuffer(ID3D12Device* device, UINT64 bytes, D3D12_RESOURCE_STATES state, const char* what)
        {
            if (g_testHook)
                return hookedResource(bytes);
            if (!device)
                return nullptr;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width            = bytes;
            desc.Height           = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.Format           = DXGI_FORMAT_UNKNOWN;
            desc.SampleDesc       = { 1, 0 };
            desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            ComPtr<ID3D12Resource> res;
            if (FailedHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&res)), what))
                return nullptr;
            return res;
        }

        ComPtr<ID3D12Resource> createUploadBuffer(ID3D12Device* device, UINT64 bytes, const char* what)
        {
            if (g_testHook)
                return hookedResource(bytes);
            if (!device)
                return nullptr;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width            = bytes;
            desc.Height           = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.Format           = DXGI_FORMAT_UNKNOWN;
            desc.SampleDesc       = { 1, 0 };
            desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> res;
            if (FailedHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&res)), what))
                return nullptr;
            return res;
        }

        void transitionResource(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource, D3D12_RESOURCE_STATES& state, D3D12_RESOURCE_STATES after)
        {
            if (!cmd || !resource || state == after)
                return;
            recordTransition(cmd, resource, state, after);
            state = after;
        }

        void uavBarrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource)
        {
            if (!cmd || !resource)
                return;
            recordUavBarrier(cmd, resource);
        }

        bool markOnce(std::vector<EntityID>& ids, EntityID id)
        {
            for (EntityID have : ids)
            {
                if (have == id)
                    return false;
            }
            ids.push_back(id);
            return true;
        }

        bool containsId(const std::vector<EntityID>& ids, EntityID id)
        {
            for (EntityID have : ids)
            {
                if (have == id)
                    return true;
            }
            return false;
        }

        ComPtr<ID3D12Resource> createDummyTexture(ID3D12Device* device, DXGI_FORMAT format, const char* what)
        {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width            = 1;
            desc.Height           = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.Format           = format;
            desc.SampleDesc       = { 1, 0 };
            desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            ComPtr<ID3D12Resource> res;
            if (FailedHr(createCommittedResource(device, heap, D3D12_HEAP_FLAG_NONE, desc, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&res)), what))
                return nullptr;
            return res;
        }

        void createTextureSrv(ID3D12Device* device, ID3D12Resource* resource, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE dest)
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format                  = format;
            srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels     = 1;
            device->CreateShaderResourceView(resource, &srv, dest);
        }

        void createCounterUav(ID3D12Device* device, ID3D12Resource* resource, D3D12_CPU_DESCRIPTOR_HANDLE dest)
        {
            // One uint. The 256-byte allocation keeps the UAV on its own resource from the event buffer.
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format              = DXGI_FORMAT_R32_UINT;
            uav.ViewDimension       = D3D12_UAV_DIMENSION_BUFFER;
            uav.Buffer.NumElements  = 1;
            device->CreateUnorderedAccessView(resource, nullptr, &uav, dest);
        }

        D3D12_CPU_DESCRIPTOR_HANDLE cpuAt(ID3D12DescriptorHeap* heap, uint32_t index, UINT increment)
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = heap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += static_cast<SIZE_T>(index) * increment;
            return handle;
        }

        uint32_t counterDescIndex(int descSlot, uint32_t frameSlot)
        {
            return kViewBase + static_cast<uint32_t>(descSlot) * kViewsPerPool + frameSlot;
        }

        uint32_t headDescIndex(int descSlot)
        {
            return kViewBase + static_cast<uint32_t>(descSlot) * kViewsPerPool + 2u;
        }

        uint64_t particlePoolBytes(uint32_t capacity)
        {
            return static_cast<uint64_t>(capacity) * sizeof(GpuParticle) * GpuParticleSystem::kFrameCount
                + static_cast<uint64_t>(GpuParticleSystem::kCbStride) * GpuParticleSystem::kFrameCount;
        }

    } // namespace

    static_assert(GpuParticleSystem::kFrameCount == Renderer::kFrameCount, "particle slots follow the renderer frame count");
    static_assert(GpuParticleSystem::kMaxParticlesPerEmitter == kMaxGpuParticlesPerEmitter, "gpu particle cap");

    void setGpuParticleTestHook(bool (*fn)(void* user, int op, uint64_t bytes, ID3D12Resource** out), void* user)
    {
        g_testHook     = fn;
        g_testHookUser = user;
    }

    float GpuParticleSystem::clampedDt(float dt, float simulationSpeed)
    {
        if (!std::isfinite(dt) || !std::isfinite(simulationSpeed))
            return 0.0f;
        const float scaled = dt * simulationSpeed;
        if (!std::isfinite(scaled) || scaled <= 0.0f)
            return 0.0f;
        if (scaled > kMaxDt)
            return kMaxDt;
        return scaled;
    }

    uint32_t GpuParticleSystem::substepCount(float dt, float simulationSpeed)
    {
        const float scaled = clampedDt(dt, simulationSpeed);
        if (scaled <= 0.0f)
            return 0u;
        if (scaled <= kSubstepDt)
            return 1u;
        return 2u;
    }

    bool GpuParticleSystem::create(Renderer& renderer)
    {
        if (m_ready && m_pipeline.isValid() && m_viewCpuHeap)
            return true;

        ID3D12Device* device = renderer.device();
        if (!device)
        {
            DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: pipeline create failed; GPU emitters stay undrawn");
            m_ready = false;
            return false;
        }
        if (!m_pipeline.create(device, renderer.sceneColorFormat()) || !createGpuViews(device))
        {
            destroyGpuViews();
            m_pipeline.destroy();
            DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: pipeline create failed; GPU emitters stay undrawn");
            m_ready = false;
            return false;
        }
        m_renderer = &renderer;
        m_ready    = true;
        return true;
    }

    void GpuParticleSystem::destroy(Renderer& renderer)
    {
        // The heap and pipeline are destroyed here; a live frame still owns them.
        // Pool buffers are not why this waits. prepare retires those with deferRelease.
        renderer.waitForGpu();
        for (Pool& pool : m_pools)
            relinquishPoolGpu(pool, false);
        m_pools.clear();
        m_records.clear();
        m_loggedSlotCap.clear();
        m_loggedFrozen.clear();
        m_loggedFlagOff.clear();
        m_loggedCreateFailed.clear();
        m_loggedPrewarm.clear();
        m_loggedOrtho.clear();
        m_createFailed.clear();
        m_billboardMat = {};
        destroyGpuViews();
        m_pipeline.destroy();
        m_ready               = false;
        m_renderer            = nullptr;
        m_gpuParticlesEnabled = true;
        m_prepareEpoch        = 0;
        m_consumedEpoch       = 0;
        m_drawnFrame          = ~0u;
        m_loggedSprite        = false;
        m_loggedNoPass        = false;
    }

    GpuParticleSystem::Pool* GpuParticleSystem::findPool(EntityID id)
    {
        for (Pool& pool : m_pools)
        {
            if (pool.entity == id)
                return &pool;
        }
        return nullptr;
    }

    void GpuParticleSystem::releasePool(Pool& pool)
    {
        relinquishPoolGpu(pool, true);
    }

    void GpuParticleSystem::relinquishPoolGpu(Pool& pool, bool defer)
    {
        if (pool.cb && pool.mapped)
        {
            pool.cb->Unmap(0, nullptr);
            pool.mapped = nullptr;
        }

        // A submitted pool may still be referenced by the frame in flight.
        // Unsubmitted resources were never recorded, so they drop immediately.
        const bool hold = defer && pool.submitted && m_renderer != nullptr;
        auto drop = [&](ComPtr<ID3D12Resource>& resource) {
            if (hold)
                m_renderer->deferRelease(resource.Get());
            resource.Reset();
        };
        drop(pool.cb);
        for (uint32_t slot = 0; slot < kFrameCount; ++slot)
        {
            drop(pool.particles[slot]);
            drop(pool.events[slot]);
            drop(pool.counters[slot]);
            drop(pool.child[slot]);
            pool.state[slot]        = D3D12_RESOURCE_STATE_COMMON;
            pool.eventState[slot]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            pool.counterState[slot] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            pool.childState[slot]   = D3D12_RESOURCE_STATE_COMMON;
        }
        drop(pool.childHead);
        pool.childHeadState   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        pool.childHeadCleared = false;
        pool.childCapacity    = 0;
        if (pool.descSlot >= 0)
        {
            if (hold)
                retireDescSlot(pool.descSlot);
            else
                freeDescSlot(pool.descSlot);
        }
        pool.descSlot   = -1;
        pool.capacity   = 0;
        pool.submitted  = false;
        pool.hasSpawned = false;
        pool.mapped     = nullptr;
        pool.lastSlot   = -1;
    }

    bool GpuParticleSystem::hasLiveBuffers(const Pool& pool) const
    {
        return pool.capacity > 0 && pool.mapped != nullptr && pool.particles[0] != nullptr && pool.particles[1] != nullptr && pool.cb;
    }

    bool GpuParticleSystem::createGpuViews(ID3D12Device* device)
    {
        destroyGpuViews();
        if (!device)
            return false;

        // Non-shader-visible: the sim's tables and the counter clears copy these into the frame ring.
        D3D12_DESCRIPTOR_HEAP_DESC cpuDesc{};
        cpuDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        cpuDesc.NumDescriptors = kViewBase + kMaxSecondaryPools * kViewsPerPool;
        cpuDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FailedHr(device->CreateDescriptorHeap(&cpuDesc, IID_PPV_ARGS(&m_viewCpuHeap)), "CreateDescriptorHeap gpu particle cpu"))
            return false;
        m_viewInc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        m_dummyDepth  = createDummyTexture(device, DXGI_FORMAT_R32_FLOAT, "CreateCommittedResource particle dummy depth");
        m_dummyAttrib = createDummyTexture(device, DXGI_FORMAT_R8G8B8A8_UNORM, "CreateCommittedResource particle dummy attrib");
        m_dummyUav    = createDefaultBuffer(device, kCounterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "CreateCommittedResource particle dummy uav");
        if (!m_dummyDepth || !m_dummyAttrib || !m_dummyUav)
        {
            destroyGpuViews();
            return false;
        }
        m_dummyDepth->SetName(L"DE.Particle.DummyDepth");
        m_dummyAttrib->SetName(L"DE.Particle.DummyAttrib");
        m_dummyUav->SetName(L"DE.Particle.DummyUav");

        createTextureSrv(device, m_dummyDepth.Get(), DXGI_FORMAT_R32_FLOAT, viewCpu(0));
        createTextureSrv(device, m_dummyAttrib.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, viewCpu(1));
        return true;
    }

    void GpuParticleSystem::destroyGpuViews()
    {
        m_dummyDepth.Reset();
        m_dummyAttrib.Reset();
        m_dummyUav.Reset();
        m_viewCpuHeap.Reset();
        m_viewInc = 0;
        for (uint32_t i = 0; i < kMaxSecondaryPools; ++i)
            m_descUsed[i] = false;
        m_retiredDescSlots.clear();
    }

    int GpuParticleSystem::allocDescSlot()
    {
        for (uint32_t i = 0; i < kMaxSecondaryPools; ++i)
        {
            if (m_descUsed[i])
                continue;
            m_descUsed[i] = true;
            return static_cast<int>(i);
        }
        return -1;
    }

    void GpuParticleSystem::freeDescSlot(int slot)
    {
        if (slot < 0 || static_cast<uint32_t>(slot) >= kMaxSecondaryPools)
            return;
        m_descUsed[slot] = false;
    }

    void GpuParticleSystem::retireDescSlot(int slot)
    {
        if (slot < 0 || static_cast<uint32_t>(slot) >= kMaxSecondaryPools)
            return;
        if (!m_renderer)
        {
            freeDescSlot(slot);
            return;
        }
        // Same delay as Renderer::deferRelease. The in-flight clear still reads this UAV.
        RetiredDescSlot retired;
        retired.slot       = slot;
        retired.framesLeft = static_cast<int>(kFrameCount) + 1;
        m_retiredDescSlots.push_back(retired);
    }

    void GpuParticleSystem::pumpRetiredDescSlots()
    {
        for (size_t i = 0; i < m_retiredDescSlots.size();)
        {
            if (--m_retiredDescSlots[i].framesLeft <= 0)
            {
                freeDescSlot(m_retiredDescSlots[i].slot);
                m_retiredDescSlots[i] = m_retiredDescSlots.back();
                m_retiredDescSlots.pop_back();
            }
            else
                ++i;
        }
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GpuParticleSystem::viewCpu(uint32_t index) const
    {
        // Non-shader-visible. ClearUnorderedAccessViewUint rejects a shader-visible CPU handle.
        return cpuAt(m_viewCpuHeap.Get(), index, m_viewInc);
    }

    D3D12_GPU_DESCRIPTOR_HANDLE GpuParticleSystem::simTable(const GpuParticleFrame& frame, bool attrib) const
    {
        if (!frame.pass || !m_viewCpuHeap)
            return {};
        // t1 depth, t2 attrib (ParticleGpuPipeline::kSimTextures).
        const D3D12_CPU_DESCRIPTOR_HANDLE depth = frame.depth.ptr != 0 ? frame.depth : viewCpu(0);
        const D3D12_CPU_DESCRIPTOR_HANDLE gbuf  = attrib && frame.attrib.ptr != 0 ? frame.attrib : viewCpu(1);
        return rgTable(*frame.pass, { depth, gbuf });
    }

    D3D12_GPU_DESCRIPTOR_HANDLE GpuParticleSystem::clearTable(const GpuParticleFrame& frame, uint32_t index) const
    {
        // ClearUnorderedAccessViewUint needs the view in the bound (ring) heap and in a CPU-only heap.
        if (!frame.pass || !m_viewCpuHeap)
            return {};
        return rgTable(*frame.pass, { viewCpu(index) });
    }

    bool GpuParticleSystem::createBuffers(ID3D12Device* device, Pool& pool, const ParticleEmitterDesc& desc, uint32_t generation)
    {
        const uint32_t capacity = desc.maxParticles;
        if (capacity == 0 || capacity > kMaxParticlesPerEmitter)
            return false;
        if (!device && !g_testHook)
            return false;

        const bool     want     = wantsSecondary(desc);
        const uint32_t childCap = want ? desc.secondary.maxParticles : 0u;
        if (want && (childCap == 0 || childCap > kMaxSecondaryParticles || !m_viewCpuHeap))
            return false;

        int newSlot = -1;
        if (want)
        {
            newSlot = allocDescSlot();
            if (newSlot < 0)
                return false;
        }

        const UINT64 particleBytes = static_cast<UINT64>(capacity) * sizeof(GpuParticle);
        ComPtr<ID3D12Resource> particles[kFrameCount];
        ComPtr<ID3D12Resource> events[kFrameCount];
        ComPtr<ID3D12Resource> counters[kFrameCount];
        ComPtr<ID3D12Resource> child[kFrameCount];
        ComPtr<ID3D12Resource> childHead;
        for (uint32_t slot = 0; slot < kFrameCount; ++slot)
        {
            particles[slot] = createDefaultBuffer(device, particleBytes, D3D12_RESOURCE_STATE_COMMON, "CreateCommittedResource gpu particles");
            if (!particles[slot])
            {
                freeDescSlot(newSlot);
                return false;
            }
        }

        if (want)
        {
            const UINT64 eventBytes = static_cast<UINT64>(kMaxSecondaryPerFrameHard) * sizeof(GpuSpawnEvent);
            const UINT64 childBytes = static_cast<UINT64>(childCap) * sizeof(GpuParticle);
            for (uint32_t slot = 0; slot < kFrameCount; ++slot)
            {
                events[slot]   = createDefaultBuffer(device, eventBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "CreateCommittedResource gpu particle events");
                counters[slot] = createDefaultBuffer(device, kCounterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "CreateCommittedResource gpu particle counter");
                child[slot]    = createDefaultBuffer(device, childBytes, D3D12_RESOURCE_STATE_COMMON, "CreateCommittedResource gpu particle child");
                if (!events[slot] || !counters[slot] || !child[slot])
                {
                    freeDescSlot(newSlot);
                    return false;
                }
            }
            childHead = createDefaultBuffer(device, kCounterBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "CreateCommittedResource gpu particle child head");
            if (!childHead)
            {
                freeDescSlot(newSlot);
                return false;
            }

            for (uint32_t slot = 0; slot < kFrameCount; ++slot)
            {
                const uint32_t index = counterDescIndex(newSlot, slot);
                createCounterUav(device, counters[slot].Get(), viewCpu(index));
            }
            const uint32_t headIndex = headDescIndex(newSlot);
            createCounterUav(device, childHead.Get(), viewCpu(headIndex));
        }

        ComPtr<ID3D12Resource> cb = createUploadBuffer(device, static_cast<UINT64>(kCbStride) * kFrameCount, "CreateCommittedResource gpu particle cb");
        if (!cb)
        {
            freeDescSlot(newSlot);
            return false;
        }

        uint8_t* mapped = nullptr;
        if (FailedHr(cb->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Map gpu particle cb"))
        {
            freeDescSlot(newSlot);
            return false;
        }
        std::memset(mapped, 0, static_cast<size_t>(kCbStride) * kFrameCount);

        // Retire the old buffers. The in-flight frame still holds them through deferRelease.
        relinquishPoolGpu(pool, true);

        for (uint32_t slot = 0; slot < kFrameCount; ++slot)
        {
            pool.particles[slot]    = std::move(particles[slot]);
            pool.events[slot]       = std::move(events[slot]);
            pool.counters[slot]     = std::move(counters[slot]);
            pool.child[slot]        = std::move(child[slot]);
            pool.state[slot]        = D3D12_RESOURCE_STATE_COMMON;
            pool.eventState[slot]   = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            pool.counterState[slot] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            pool.childState[slot]   = D3D12_RESOURCE_STATE_COMMON;
        }
        pool.childHead            = std::move(childHead);
        pool.childHeadState       = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        pool.childHeadCleared     = false;
        pool.childCapacity        = childCap;
        pool.descSlot             = newSlot;
        pool.cb                   = std::move(cb);
        pool.mapped               = mapped;
        pool.capacity             = capacity;
        pool.generation           = generation;
        // One dead fill. The next dispatch reads this slot through the ping-pong buffers.
        pool.resetFramesRemaining = 1;
        pool.lastSlot             = -1;
        pool.submitted            = false;
        pool.hasSpawned           = false;
        if (pool.head >= capacity)
            pool.head = 0;
        return true;
    }

    void GpuParticleSystem::recordClock(Pool& pool, ParticleEmitter& emitter, float dt)
    {
        const ParticleEmitCommand command = emitter.emitCommand();
        if (pool.sawClearSerial && command.clearSerial != pool.clearSerial)
        {
            pool.clearSerial          = command.clearSerial;
            pool.resetFramesRemaining = 1;
            if (command.prewarm && markOnce(m_loggedPrewarm, pool.entity))
                DE_LOG_INFO(LogCategory::Render, "GPU particle prewarm ignored for '{}'", emitter.desc().name);
        }
        else if (!pool.sawClearSerial)
        {
            pool.clearSerial    = command.clearSerial;
            pool.sawClearSerial = true;
        }

        const ParticleEmitterDesc& desc = emitter.desc();
        const float                used = clampedDt(dt, desc.simulationSpeed);
        float                      age  = command.age;
        bool                       playing = command.playing;
        if (playing && used > 0.0f)
        {
            age += used;
            if (desc.duration > 0.0f && age >= desc.duration)
            {
                if (desc.looping)
                    age = 0.0f;
                else
                    playing = false;
            }
        }

        const uint32_t burst = emitter.takeBurst();
        const float    rate  = (playing && desc.emissionRate > 0.0f) ? desc.emissionRate : 0.0f;
        const ParticleSpawnStep step = particleAdvanceSpawn(command.emitCarry, rate, used, pool.capacity, pool.head, burst);
        pool.head       = step.head;
        pool.spawnCount = step.spawnCount;
        pool.simDt      = used;
        pool.position   = emitter.position();
        pool.rotation   = emitter.rotation();
        if (step.spawnCount > 0)
            pool.hasSpawned = true;
        emitter.noteGpuClock(step.carry, age, playing);
    }

    bool GpuParticleSystem::ensureDefaultSprite(Renderer& renderer, AssetManager& assets)
    {
        if (m_billboardMat && m_billboardMat->isValid())
            return true;
        m_billboardMat = internParticleSpriteMaterial(assets, false);
        if (!m_billboardMat || !m_billboardMat->isValid())
        {
            if (!m_loggedSprite)
            {
                m_loggedSprite = true;
                DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: default sprite failed");
            }
            return false;
        }
        renderer.gpuResources().ensureMaterial(m_billboardMat);
        return true;
    }

    void GpuParticleSystem::applyFallback(World& world, std::vector<FallbackRow>& accepted, std::vector<EntityID>& seen)
    {
        accepted.clear();
        seen.clear();
        uint32_t live = 0;

        world.each<ParticleEmitterComponent>([&](Entity e, ParticleEmitterComponent& pe) {
            ensureParticleRuntime(pe);
            if (!pe.runtime)
                return;
            const EntityID id = e.id();
            seen.push_back(id);
            ParticleEmitter&           emitter = *pe.runtime;
            const ParticleEmitterDesc& desc    = emitter.desc();
            if (desc.simMode != ParticleSimMode::Gpu)
            {
                std::erase(m_createFailed, id);
                return;
            }

            const uint32_t cap    = desc.maxParticles;
            const uint32_t slots  = cap + (wantsSecondary(desc) ? desc.secondary.maxParticles : 0u);
            const bool     slotOk = static_cast<uint64_t>(live) + static_cast<uint64_t>(slots) <= static_cast<uint64_t>(kMaxParticleSlotsTotal);
            const ParticlePoolDecision decision = particlePoolDecision(desc.simMode, cap, m_gpuParticlesEnabled, slotOk);
            const bool createFailed = containsId(m_createFailed, id);
            const bool keepCpu      = createFailed && cap <= kMaxCpuParticles;
            const bool cpuAlready   = emitter.forceCpu();
            if (!decision.recordGpuPool)
            {
                const uint64_t bytes = particlePoolBytes(cap);
                if (!slotOk && markOnce(m_loggedSlotCap, id))
                {
                    DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: slot cap {} refused '{}' ({} live slots, {} requested, {} bytes)",
                        kMaxParticleSlotsTotal, desc.name, live, cap, static_cast<unsigned long long>(bytes));
                }
                if (!decision.forceCpu)
                {
                    if (markOnce(m_loggedFrozen, id))
                    {
                        DE_LOG_WARN(LogCategory::Render, "GpuParticleSystem: GPU emitter '{}' above {} frozen ({} bytes)",
                            desc.name, kMaxCpuParticles, static_cast<unsigned long long>(bytes));
                    }
                }
                else if (!m_gpuParticlesEnabled && markOnce(m_loggedFlagOff, id))
                {
                    DE_LOG_INFO(LogCategory::Render, "GpuParticleSystem: refused pool '{}' capacity {} bytes {}",
                        desc.name, cap, static_cast<unsigned long long>(bytes));
                }
                emitter.setForceCpu(decision.forceCpu);
                return;
            }

            live += slots;
            emitter.setForceCpu(keepCpu);
            FallbackRow row{};
            row.id         = id;
            row.capacity   = cap;
            row.generation = emitter.gpuDescGeneration();
            row.cpuAlready = cpuAlready;
            accepted.push_back(row);
        });
    }

    void GpuParticleSystem::applyIntegratorFallback(World& world, bool gpuParticlesEnabled)
    {
        m_gpuParticlesEnabled = gpuParticlesEnabled;
        std::vector<FallbackRow> accepted;
        std::vector<EntityID>    seen;
        applyFallback(world, accepted, seen);
    }

    void GpuParticleSystem::prepare(World& world, float dt)
    {
        ++m_prepareEpoch;
        pumpRetiredDescSlots();
        m_records.clear();

        std::vector<FallbackRow> accepted;
        std::vector<EntityID>    seen;
        applyFallback(world, accepted, seen);
        auto dropUnseen = [&seen](std::vector<EntityID>& ids) {
            std::erase_if(ids, [&seen](EntityID id) { return !containsId(seen, id); });
        };
        dropUnseen(m_loggedSlotCap);
        dropUnseen(m_loggedFrozen);
        dropUnseen(m_loggedFlagOff);
        dropUnseen(m_loggedCreateFailed);
        dropUnseen(m_loggedPrewarm);
        dropUnseen(m_loggedOrtho);
        dropUnseen(m_createFailed);

        if (!g_testHook && (!m_ready || !m_renderer || !m_renderer->device()))
            return;

        auto isAccepted = [&accepted](EntityID id) {
            for (const FallbackRow& row : accepted)
            {
                if (row.id == id)
                    return true;
            }
            return false;
        };

        for (size_t i = 0; i < m_pools.size();)
        {
            if (!isAccepted(m_pools[i].entity))
            {
                releasePool(m_pools[i]);
                m_pools.erase(m_pools.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
        }

        auto dropPool = [this](EntityID id) {
            for (size_t i = 0; i < m_pools.size(); ++i)
            {
                if (m_pools[i].entity != id)
                    continue;
                releasePool(m_pools[i]);
                m_pools.erase(m_pools.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
        };

        ID3D12Device* device = m_renderer ? m_renderer->device() : nullptr;
        for (const FallbackRow& row : accepted)
        {
            ParticleEmitterComponent* pe = world.get<ParticleEmitterComponent>(Entity{ row.id });
            if (!pe || !pe->runtime)
                continue;
            ParticleEmitter& emitter = *pe->runtime;

            Pool*      pool    = findPool(row.id);
            const bool haveSec = pool && pool->descSlot >= 0 && pool->events[0] && pool->child[0] && pool->counters[0] && pool->childHead;
            const bool missing = !pool || pool->generation != row.generation || pool->capacity != row.capacity || !hasLiveBuffers(*pool)
                                 || secondaryMismatch(haveSec, pool ? pool->childCapacity : 0u, emitter.desc());
            if (!pool)
            {
                Pool fresh{};
                fresh.entity = row.id;
                fresh.seed   = row.id == 0 ? 1u : row.id;
                m_pools.push_back(std::move(fresh));
                pool = findPool(row.id);
            }
            if (missing)
            {
                if (!pool || !createBuffers(device, *pool, emitter.desc(), row.generation))
                {
                    // Drop the pool. A submitted pool's buffers stay alive through deferRelease.
                    if (markOnce(m_loggedCreateFailed, row.id))
                    {
                        DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: pool create failed for '{}' capacity {} bytes {}",
                            emitter.desc().name, row.capacity, static_cast<unsigned long long>(particlePoolBytes(row.capacity)));
                    }
                    if (row.capacity <= kMaxCpuParticles)
                    {
                        emitter.setForceCpu(true);
                        markOnce(m_createFailed, row.id);
                    }
                    else
                        std::erase(m_createFailed, row.id);
                    dropPool(row.id);
                    continue;
                }
                uint64_t bytes = particlePoolBytes(row.capacity);
                if (wantsSecondary(emitter.desc()))
                {
                    const uint64_t childCap = emitter.desc().secondary.maxParticles;
                    bytes += static_cast<uint64_t>(kMaxSecondaryPerFrameHard) * sizeof(GpuSpawnEvent) * kFrameCount;
                    bytes += static_cast<uint64_t>(kCounterBytes) * kFrameCount;
                    bytes += kCounterBytes;
                    bytes += childCap * sizeof(GpuParticle) * kFrameCount;
                }
                DE_LOG_INFO(LogCategory::Render, "GpuParticleSystem: pool '{}' capacity {} bytes {} reaction {}", emitter.desc().name, row.capacity, static_cast<unsigned long long>(bytes),
                            static_cast<unsigned>(emitter.desc().collision));
            }

            pool = findPool(row.id);
            if (!pool || !hasLiveBuffers(*pool))
                continue;
            std::erase(m_createFailed, row.id);
            if (pool->seed == 0)
                pool->seed = row.id == 0 ? 1u : row.id;
            // The CPU arm already integrated this frame. The next sync clears the bit before update.
            if (row.cpuAlready || emitter.forceCpu())
                continue;
            recordClock(*pool, emitter, dt);
            m_records.push_back(row.id);
        }
    }

    uint32_t GpuParticleSystem::poolCount() const
    {
        uint32_t count = 0;
        for (const Pool& pool : m_pools)
        {
            if (hasLiveBuffers(pool))
                ++count;
        }
        return count;
    }

    GpuParticleSystem::DepthCamera GpuParticleSystem::depthCamera(const Camera3D& camera, float width, float height)
    {
        DepthCamera          out;
        const Math::Matrix4f vp    = camera.GetViewProj();
        const Math::Matrix4f invVp = vp.Inverse();
        const Math::Matrix4f view  = camera.GetView();
        std::memcpy(out.viewProj, vp.m_afEntry, sizeof(out.viewProj));
        std::memcpy(out.invViewProj, invVp.m_afEntry, sizeof(out.invViewProj));
        std::memcpy(out.view, view.m_afEntry, sizeof(out.view));
        const Math::Vector3f eye  = camera.GetPosition();
        const Math::Vector3f look = camera.GetLook();
        out.position[0]           = eye.x;
        out.position[1]           = eye.y;
        out.position[2]           = eye.z;
        out.look[0]               = look.x;
        out.look[1]               = look.y;
        out.look[2]               = look.z;
        out.nearZ                 = camera.GetNearZ();
        out.width                 = width;
        out.height                = height;
        out.valid                 = true;
        return out;
    }

    bool GpuParticleSystem::onGpuPath(const ParticleEmitter& emitter, uint32_t capacity, uint32_t totalSlots) const
    {
        const uint32_t             others   = totalSlots >= capacity ? totalSlots - capacity : 0u;
        const bool                 slotOk   = static_cast<uint64_t>(others) + static_cast<uint64_t>(capacity) <= static_cast<uint64_t>(kMaxParticleSlotsTotal);
        const ParticlePoolDecision decision = particlePoolDecision(emitter.desc().simMode, emitter.desc().maxParticles, m_gpuParticlesEnabled, slotOk);
        return decision.recordGpuPool && !emitter.forceCpu();
    }

    void GpuParticleSystem::planFrame(FrameComposer& frame, Renderer& renderer, const Camera3D& camera, World& world)
    {
        m_simFrame = {};
        m_simPools.clear();
        m_asyncJobs.clear();
        m_asyncPlanned = false;
        m_asyncSimmed  = false;
        m_frameCamera  = &camera;
        // This frame's sim reads the copy the last frame made; this frame's copy sets it again.
        m_simCamera         = m_depthCamera;
        m_depthCamera.valid = false;
        if (frame.asyncCompute() && !renderer.asyncComputeReady() && !m_loggedNoQueue)
        {
            m_loggedNoQueue = true;
            DE_LOG_WARN(LogCategory::Render, "GpuParticleSystem: async compute is on but the compute queue is not ready; the GPU particle sim stays in the Particles pass (logs once)");
        }

        ParticleSimInputs in;
        in.asyncCompute = frame.graph().options().asyncCompute;
        in.ready        = m_ready && m_pipeline.isValid() && m_viewCpuHeap != nullptr;
        if (in.asyncCompute && in.ready && m_prepareEpoch != m_consumedEpoch)
        {
            // The pools the sim will step: the prepared records on the GPU path, as record() picks them.
            m_gpuParticlesEnabled = renderer.debugState().gpuParticles;
            uint32_t totalSlots   = 0;
            for (const Pool& pool : m_pools)
                totalSlots += pool.capacity + pool.childCapacity;
            for (EntityID id : m_records)
            {
                Pool* pool = findPool(id);
                if (!pool || !hasLiveBuffers(*pool))
                    continue;
                const ParticleEmitterComponent* pe = world.get<ParticleEmitterComponent>(Entity{ id });
                if (!pe || !pe->runtime || !onGpuPath(*pe->runtime, pool->capacity + pool->childCapacity, totalSlots))
                    continue;
                m_simPools.push_back(pool);
            }
            in.simulate = !m_simPools.empty();
        }
        ParticleSimPlan plan = planParticleSim(in);
        if (plan.history)
        {
            const Rg::HistoryTargets h = frame.history(RenderResource::ParticleDepthHistory, "ParticleDepth", copyTargetDesc(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
            in.historyValid            = h.valid() && h.prevValid && h.pair.prev.valid() && m_simCamera.valid;
            plan                       = planParticleSim(in);
            plan.history               = h.valid();
        }
        m_asyncPlanned          = plan.async;
        m_simFrame.plan.history = plan.history; // async once addSimPass has added the pass
    }

    void GpuParticleSystem::addSimPass(FeatureBuilder& b, Renderer& renderer, World& world, AssetManager& assets)
    {
        if (!m_asyncPlanned || m_simPools.empty())
            return;
        const uint32_t                   writeSlot = renderer.frameIndex() % kFrameCount;
        const uint32_t                   otherSlot = (writeSlot + 1u) % kFrameCount;
        std::vector<ParticlePoolBuffers> buffers;
        buffers.reserve(m_simPools.size());
        for (const Pool* pool : m_simPools)
        {
            const uint64_t      particleBytes = static_cast<uint64_t>(pool->capacity) * sizeof(GpuParticle);
            const uint64_t      childBytes    = static_cast<uint64_t>(pool->childCapacity) * sizeof(GpuParticle);
            ParticlePoolBuffers in;
            in.write = { pool->particles[writeSlot].Get(), particleBytes };
            in.read  = { pool->particles[otherSlot].Get(), particleBytes };
            if (pool->childCapacity > 0)
            {
                in.childWrite = { pool->child[writeSlot].Get(), childBytes };
                in.childRead  = { pool->child[otherSlot].Get(), childBytes };
            }
            in.events    = { pool->events[writeSlot].Get(), static_cast<uint64_t>(kMaxSecondaryPerFrameHard) * sizeof(GpuSpawnEvent) };
            in.counter   = { pool->counters[writeSlot].Get(), kCounterBytes };
            in.childHead = { pool->childHead.Get(), kCounterBytes };
            buffers.push_back(in);
        }
        if (!importParticlePools(b.graph(), buffers.data(), static_cast<uint32_t>(buffers.size()), m_simFrame.pools))
            return;
        Renderer* const     rr   = &renderer;
        World* const        wr   = &world;
        AssetManager* const ar   = &assets;
        const auto          exec = [this, rr, wr, ar](Rg::PassContext& c, const ParticleSimTargets& d)
        {
            if (m_frameCamera)
                (void)record(Record::AsyncSim, c.cmd(), *rr, *m_frameCamera, *wr, *ar, false, GpuParticleFrame{ &c, rgSrvCpu(c, d.depth), {} });
        };
        m_simFrame.plan.async = true;
        if (!addParticleSimPass(b, m_simFrame, exec))
        {
            m_simFrame.plan.async = false;
            m_simFrame.pools.clear();
        }
    }

    void GpuParticleSystem::addDepthCopyPass(FeatureBuilder& b, Renderer& renderer)
    {
        Renderer* const rr   = &renderer;
        const auto      exec = [this, rr](Rg::PassContext& c, const ParticleDepthCopyTargets& d)
        {
            ID3D12GraphicsCommandList* const cmd = c.cmd();
            ID3D12Resource* const            src = c.resource(d.depth);
            ID3D12Resource* const            dst = c.resource(d.history);
            if (!cmd || !src || !dst || !m_frameCamera)
                return;
            cmd->CopyResource(dst, src);
            // The camera that drew this depth (jittered as the G-buffer drew it), for the next frame's sim.
            m_depthCamera = depthCamera(*m_frameCamera, static_cast<float>(rr->width()), static_cast<float>(rr->height()));
        };
        addParticleDepthCopyPass(b, m_simFrame.plan, exec);
    }

    bool GpuParticleSystem::simulateAndDraw(ID3D12GraphicsCommandList* cmd, Renderer& renderer, const Camera3D& camera, World& world, AssetManager& assets, bool lateDepthWrite,
                                            const GpuParticleFrame& views)
    {
        if (!m_simFrame.plan.async)
            return record(Record::Inline, cmd, renderer, camera, world, assets, lateDepthWrite, views);
        // ParticleSim stepped this frame's emitters; this draw spends the plan.
        m_simFrame.plan.async = false;
        if (m_asyncSimmed)
        {
            m_asyncSimmed = false;
            return record(Record::AsyncDraw, cmd, renderer, camera, world, assets, lateDepthWrite, views);
        }
        // The pass declared reads of pools ParticleSim did not record: they are not stepped here.
        if (!m_loggedAsyncUnrecorded)
            DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: ParticleSim did not record this frame's sim; GPU emitters are skipped (logs once)");
        m_loggedAsyncUnrecorded = true;
        return false;
    }

    bool GpuParticleSystem::record(Record mode, ID3D12GraphicsCommandList* cmd, Renderer& renderer, const Camera3D& camera, World& world, AssetManager& assets, bool lateDepthWrite,
                                   const GpuParticleFrame& views)
    {
        // AsyncSim records on the compute list and leaves the pools' barriers to the graph (it only
        // follows their states); AsyncDraw draws the jobs it stepped.
        const bool asyncSim  = mode == Record::AsyncSim;
        const bool asyncDraw = mode == Record::AsyncDraw;
        if (!g_testHook)
        {
            if (!cmd || !m_ready || !m_pipeline.isValid())
                return false;
            DE_ASSERT(asyncSim || cmd == renderer.commandList());
        }
        // Skipped prepare still filters pools from debugState().gpuParticles.
        m_gpuParticlesEnabled = renderer.debugState().gpuParticles;

        const uint32_t frame    = renderer.frameIndex();
        const bool     prepared = !asyncDraw && m_prepareEpoch != m_consumedEpoch;
        if (prepared)
            m_consumedEpoch = m_prepareEpoch;
        else if (asyncSim)
            return false;
        else if (!asyncDraw && m_drawnFrame == frame)
            return true;

        if (!g_testHook && !asyncDraw)
            ensureDefaultSprite(renderer, assets);

        auto noteSprite = [this]() {
            if (m_loggedSprite)
                return;
            m_loggedSprite = true;
            DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: sprite missing; emitter undrawn");
        };

        auto resolve = [&](ParticleEmitterComponent& pe, ParticleEmitter& emitter, Job& job) {
            job.additive = emitter.desc().additiveBlend;
            job.base[0]  = 1.0f;
            job.base[1]  = 1.0f;
            job.base[2]  = 1.0f;
            job.base[3]  = 1.0f;
            job.emissive = 0.0f;
            job.drawable = false;
            job.tex.reset();

            const Material* bindMat = nullptr;
            if (pe.matAssetID != NULL_ASSET)
            {
                if (const Material* mat = assets.find<Material>(pe.matAssetID))
                {
                    if (mat->isValid())
                    {
                        renderer.gpuResources().retainMaterial(assets, *mat);
                        bindMat = mat;
                    }
                }
            }
            if (!bindMat && m_billboardMat && m_billboardMat->isValid())
            {
                renderer.gpuResources().ensureMaterial(m_billboardMat);
                bindMat = m_billboardMat.get();
            }
            if (!bindMat || !bindMat->albedo() || bindMat->albedo()->id == NULL_ASSET)
            {
                noteSprite();
                return;
            }

            const float* bc = bindMat->baseColor();
            job.base[0]     = bc[0];
            job.base[1]     = bc[1];
            job.base[2]     = bc[2];
            job.base[3]     = bc[3];
            job.emissive    = bindMat->emissive();
            const AssetID imageId = bindMat->albedo()->id;
            job.tex               = renderer.gpuResources().texture(imageId);
            if (!job.tex || !job.tex->valid())
            {
                noteSprite();
                job.tex.reset();
                return;
            }
            job.drawable = true;
        };

        auto fillJob = [&](ParticleEmitterComponent& pe, ParticleEmitter& emitter, Job& job) {
            if (g_testHook)
            {
                job.additive = emitter.desc().additiveBlend;
                job.drawable = true;
                return;
            }
            resolve(pe, emitter, job);
        };

        std::vector<Job> jobs;
        uint32_t totalSlots = 0;
        for (const Pool& pool : m_pools)
            totalSlots += pool.capacity + pool.childCapacity;

        auto gpuPath = [&](const ParticleEmitter& emitter, uint32_t cap) { return onGpuPath(emitter, cap, totalSlots); };

        if (asyncDraw)
        {
            jobs = std::move(m_asyncJobs);
            m_asyncJobs.clear();
        }
        else if (prepared)
        {
            const bool ortho = camera.IsOrthographic();
            for (EntityID id : m_records)
            {
                Pool* pool = findPool(id);
                if (!pool || !hasLiveBuffers(*pool))
                    continue;
                // Only the pools planFrame imported for ParticleSim.
                if (asyncSim && std::find(m_simPools.begin(), m_simPools.end(), pool) == m_simPools.end())
                    continue;
                ParticleEmitterComponent* pe = world.get<ParticleEmitterComponent>(Entity{ id });
                if (!pe || !pe->runtime)
                    continue;
                ParticleEmitter& emitter = *pe->runtime;
                if (!gpuPath(emitter, pool->capacity + pool->childCapacity))
                    continue;

                const ParticleEmitterDesc& desc = emitter.desc();
                Job job{};
                job.pool     = pool;
                job.emitter  = &emitter;
                job.simulate = true;
                const bool reacts = desc.collision != ParticleCollisionReaction::None;
                // Orthographic skip: reverse-Z reconstruct is perspective. Integrate and draw still run.
                job.collide = reacts && !ortho;
                // Last frame's depth has no attrib beside it: Bounce takes its normal from that depth.
                job.useAttrib = !asyncSim && job.collide && desc.collision == ParticleCollisionReaction::Bounce && renderer.hasSceneBuffers() && !lateDepthWrite;
                job.secondary = wantsSecondary(desc) && pool->descSlot >= 0 && pool->events[0] && pool->events[1] && pool->counters[0] && pool->counters[1] && pool->child[0] && pool->child[1] && pool->childHead;
                job.childAdditive = desc.secondary.additiveBlend;
                if (ortho && reacts && markOnce(m_loggedOrtho, id))
                    DE_LOG_INFO(LogCategory::Render, "GpuParticleSystem: orthographic camera skips collision for '{}'", desc.name);
                fillJob(*pe, emitter, job);
                jobs.push_back(std::move(job));
            }
        }
        else
        {
            for (Pool& pool : m_pools)
            {
                if (pool.lastSlot < 0 || !hasLiveBuffers(pool))
                    continue;
                ParticleEmitterComponent* pe = world.get<ParticleEmitterComponent>(Entity{ pool.entity });
                if (!pe || !pe->runtime)
                    continue;
                if (!gpuPath(*pe->runtime, pool.capacity + pool.childCapacity))
                    continue;
                Job job{};
                job.pool          = &pool;
                job.emitter       = pe->runtime.get();
                job.simulate      = false;
                job.secondary     = pool.childCapacity > 0 && pool.child[0] && pool.child[1] && pool.events[0];
                job.childAdditive = pe->runtime->desc().secondary.additiveBlend;
                fillJob(*pe, *pe->runtime, job);
                if (!job.drawable)
                    continue;
                jobs.push_back(std::move(job));
            }
        }

        if (jobs.empty())
        {
            if (asyncSim)
                m_asyncSimmed = true;
            else if (prepared || asyncDraw)
                m_drawnFrame = frame;
            return true;
        }

        bool anyAttrib = false;
        for (const Job& job : jobs)
        {
            if (job.simulate && job.useAttrib)
                anyAttrib = true;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE simTextures{};
        if (prepared && cmd)
        {
            simTextures = simTable(views, anyAttrib);
            if (simTextures.ptr == 0)
            {
                if (!m_loggedNoPass)
                    DE_LOG_ERROR(LogCategory::Render, "GpuParticleSystem: no pass ring for the sim tables; GPU emitters are skipped");
                m_loggedNoPass = true;
                return false;
            }
        }

        const uint32_t writeSlot = frame % kFrameCount;
        const uint32_t otherSlot = (writeSlot + 1u) % kFrameCount;

        // The camera of the depth the sim samples: this frame's, or on ParticleSim the one that drew
        // last frame's copy.
        const DepthCamera collision = asyncSim ? m_simCamera : depthCamera(camera, static_cast<float>(renderer.width()), static_cast<float>(renderer.height()));

        auto writeCb = [&](Pool& pool, const ParticleEmitter& emitter, const Job& job, float substepDt) {
            GpuParticleConstants constants{};
            const Math::Matrix4f  vp = camera.GetViewProj();
            std::memcpy(constants.viewProj, vp.m_afEntry, sizeof(constants.viewProj));
            std::memcpy(constants.collideViewProj, collision.viewProj, sizeof(constants.collideViewProj));
            const Math::Vector3f right = camera.GetRight();
            const Math::Vector3f up    = camera.GetUp();
            constants.cameraRight[0]   = right.x;
            constants.cameraRight[1]   = right.y;
            constants.cameraRight[2]   = right.z;
            constants.cameraUp[0]      = up.x;
            constants.cameraUp[1]      = up.y;
            constants.cameraUp[2]      = up.z;
            constants.baseColor[0]     = job.base[0];
            constants.baseColor[1]     = job.base[1];
            constants.baseColor[2]     = job.base[2];
            constants.baseColor[3]     = job.base[3];

            const ParticleEmitterDesc& desc = emitter.desc();
            constants.gravity[0]            = desc.gravity.x;
            constants.gravity[1]            = desc.gravity.y;
            constants.gravity[2]            = desc.gravity.z;
            constants.emitterPos[0]         = pool.position.x;
            constants.emitterPos[1]         = pool.position.y;
            constants.emitterPos[2]         = pool.position.z;
            constants.emitterRot[0]         = pool.rotation.x;
            constants.emitterRot[1]         = pool.rotation.y;
            constants.emitterRot[2]         = pool.rotation.z;
            constants.emitterRot[3]         = pool.rotation.w;
            constants.direction[0]          = desc.direction.x;
            constants.direction[1]          = desc.direction.y;
            constants.direction[2]          = desc.direction.z;
            constants.shapeSize[0]          = desc.shapeSize.x;
            constants.shapeSize[1]          = desc.shapeSize.y;
            constants.shapeSize[2]          = desc.shapeSize.z;
            constants.lifeSpeed[0]          = desc.lifetime.min;
            constants.lifeSpeed[1]          = desc.lifetime.max;
            constants.lifeSpeed[2]          = desc.startSpeed.min;
            constants.lifeSpeed[3]          = desc.startSpeed.max;
            constants.sizes[0] = desc.startSize.min;
            constants.sizes[1] = desc.startSize.max;
            constants.sizes[2] = desc.endSize.min;
            constants.sizes[3] = desc.endSize.max;
            uint32_t shape     = 0;
            if (desc.shape == ParticleEmitterDesc::Shape::Box)
                shape = 1;
            else if (desc.shape == ParticleEmitterDesc::Shape::Sphere)
                shape = 2;
            constants.sim0[0] = pool.capacity;
            constants.sim0[1] = pool.head;
            constants.sim0[2] = pool.seed;
            constants.sim0[3] = shape;
            constants.sim1[0] = packRgba8(desc.startColor);
            constants.sim1[1] = packRgba8(desc.endColor);
            constants.sim2[0] = job.emissive;
            constants.sim2[1] = kParticleEmissiveGain;
            constants.sim2[2] = desc.spreadDegrees * (3.14159265f / 180.0f);
            constants.sim2[3] = substepDt;

            std::memcpy(constants.invViewProj, collision.invViewProj, sizeof(constants.invViewProj));
            std::memcpy(constants.view, collision.view, sizeof(constants.view));
            constants.cameraPos[0]  = collision.position[0];
            constants.cameraPos[1]  = collision.position[1];
            constants.cameraPos[2]  = collision.position[2];
            constants.cameraLook[0] = collision.look[0];
            constants.cameraLook[1] = collision.look[1];
            constants.cameraLook[2] = collision.look[2];
            constants.collide0[0]   = collision.nearZ;
            constants.collide0[1]   = collision.width;
            constants.collide0[2]   = collision.height;
            constants.collide0[3]   = desc.collisionBias;
            constants.collide1[0]   = desc.collisionThickness;
            constants.collide1[1]   = desc.restitution;
            constants.collide1[2]   = desc.friction;
            constants.collide1[3]   = desc.restLifetime;
            uint32_t maxSecondary = 0;
            if (job.secondary)
            {
                maxSecondary = desc.maxSecondaryPerFrame;
                if (maxSecondary > kMaxSecondaryPerFrameHard)
                    maxSecondary = kMaxSecondaryPerFrameHard;
            }
            constants.collide2[0] = static_cast<uint32_t>(desc.collision);
            constants.collide2[1] = job.useAttrib ? 1u : 0u;
            constants.collide2[2] = job.collide ? 1u : 0u;
            constants.collide2[3] = maxSecondary;
            constants.child0[0]   = desc.secondary.lifetime.min;
            constants.child0[1]   = desc.secondary.lifetime.max;
            constants.child0[2]   = desc.secondary.startSize.min;
            constants.child0[3]   = desc.secondary.startSize.max;
            constants.child1[0]   = pool.childCapacity;
            uint32_t restBits      = 0;
            std::memcpy(&restBits, &desc.secondary.restLifetime, sizeof(restBits));
            constants.child1[1]   = restBits;

            // Both copies: the draw's may be patched later, the sim's never is.
            for (const uint64_t offset : { simCbOffset(writeSlot), drawCbOffset(writeSlot) })
            {
                uint8_t* dst = pool.mapped + offset;
                std::memset(dst, 0, kCbCopyBytes);
                std::memcpy(dst, &constants, sizeof(constants));
            }
        };

        // The pools' state changes: recorded here, or on ParticleSim made by the graph's barriers
        // (followed here so the graphics path starts from them).
        auto move = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES& state, D3D12_RESOURCE_STATES after) {
            if (!asyncSim)
                transitionResource(cmd, resource, state, after);
            else if (resource)
                // No transition on the compute list: the graph's declared uses and the cross-queue fence
                // order the access, buffers decay between submissions, and legacy-state transitions would
                // emit syncs a compute list cannot use (kComputeSyncs).
                state = after;
        };

        // The draw's camera fields, now that the G-buffer has set this frame's jitter. Only the draw's
        // copy: ParticleSim's dispatches may still be reading the sim's copy.
        auto writeDrawCamera = [&](Pool& pool) {
            if (!pool.mapped)
                return;
            uint8_t* const       dst   = pool.mapped + drawCbOffset(writeSlot);
            const Math::Matrix4f vp    = camera.GetViewProj();
            const Math::Vector3f right = camera.GetRight();
            const Math::Vector3f up    = camera.GetUp();
            const float          r4[4] = { right.x, right.y, right.z, 0.0f };
            const float          u4[4] = { up.x, up.y, up.z, 0.0f };
            std::memcpy(dst + offsetof(GpuParticleConstants, viewProj), vp.m_afEntry, sizeof(GpuParticleConstants::viewProj));
            std::memcpy(dst + offsetof(GpuParticleConstants, cameraRight), r4, sizeof(r4));
            std::memcpy(dst + offsetof(GpuParticleConstants, cameraUp), u4, sizeof(u4));
        };

        auto bindUavs = [&](Pool& pool) {
            ID3D12Resource* events  = (pool.events[writeSlot]) ? pool.events[writeSlot].Get() : m_dummyUav.Get();
            ID3D12Resource* counter = (pool.counters[writeSlot]) ? pool.counters[writeSlot].Get() : m_dummyUav.Get();
            ID3D12Resource* head    = pool.childHead ? pool.childHead.Get() : m_dummyUav.Get();
            cmd->SetComputeRootUnorderedAccessView(ParticleGpuPipeline::kSimEvents, events->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(ParticleGpuPipeline::kSimCounter, counter->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(ParticleGpuPipeline::kSimChildHead, head->GetGPUVirtualAddress());
        };

        auto dispatchIntegrate = [&](Pool& pool, ID3D12Resource* read, D3D12_RESOURCE_STATES& readState, ID3D12Resource* write, D3D12_RESOURCE_STATES& writeState, uint32_t capacity, bool inPlace, uint32_t spawnCount, uint32_t reset, uint32_t reaction, uint32_t useAttrib, uint32_t collide, uint32_t flags) {
            if (g_testHook)
            {
                const uint64_t tag = (reset != 0u ? kGpuParticleTestReset : 0ull) | (inPlace ? kGpuParticleTestInPlace : 0ull);
                g_testHook(g_testHookUser, kGpuParticleTestDispatch, tag, nullptr);
                return;
            }
            if (!read || !write || capacity == 0 || !m_dummyUav)
                return;
            if (!inPlace)
                move(read, readState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            move(write, writeState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            // In-place reads and writes the current slot, so it must not also bind that buffer as an SRV.
            DE_ASSERT(inPlace || read != write);
            m_pipeline.bindSimulate(cmd, inPlace);
            const D3D12_GPU_VIRTUAL_ADDRESS cbAddr = pool.cb->GetGPUVirtualAddress() + simCbOffset(writeSlot);
            cmd->SetComputeRootConstantBufferView(ParticleGpuPipeline::kSimCb, cbAddr);
            if (!inPlace)
                cmd->SetComputeRootShaderResourceView(ParticleGpuPipeline::kSimPrev, read->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(ParticleGpuPipeline::kSimCurr, write->GetGPUVirtualAddress());
            const uint32_t step[8] = { spawnCount, reset, capacity, reaction, useAttrib, collide, flags, 0u };
            cmd->SetComputeRoot32BitConstants(ParticleGpuPipeline::kSimStep, 8, step, 0);
            cmd->SetComputeRootDescriptorTable(ParticleGpuPipeline::kSimTextures, simTextures);
            bindUavs(pool);
            const UINT groups = static_cast<UINT>((capacity + kThreads - 1u) / kThreads);
            cmd->Dispatch(groups, 1, 1);
        };

        auto barrierWrites = [&](Pool& pool, bool secondary, ID3D12Resource* particles) {
            uavBarrier(cmd, particles);
            if (!secondary)
                return;
            uavBarrier(cmd, pool.events[writeSlot].Get());
            uavBarrier(cmd, pool.counters[writeSlot].Get());
        };

        if (prepared)
        {
            // ParticleSim's scope is the pass's own.
            const GpuScope simScope(asyncSim ? nullptr : cmd, "GPU Particle Sim", ProfileColor::Particles);
            for (Job& job : jobs)
            {
                if (!job.simulate || !job.pool || !job.emitter)
                    continue;
                Pool& pool = *job.pool;
                const GpuParticleBufferStep bufferStep = gpuParticleBufferStep(pool.resetFramesRemaining, pool.lastSlot, writeSlot);
                const bool                  reset      = bufferStep.reset;
                const bool                  inPlace    = bufferStep.inPlace;

                // simDt is already clamped. Speed 1 keeps substepCount from scaling it again.
                uint32_t steps = substepCount(pool.simDt, 1.0f);
                float    h     = 0.0f;
                if (steps == 0)
                    steps = 1;
                else if (steps == 2)
                    h = pool.simDt * 0.5f;
                else
                    h = pool.simDt;
                // One upload. The GPU reads this slot while later dispatches are recorded.
                writeCb(pool, *job.emitter, job, h);

                const uint32_t reaction = static_cast<uint32_t>(job.emitter->desc().collision);
                const uint32_t collide  = job.collide ? 1u : 0u;
                const uint32_t attrib   = job.useAttrib ? 1u : 0u;
                if (cmd && job.secondary)
                {
                    move(pool.events[writeSlot].Get(), pool.eventState[writeSlot], D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    move(pool.counters[writeSlot].Get(), pool.counterState[writeSlot], D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    // This slot only. The other counter, childHead, and the event buffer stay.
                    const UINT zeros[4] = { 0, 0, 0, 0 };
                    const uint32_t index = counterDescIndex(pool.descSlot, writeSlot);
                    cmd->ClearUnorderedAccessViewUint(clearTable(views, index), viewCpu(index), pool.counters[writeSlot].Get(), zeros, 0, nullptr);
                    uavBarrier(cmd, pool.counters[writeSlot].Get());
                }

                dispatchIntegrate(pool, pool.particles[inPlace ? writeSlot : otherSlot].Get(), pool.state[inPlace ? writeSlot : otherSlot], pool.particles[writeSlot].Get(), pool.state[writeSlot], pool.capacity, inPlace, pool.spawnCount, reset ? 1u : 0u, reaction, attrib, collide, 0u);
                if (steps == 2)
                {
                    if (cmd)
                        barrierWrites(pool, job.secondary, pool.particles[writeSlot].Get());
                    // Same spawn count rewrites the birth pose and skips Euler on the second substep.
                    dispatchIntegrate(pool, pool.particles[writeSlot].Get(), pool.state[writeSlot], pool.particles[writeSlot].Get(), pool.state[writeSlot], pool.capacity, true, pool.spawnCount, 0u, reaction, attrib, collide, 0u);
                }
                if (cmd)
                    barrierWrites(pool, job.secondary, pool.particles[writeSlot].Get());

                if (cmd && job.secondary)
                {
                    // Same reset as the parent so that dispatch does not read an uninitialized child slot.
                    // Stop, no birth, child rest. Runs before consume so a newborn is not aged this frame.
                    ID3D12Resource* childWrite = pool.child[writeSlot].Get();
                    ID3D12Resource* childRead  = pool.child[inPlace ? writeSlot : otherSlot].Get();
                    dispatchIntegrate(pool, childRead, pool.childState[inPlace ? writeSlot : otherSlot], childWrite, pool.childState[writeSlot], pool.childCapacity, inPlace, 0u, reset ? 1u : 0u, static_cast<uint32_t>(ParticleCollisionReaction::Stop), 0u, collide, 1u);
                    if (steps == 2)
                    {
                        barrierWrites(pool, true, childWrite);
                        dispatchIntegrate(pool, childWrite, pool.childState[writeSlot], childWrite, pool.childState[writeSlot], pool.childCapacity, true, 0u, 0u, static_cast<uint32_t>(ParticleCollisionReaction::Stop), 0u, collide, 1u);
                    }
                    barrierWrites(pool, true, childWrite);

                    move(pool.childHead.Get(), pool.childHeadState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    if (!pool.childHeadCleared)
                    {
                        // Create leaves the head undefined. A per-frame clear would rewind the ring.
                        const UINT zeros[4] = { 0, 0, 0, 0 };
                        const uint32_t index = headDescIndex(pool.descSlot);
                        cmd->ClearUnorderedAccessViewUint(clearTable(views, index), viewCpu(index), pool.childHead.Get(), zeros, 0, nullptr);
                        pool.childHeadCleared = true;
                    }
                    uavBarrier(cmd, pool.childHead.Get());

                    m_pipeline.bindConsume(cmd);
                    move(childWrite, pool.childState[writeSlot], D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    const D3D12_GPU_VIRTUAL_ADDRESS cbAddr = pool.cb->GetGPUVirtualAddress() + simCbOffset(writeSlot);
                    cmd->SetComputeRootConstantBufferView(ParticleGpuPipeline::kSimCb, cbAddr);
                    cmd->SetComputeRootUnorderedAccessView(ParticleGpuPipeline::kSimCurr, childWrite->GetGPUVirtualAddress());
                    const uint32_t step[8] = { 0u, 0u, kMaxSecondaryPerFrameHard, static_cast<uint32_t>(ParticleCollisionReaction::SpawnSecondary), 0u, collide, 1u, 0u };
                    cmd->SetComputeRoot32BitConstants(ParticleGpuPipeline::kSimStep, 8, step, 0);
                    cmd->SetComputeRootDescriptorTable(ParticleGpuPipeline::kSimTextures, simTextures);
                    bindUavs(pool);
                    const UINT consumeGroups = (kMaxSecondaryPerFrameHard + kThreads - 1u) / kThreads;
                    cmd->Dispatch(consumeGroups, 1, 1);
                    uavBarrier(cmd, childWrite);
                    move(childWrite, pool.childState[writeSlot], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                }

                if (cmd)
                    move(pool.particles[writeSlot].Get(), pool.state[writeSlot], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                if (pool.resetFramesRemaining > 0)
                    --pool.resetFramesRemaining;
                pool.lastSlot  = static_cast<int>(writeSlot);
                pool.submitted = true;
            }
        }

        if (asyncSim)
        {
            m_asyncJobs   = std::move(jobs);
            m_asyncSimmed = true;
            return true;
        }

        {
            const GpuScope drawScope(cmd, "GPU Particle Draw", ProfileColor::Particles);
            auto drawBuffer = [&](Job& job, ID3D12Resource* particles, D3D12_RESOURCE_STATES& state, uint32_t capacity, bool additive) {
                if (!particles || capacity == 0)
                    return;
                if (state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                    uavBarrier(cmd, particles);
                transitionResource(cmd, particles, state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                m_pipeline.bindDraw(cmd, additive);
                const D3D12_GPU_VIRTUAL_ADDRESS cbAddr = job.pool->cb->GetGPUVirtualAddress() + drawCbOffset(writeSlot);
                cmd->SetGraphicsRootConstantBufferView(ParticleGpuPipeline::kDrawCb, cbAddr);
                cmd->SetGraphicsRootShaderResourceView(ParticleGpuPipeline::kDrawParticles, particles->GetGPUVirtualAddress());
                job.tex->bind(cmd, ParticleGpuPipeline::kDrawSprite);
                // Root constant, not sim0.x, so a child draw cannot walk off the child buffer.
                const uint32_t args[4] = { capacity, 0u, 0u, 0u };
                cmd->SetGraphicsRoot32BitConstants(ParticleGpuPipeline::kDrawArgs, 4, args, 0);
                cmd->DrawInstanced(6, capacity, 0, 0);
            };

            for (Job& job : jobs)
            {
                if (!job.drawable || !job.pool || !job.emitter)
                    continue;
                if (!job.tex && !g_testHook)
                    continue;
                Pool& pool = *job.pool;
                if (!pool.hasSpawned)
                    continue;
                if (g_testHook)
                {
                    g_testHook(g_testHookUser, kGpuParticleTestDraw, 0, nullptr);
                    continue;
                }
                if (pool.lastSlot < 0 || !pool.particles[pool.lastSlot])
                    continue;
                const uint32_t particleSlot = static_cast<uint32_t>(pool.lastSlot);
                if (!job.simulate)
                    writeCb(pool, *job.emitter, job, 0.0f);
                else if (asyncDraw)
                    writeDrawCamera(pool);
                drawBuffer(job, pool.particles[particleSlot].Get(), pool.state[particleSlot], pool.capacity, job.additive);
                if (job.secondary && pool.child[particleSlot] && pool.childCapacity > 0)
                    drawBuffer(job, pool.child[particleSlot].Get(), pool.childState[particleSlot], pool.childCapacity, job.childAdditive);
            }
        }

        m_drawnFrame = frame;
        return true;
    }

} // namespace Dark
