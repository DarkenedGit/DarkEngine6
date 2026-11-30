#pragma once

#include "Assets/AssetHandle.h"
#include "Assets/Material.h"
#include "ECS/Entity.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Particles/ParticleGpuPipeline.h"
#include "Particles/ParticleInputs.h"

#include <cstdint>
#include <d3d12.h>
#include <memory>
#include <vector>
#include <wrl/client.h>

namespace Dark
{

    class Renderer;
    class World;
    class AssetManager;
    class Camera3D;
    class FeatureBuilder;
    class FrameComposer;
    class ParticleEmitter;
    class Texture2D;
    namespace Rg
    {
        class PassContext;
    }

    using Microsoft::WRL::ComPtr;

    // Scalar layout. HLSL ParticleGpu.hlsli uses the same fields, not float3.
    struct GpuParticle
    {
        float    position[3];
        float    life;
        float    velocity[3];
        float    maxLife;
        float    size0;
        float    size1;
        float    rotation;
        float    rest;
        uint32_t color0;
        uint32_t color1;
        uint32_t flags;
        uint32_t seed;
    };
    static_assert(sizeof(GpuParticle) == 64, "gpu particle");

    // Packed event. The counter is a separate UAV so a clear cannot wipe events.
    struct GpuSpawnEvent
    {
        float    position[3];
        float    velocity[3];
        uint32_t packedNormal;
        uint32_t seed;
    };
    static_assert(sizeof(GpuSpawnEvent) == 32, "spawn event");

    // 576 bytes. ParticleGpu.hlsli GpuParticleCb uses the same order. The draw reads viewProj; the
    // sim's depth collision reads collideViewProj, invViewProj, view, cameraPos, cameraLook and
    // collide0.xyz, the camera that drew the depth it samples (this frame's, or last frame's on the
    // async compute queue).
    struct GpuParticleConstants
    {
        float    viewProj[16];
        float    cameraRight[4];
        float    cameraUp[4];
        float    baseColor[4];
        float    gravity[4];
        float    emitterPos[4];
        float    emitterRot[4];
        float    direction[4];
        float    shapeSize[4];
        float    lifeSpeed[4];
        float    sizes[4];
        uint32_t sim0[4];
        uint32_t sim1[4];
        float    sim2[4];
        float    invViewProj[16];
        float    view[16];
        float    cameraPos[4];
        float    cameraLook[4];
        float    collide0[4]; // nearZ, width, height, bias
        float    collide1[4]; // thickness, restitution, friction, parent rest
        uint32_t collide2[4]; // reaction, useAttrib, collideEnable, maxSecondary
        float    child0[4];   // life min/max, start size min/max
        uint32_t child1[4];   // childCapacity, child rest bits, pad, pad
        float    collideViewProj[16];
    };

    // The declared Particles pass and the scene views its sim samples. The sim's descriptor tables
    // (and the counter-clear views) go on the pass's ring. A null view samples a dummy: far depth, or
    // no attrib bounce.
    struct GpuParticleFrame
    {
        const Rg::PassContext*      pass = nullptr;
        D3D12_CPU_DESCRIPTOR_HANDLE depth{};
        D3D12_CPU_DESCRIPTOR_HANDLE attrib{};
    };

    // One system, called from Sandbox and Editor. Pools stay out of the world.
    class GpuParticleSystem
    {
    public:
        static constexpr uint32_t kFrameCount             = 2;
        static constexpr uint32_t kMaxParticlesPerEmitter = 262144;
        static constexpr uint32_t kMaxParticleSlotsTotal  = 524288;
        static constexpr uint32_t kThreads                = 64;
        static constexpr uint32_t kMaxSecondaryPerFrameHard = 8192;
        static constexpr uint32_t kMaxSecondaryPools      = 64;
        static constexpr float    kMaxDt                  = 1.0f / 30.0f;
        static constexpr float    kSubstepDt              = 1.0f / 60.0f;
        // Each frame slot of a pool's upload CB holds two copies of GpuParticleConstants: the sim's
        // (bound by the compute dispatches) and the draw's (bound by the billboard draw). With the sim
        // on the async compute queue its dispatches may run while Particles records, so only the
        // draw's copy is written after writeCb.
        static constexpr uint32_t kCbCopyBytes            = 768;
        static constexpr uint32_t kCbStride               = 2 * kCbCopyBytes; // one frame slot
        static constexpr uint64_t simCbOffset(uint32_t slot)
        {
            return static_cast<uint64_t>(slot) * kCbStride;
        }
        static constexpr uint64_t drawCbOffset(uint32_t slot)
        {
            return simCbOffset(slot) + kCbCopyBytes;
        }

        GpuParticleSystem()  = default;
        ~GpuParticleSystem() = default;

        GpuParticleSystem(const GpuParticleSystem&)            = delete;
        GpuParticleSystem& operator=(const GpuParticleSystem&) = delete;
        GpuParticleSystem(GpuParticleSystem&&)                 = delete;
        GpuParticleSystem& operator=(GpuParticleSystem&&)      = delete;

        // dt * simulationSpeed, clamped to kMaxDt. Non-finite or non-positive input is 0.
        static float clampedDt(float dt, float simulationSpeed);
        // 0 if clamped dt is 0, 1 if clamped dt <= kSubstepDt, else 2.
        static uint32_t substepCount(float dt, float simulationSpeed);

        bool     create(Renderer& renderer);
        void     destroy(Renderer& renderer);
        // particlePoolDecision before the tick. prepare and simulateAndDraw use this flag.
        void     applyIntegratorFallback(World& world, bool gpuParticlesEnabled);
        void     prepare(World& world, float dt);
        uint32_t poolCount() const;
        // HDR and the read-only depth are bound by the caller. A recording cmd needs frame.pass. On a
        // frame whose sim ran in ParticleSim it only draws what that pass wrote.
        bool simulateAndDraw(ID3D12GraphicsCommandList* cmd, Renderer& renderer, const Camera3D& camera, World& world, AssetManager& assets, bool lateDepthWrite, const GpuParticleFrame& frame = {});

        // Setup, after begin() and the scene's history requests (a camera cut has invalidated the
        // graph histories by then): where this frame's sim runs (ParticleInputs.h), and the depth
        // history it needs. `camera` must outlive the frame's execute.
        void planFrame(FrameComposer& frame, Renderer& renderer, const Camera3D& camera, World& world);
        // The ParticleSim entry: imports the planned pools and adds the async sim. Without the pass
        // (an import failed) the frame's sim stays in Particles.
        void addSimPass(FeatureBuilder& b, Renderer& renderer, World& world, AssetManager& assets);
        // The Particles entry, ahead of addParticlesPasses: this frame's depth into the history.
        void addDepthCopyPass(FeatureBuilder& b, Renderer& renderer);
        // This frame's plan and pool handles, for addParticlesPasses.
        const ParticleSimFrame& simFrame() const
        {
            return m_simFrame;
        }

    private:
        struct Pool
        {
            EntityID               entity               = 0;
            uint32_t               capacity             = 0;
            uint32_t               generation           = 0;
            uint32_t               head                 = 0;
            uint32_t               spawnCount           = 0;
            uint32_t               clearSerial          = 0;
            uint32_t               resetFramesRemaining = 0;
            uint32_t               seed                 = 1;
            float                  simDt                = 0.0f;
            int                    lastSlot             = -1;
            bool                   submitted            = false;
            bool                   sawClearSerial       = false;
            bool                   hasSpawned           = false;
            Math::Vector3f         position{};
            Math::Quaternion       rotation = Math::Quaternion::IDENTITY;
            ComPtr<ID3D12Resource> particles[kFrameCount];
            ComPtr<ID3D12Resource> events[kFrameCount];
            ComPtr<ID3D12Resource> counters[kFrameCount];
            ComPtr<ID3D12Resource> child[kFrameCount];
            ComPtr<ID3D12Resource> childHead;
            ComPtr<ID3D12Resource> cb;
            uint8_t*               mapped = nullptr;
            uint32_t               childCapacity = 0;
            int                    descSlot      = -1;
            bool                   childHeadCleared = false;
            D3D12_RESOURCE_STATES  state[kFrameCount] = { D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON };
            D3D12_RESOURCE_STATES  eventState[kFrameCount] = { D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
            D3D12_RESOURCE_STATES  counterState[kFrameCount] = { D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
            D3D12_RESOURCE_STATES  childState[kFrameCount] = { D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON };
            D3D12_RESOURCE_STATES  childHeadState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        };

        // The camera a depth image was drawn with, as the sim's collision reads it.
        struct DepthCamera
        {
            float viewProj[16]    = {};
            float invViewProj[16] = {};
            float view[16]        = {};
            float position[3]     = {};
            float look[3]         = {};
            float nearZ           = 0.0f;
            float width           = 0.0f;
            float height          = 0.0f;
            bool  valid           = false;
        };

        // One emitter in one record.
        struct Job
        {
            Pool*                      pool          = nullptr;
            ParticleEmitter*           emitter       = nullptr;
            bool                       simulate      = false;
            bool                       drawable      = false;
            bool                       additive      = true;
            bool                       useAttrib     = false;
            bool                       collide       = false;
            bool                       secondary     = false;
            bool                       childAdditive = false;
            float                      base[4]       = { 1.0f, 1.0f, 1.0f, 1.0f };
            float                      emissive      = 0.0f;
            std::shared_ptr<Texture2D> tex;
        };

        // Where one record of the emitters runs: both steps in the Particles pass, the sim alone in
        // ParticleSim (the graph moves the pools), or the draw alone after it.
        enum class Record : uint8_t
        {
            Inline,
            AsyncSim,
            AsyncDraw,
        };

        struct FallbackRow
        {
            EntityID id         = 0;
            uint32_t capacity   = 0;
            uint32_t generation = 0;
            bool     cpuAlready = false;
        };

        // Descriptor slots stay reserved until the in-flight UAV clear has finished.
        // framesLeft matches Renderer::deferRelease (kFrameCount + 1 prepares).
        struct RetiredDescSlot
        {
            int slot       = -1;
            int framesLeft = 0;
        };

        Pool* findPool(EntityID id);
        void  applyFallback(World& world, std::vector<FallbackRow>& accepted, std::vector<EntityID>& seen);
        bool  createBuffers(ID3D12Device* device, Pool& pool, const struct ParticleEmitterDesc& desc, uint32_t generation);
        bool  hasLiveBuffers(const Pool& pool) const;
        bool  createGpuViews(ID3D12Device* device);
        void  destroyGpuViews();
        int   allocDescSlot();
        void  freeDescSlot(int slot);
        void  retireDescSlot(int slot);
        void  pumpRetiredDescSlots();
        D3D12_CPU_DESCRIPTOR_HANDLE viewCpu(uint32_t index) const;
        D3D12_GPU_DESCRIPTOR_HANDLE simTable(const GpuParticleFrame& frame, bool attrib) const;
        D3D12_GPU_DESCRIPTOR_HANDLE clearTable(const GpuParticleFrame& frame, uint32_t index) const;
        void        releasePool(Pool& pool);
        void        relinquishPoolGpu(Pool& pool, bool defer);
        void        recordClock(Pool& pool, class ParticleEmitter& emitter, float dt);
        bool        ensureDefaultSprite(Renderer& renderer, AssetManager& assets);
        bool        onGpuPath(const ParticleEmitter& emitter, uint32_t capacity, uint32_t totalSlots) const;
        bool        record(Record mode, ID3D12GraphicsCommandList* cmd, Renderer& renderer, const Camera3D& camera, World& world, AssetManager& assets, bool lateDepthWrite,
                           const GpuParticleFrame& views);
        static DepthCamera depthCamera(const Camera3D& camera, float width, float height);

        bool                     m_ready               = false;
        Renderer*                m_renderer            = nullptr;
        uint32_t                 m_prepareEpoch        = 0;
        uint32_t                 m_consumedEpoch       = 0;
        uint32_t                 m_drawnFrame          = ~0u;
        bool                     m_loggedSprite        = false;
        bool                     m_gpuParticlesEnabled = true;
        ParticleGpuPipeline      m_pipeline;
        std::vector<Pool>        m_pools;
        std::vector<EntityID>    m_records;
        std::vector<EntityID>    m_loggedSlotCap;
        std::vector<EntityID>    m_loggedFrozen;
        std::vector<EntityID>    m_loggedFlagOff;
        std::vector<EntityID>    m_loggedCreateFailed;
        std::vector<EntityID>    m_loggedPrewarm;
        std::vector<EntityID>    m_loggedOrtho;
        std::vector<EntityID>    m_createFailed;
        AssetRef<Material>           m_billboardMat;
        ComPtr<ID3D12DescriptorHeap> m_viewCpuHeap;
        ComPtr<ID3D12Resource>       m_dummyDepth;
        ComPtr<ID3D12Resource>       m_dummyAttrib;
        ComPtr<ID3D12Resource>       m_dummyUav;
        UINT                         m_viewInc = 0;
        bool                         m_loggedNoPass                 = false;
        bool                         m_descUsed[kMaxSecondaryPools] = {};
        std::vector<RetiredDescSlot> m_retiredDescSlots;
        // The async path (planFrame .. simulateAndDraw of one frame).
        ParticleSimFrame             m_simFrame;
        std::vector<Pool*>           m_simPools;                    // the planned pools, in import order
        const Camera3D*              m_frameCamera           = nullptr;
        DepthCamera                  m_depthCamera;                 // the last depth copy's camera
        DepthCamera                  m_simCamera;                   // last frame's copy, which this frame's sim reads
        bool                         m_asyncPlanned          = false; // planFrame found a valid history to simulate against
        bool                         m_asyncSimmed           = false; // ParticleSim recorded this frame's sim
        bool                         m_loggedNoQueue         = false;
        bool                         m_loggedAsyncUnrecorded = false;
        std::vector<Job>             m_asyncJobs; // what ParticleSim stepped, for the draw
    };

    // One dead-slot dispatch fills the write buffer. Later dispatches read the slot
    // that dispatch wrote: the other buffer when the frame flipped, this buffer when
    // a skipped frame left the latest copy here. A second reset drops those births.
    struct GpuParticleBufferStep
    {
        bool reset   = false;
        bool inPlace = true;
    };

    inline GpuParticleBufferStep gpuParticleBufferStep(uint32_t resetFramesRemaining, int lastSlot, uint32_t writeSlot)
    {
        const uint32_t slot      = writeSlot % GpuParticleSystem::kFrameCount;
        const uint32_t otherSlot = (slot + 1u) % GpuParticleSystem::kFrameCount;
        GpuParticleBufferStep step{};
        step.reset   = resetFramesRemaining > 0 || lastSlot < 0;
        step.inPlace = true;
        if (!step.reset && lastSlot == static_cast<int>(otherSlot))
            step.inPlace = false;
        return step;
    }

    // Null uses CreateCommittedResource. Op 0 is one committed buffer (false fails the create).
    // Op 1 is Dispatch. bytes bit 0 is reset, bit 1 is in-place. Op 2 is DrawInstanced.
    inline constexpr int      kGpuParticleTestCommit   = 0;
    inline constexpr int      kGpuParticleTestDispatch = 1;
    inline constexpr int      kGpuParticleTestDraw     = 2;
    inline constexpr uint64_t kGpuParticleTestReset    = 1;
    inline constexpr uint64_t kGpuParticleTestInPlace  = 2;
    void setGpuParticleTestHook(bool (*fn)(void* user, int op, uint64_t bytes, ID3D12Resource** out), void* user);

} // namespace Dark
