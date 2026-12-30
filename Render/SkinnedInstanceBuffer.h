#pragma once

#include "Render/CullResourceSet.h"
#include "Render/RenderItem.h"
#include "Render/SkinningUploadRing.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

struct ID3D12CommandSignature;
struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

namespace Dark
{

class DescriptorRingHeap;
class GpuResourceCache;
class Mesh;
class Renderer;
class SkinnedInstanceCull;
struct CullViewDesc;

// One skinned part. world and prevWorld are already part.localToRoot times the entity matrix.
// A failed submit appends nothing. Hosts submit opaque parts or roll the character back.
struct SkinnedPartSubmit
{
    const Mesh*      mesh       = nullptr;
    AssetID          material   = NULL_ASSET;
    Math::Matrix4f   world      = Math::Matrix4f::IDENTITY;
    Math::Matrix4f   prevWorld  = Math::Matrix4f::IDENTITY;
    float            color[4]{};
    StaticPopulation population = StaticPopulation::OpaqueModels;
    bool             alphaMask  = false;
    bool             castShadow = true;
    const AnimPose*  pose       = nullptr;
    // Empty stays always-visible. A valid box is culled in world space.
    Math::AABox3f    worldAabb  = Math::AABox3f::Empty();
};

// Palette upload and skinned instance upload. Two frame slots.
// One pose is a BonePaletteCB. The shader reads it as 2048-byte structured elements of 32 bones
// (SM 5.0 limit): kMaxBones / 32 current chunks, then the same number of previous chunks.
// G-buffer root is 47 DWORDs. Depth root is 26. The immediate skinned signature is not extended.
// A failed cull leaves DrawIndexedInstanced. The cull owns its arguments, indices, and counters.
// DrawIndexedInstanced and ExecuteIndirect keep StartInstanceLocation at 0.
class SkinnedInstanceBuffer
{
public:
    static constexpr uint32_t kFrameSlots = 2;
    // depthBatch on a part that does not cast. The compact rejects it on a shadow view.
    static constexpr uint32_t kNoDepthBatch = 0xFFFFFFFFu;

    static constexpr UINT kGbConstants = 0;
    static constexpr UINT kGbMaterial  = 1;
    static constexpr UINT kGbInstances = 2;
    static constexpr UINT kGbIndices   = 3;
    static constexpr UINT kGbPalettes  = 4;

    static constexpr UINT kDepthConstants = 0;
    static constexpr UINT kDepthInstances = 1;
    static constexpr UINT kDepthIndices   = 2;
    static constexpr UINT kDepthPalettes  = 3;

    // The palette capacity starts at content/render/skinning.json initialInstancePalettesPerFrame,
    // also for a buffer that is never created on a device.
    SkinnedInstanceBuffer();
    ~SkinnedInstanceBuffer();
    SkinnedInstanceBuffer(const SkinnedInstanceBuffer&)            = delete;
    SkinnedInstanceBuffer& operator=(const SkinnedInstanceBuffer&) = delete;

    // `retireTo` takes the old palette upload when it grows; null releases it at once, so it is
    // only for buffers no GPU work references (tests).
    bool create(ID3D12Device* device, Renderer* retireTo = nullptr);
    bool isValid() const;
    void setWriteSurfaceTag(bool on);
    bool cullReady() const;
    bool depthResourceSetReady() const;
    void ensureCompiled() const { compile(); }

    // Frame boundary. Grows the palette upload first when the last frame asked for more distinct
    // poses than it holds. The old upload goes to `retireTo` and is released once the graphics fence
    // passes this frame's signal, after the in-flight frames that use it.
    void     beginFrame(uint32_t frameIndex);
    uint32_t mark() const;
    void     rollback(uint32_t mark);
    bool     submit(const SkinnedPartSubmit& part);

    uint32_t partCount() const { return static_cast<uint32_t>(m_parts.size()); }
    uint32_t paletteCount() const;
    // Distinct poses per frame the palette upload holds now.
    uint32_t paletteCapacity() const { return m_paletteCapacity; }
    // Parts per frame the instance and index uploads and the cull hold now.
    uint32_t partCapacity() const { return m_partCapacity; }
    uint32_t gbufferBatchCount() const;
    uint32_t depthBatchCount() const;
    const GBufferBatch& gbufferBatch(uint32_t index) const;
    const DepthBatch&   depthBatch(uint32_t index) const;
    const SkinnedInstanceGpu* instances() const;
    const uint32_t*           gbufferIndices() const;
    const uint32_t*           depthIndices() const;

    // Mapped upload for one frame slot. Null until create() succeeds.
    const BonePaletteCB*     uploadedPalettes(uint32_t frameSlot) const;
    const SkinnedInstanceGpu* uploadedInstances(uint32_t frameSlot) const;
    const MeshCullAabb*       cullAabbs() const;
    uint32_t                  cullAabbCount() const;

    // views are the static cull's planes and pass kind. Batch counts come from this list.
    // Records every skinned view while the skinned argument buffer stays unordered, then one transition.
    // Zeros m_culledMask and uploads the frame slot. Do not call twice in one frame.
    bool dispatchCull(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount);
    // Production sets the renderer ring each frame. Null keeps SkinnedInstanceCull's private heap.
    void setFrameRing(DescriptorRingHeap* ring) { m_frameRing = ring; }
    // One upload of the frame slot. Does not dispatch and does not change m_culledMask.
    bool uploadCullFrame();
    // Dispatches these views and ORs the mask for set. Does not upload and does not zero the mask.
    bool dispatchPreparedCull(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount, CullResourceSet set = CullResourceSet::Camera);
    ID3D12Resource* cullArgumentResource(uint32_t frameSlot) const;
    ID3D12Resource* cullIndexResource(uint32_t frameSlot) const;

    // uploadCullFrame at most once per frame (beginFrame resets it); the result of that upload.
    bool uploadCullFrameOnce();

    // The split cull: the camera views on the main list, the depth views as a declared graph pass
    // into the depth set (DrawList's shadow-view cull; the caller imports depthCullBuffers()).
    // `views` is the static list's exported GPU views; each call takes its own kind of view. The
    // dispatches upload once per frame; none zeros a mask (beginFrame does). As with the static list,
    // the declared cull is not planned on a frame the shadow worker records.
    bool             asyncShadowCullReady() const;
    uint32_t         shadowCullViewCount(const CullViewDesc* views, uint32_t viewCount) const;
    CullDepthBuffers depthCullBuffers() const;
    bool             dispatchShadowCullDeclared(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount);
    bool             dispatchCameraCull(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount);
    // The depth views into the camera set on `cmd`, with the legacy states (the split cull's fallback).
    bool             dispatchShadowCullLegacy(ID3D12GraphicsCommandList* cmd, const CullViewDesc* views, uint32_t viewCount);

    void recordGBuffer(ID3D12GraphicsCommandList* cmd, GpuResourceCache& gpu, StaticPopulation population, const float viewProj[16], const float prevViewProj[16]) const;
    void recordDepth(ID3D12GraphicsCommandList* cmd, uint32_t viewIndex, const float lightViewProj[16]) const;

private:
    struct Part
    {
        const Mesh*      mesh       = nullptr;
        AssetID          material   = NULL_ASSET;
        Math::Matrix4f   world      = Math::Matrix4f::IDENTITY;
        Math::Matrix4f   prevWorld  = Math::Matrix4f::IDENTITY;
        float            color[4]{};
        StaticPopulation population = StaticPopulation::OpaqueModels;
        bool             alphaMask  = false;
        bool             castShadow = true;
        const AnimPose*  pose       = nullptr;
        Math::AABox3f    worldAabb  = Math::AABox3f::Empty();
    };

    struct Gpu;

    void compile() const;
    void destroy();
    void rebuildPoseKeys();
    void growPalettesIfNeeded();
    void growPartsIfNeeded();
    bool indirectFor(uint32_t viewIndex, uint64_t& indexVa, ID3D12Resource*& args, ID3D12CommandSignature*& signature) const;
    enum class ViewKind : uint8_t
    {
        All,
        Camera,
        Depth,
    };
    // This list's batch counts for `views` of `kind`; one per view index. Returns the count.
    uint32_t prepareCullViews(const CullViewDesc* views, uint32_t viewCount, ViewKind kind, CullViewDesc* out, uint32_t& mask) const;

    uint32_t                         m_frameIndex = 0;
    uint32_t                         m_culledMask = 0;
    // Separate word so the shadow worker can OR depth views while main ORs the camera set.
    std::atomic<uint32_t>            m_depthCulledMask{0};
    bool                             m_cullUploaded = false;
    bool                             m_cullUploadOk = false;
    std::vector<Part>                m_parts;
    std::vector<const AnimPose*>     m_poseKeys;
    // Distinct poses this frame that submit refused, because the palette upload was full or because
    // the part cap refused the part before the palette check, and that no later submit stored.
    std::vector<const AnimPose*>     m_refusedPoses;
    ID3D12Device*                    m_device   = nullptr;
    Renderer*                        m_retireTo = nullptr;
    uint32_t                         m_paletteCapacity = 0;
    uint32_t                         m_paletteLimit    = 0; // configured maxInstancePalettesPerFrame; 0 = none
    bool                             m_warnedPaletteLimit = false; // once per session
    uint32_t                         m_partCapacity = 0;
    uint32_t                         m_partLimit    = 0; // configured maxSkinnedPartsPerFrame; 0 = none
    bool                             m_warnedPartLimit = false; // once per session
    // Parts this frame that submit refused because the part capacity was full, and that no later
    // submit in the frame stored again (a rollback can free a slot).
    std::vector<SkinnedPartSubmit>   m_refusedParts;
    // Parts this frame that were stored and later dropped by a rollback.
    std::vector<SkinnedPartSubmit>   m_rolledBackParts;
    mutable bool                     m_compiled = false;
    mutable std::vector<SkinnedInstanceGpu> m_instances;
    mutable std::vector<BonePaletteCB>      m_palettes;
    mutable std::vector<uint32_t>           m_gbufferIndices;
    mutable std::vector<uint32_t>           m_depthIndices;
    mutable std::vector<GBufferBatch>       m_gbuffer;
    mutable std::vector<DepthBatch>         m_depth;
    mutable std::vector<MeshCullAabb>       m_cullAabbs;
    std::unique_ptr<Gpu>             m_gpu;
    std::unique_ptr<SkinnedInstanceCull> m_cull;
    DescriptorRingHeap*                  m_frameRing = nullptr;
};

} // namespace Dark
