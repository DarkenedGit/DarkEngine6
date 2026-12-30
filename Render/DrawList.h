#pragma once

#include "Render/RenderItem.h"
#include "Render/Frustum3f.h"
#include "Render/CullResourceSet.h"
#include "Render/InstanceCull.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

namespace Dark
{

class DescriptorRingHeap;
class GpuAllocator;
class GpuModel;
class GpuResourceCache;

void encodeCullAabb(const Math::AABox3f& box, bool castShadow, MeshCullAabb& out);
bool cullAabbVisible(const MeshCullAabb& aabb, const Math::Plane4f planes[6]);

enum class RenderPassKind : uint8_t
{
    GBuffer = 0,
    Depth,
};

struct ViewId
{
    uint8_t index = 0;
};

class DrawList
{
public:
    DrawList();
    ~DrawList();
    DrawList(const DrawList&) = delete;
    DrawList& operator=(const DrawList&) = delete;

    bool beginFrame(uint32_t frameIndex);

    // Upload heaps and the instanced PSOs. Failure leaves record calls as no-ops.
    bool create(ID3D12Device* device);
    bool gpuReady() const;
    void setIndirect(bool enabled);
    void setWriteSurfaceTag(bool on);
    bool indirectReady() const;
    void setGpuCull(bool enabled);
    bool gpuCullActive() const { return m_gpuCull; }
    bool cullReady() const;
    // False until create() allocated a depth args buffer distinct from the camera set.
    bool depthResourceSetReady() const;
    void ensureCompiled() const { compile(); }
    void armResourceSet(uint32_t firstView, uint32_t endView, CullResourceSet set);
    // pass null dispatches every built GPU view. A pass dispatches only that kind
    // and leaves other views' flags alone. profile false skips GpuScope (shadow list).
    // firstView/endView limit which view indices this list transitions.
    bool dispatchCull(ID3D12GraphicsCommandList* cmd, const RenderPassKind* pass = nullptr, bool profile = true, CullResourceSet set = CullResourceSet::Camera, uint32_t firstView = 0, uint32_t endView = kMaxStaticViews);
    // Production sets the renderer ring each frame. Null keeps InstanceCull's private heap.
    void setFrameRing(DescriptorRingHeap* ring) { m_frameRing = ring; }

    // Planes and pass kind for views built while the GPU cull is on.
    // batchCount and itemCount stay 0. The caller fills those for its own list.
    uint32_t exportGpuViews(CullViewDesc* out, uint32_t capacity) const;
    ID3D12Resource* argumentResource(uint32_t frameSlot) const;
    ID3D12Resource* cullIndexResource(uint32_t frameSlot) const;

    // The shadow-view cull as a declared graph pass (the async compute queue): the GPU depth views
    // into the depth set. The caller imports depthCullBuffers() and declares them (counters, indices
    // and arguments Uav for the cull; arguments IndirectArgs and indices read by the shadow passes),
    // and plans no such pass on a frame the shadow worker, which writes the same set, records. The
    // dispatch changes no resource state and records the states the shadow passes leave for the
    // legacy dispatch. It marks its views culled into the depth set, so recordDepth reads them from
    // there.
    bool             asyncShadowCullReady() const;
    uint32_t         shadowCullViews(CullViewDesc* out, uint32_t capacity) const;
    CullDepthBuffers depthCullBuffers() const;
    bool             dispatchShadowCullDeclared(ID3D12GraphicsCommandList* cmd);

    // One primitive or editor prop. False when the cap is hit or the kind is not static.
    bool     submit(const RenderItem& item);
    uint32_t mark() const;
    void     rollback(uint32_t mark);

    // Every static opaque part, or none. Bakes localToRoot * entityWorld.
    // prevEntityWorld null means camera-only motion (the same entity matrix).
    // assetBounds is Model::bounds() in asset space. An invalid box is stored empty.
    bool submitStaticModel(GpuResourceCache& gpu, const GpuModel& model, const Math::Matrix4f& entityWorld, StaticPopulation population, bool castShadow, const Math::AABox3f& assetBounds, const Math::Matrix4f* prevEntityWorld = nullptr);

    // Culls with cullFrustum. Stores the draw matrices unchanged for the batch CB.
    void buildView(const Frustum3f& cullFrustum, const float drawViewProj[16], const float drawPrevViewProj[16], RenderPassKind pass, ViewId view);

    void recordOpaque(ID3D12GraphicsCommandList* cmd, GpuResourceCache& gpu, ViewId view, StaticPopulation population) const;
    void recordDepth(ID3D12GraphicsCommandList* cmd, ViewId view, const float lightViewProj[16]) const;

    uint32_t staticCount() const;
    uint32_t batchCount(ViewId view) const;
    uint32_t frameIndex() const { return m_frameIndex; }

    uint32_t            gbufferBatchCount() const;
    uint32_t            depthBatchCount() const;
    const GBufferBatch& gbufferBatch(uint32_t index) const;
    const DepthBatch&   depthBatch(uint32_t index) const;
    const RenderItem&   itemAt(uint32_t sortedIndex) const;

    uint32_t               visibleCount(ViewId view, uint32_t batchIndex) const;
    const DrawIndexedArgs& drawArg(ViewId view, uint32_t batchIndex) const;
    uint32_t               indexAt(ViewId view, uint32_t element) const;
    const float*           drawViewProj(ViewId view) const;
    const float*           drawPrevViewProj(ViewId view) const;

    // Current frame slot. Null until create() succeeds.
    const MeshInstanceGpu* uploadedInstances() const;
    const uint32_t*        uploadedIndices(ViewId view) const;

private:
    struct GpuUploads;
    struct ViewSlot
    {
        bool           built = false;
        bool           gpu   = false;
        RenderPassKind pass  = RenderPassKind::GBuffer;
        float          drawViewProj[16]{};
        float          drawPrevViewProj[16]{};
        float          planes[6][4]{};
        std::vector<uint32_t> indices;
        std::vector<uint32_t> visible;
        std::vector<DrawIndexedArgs> indirect;
    };

    void compile() const;
    void invalidateViews();
    bool acceptItem(const RenderItem& item);
    void uploadInstances() const;
    void uploadCullData() const;
    void uploadIndices(ViewId view) const;
    bool setupIndirect(ID3D12Device* device, GpuAllocator& allocator, GpuUploads& gpu);
    void setupCull(ID3D12Device* device, GpuAllocator& allocator, GpuUploads& gpu);
    bool copyViewArgs(ID3D12GraphicsCommandList* cmd, ViewId view) const;
    uint32_t gatherCullViews(const RenderPassKind* pass, uint32_t firstView, uint32_t endView, CullViewDesc* views) const;

    uint32_t m_frameIndex = 0;
    bool     m_indirect   = true;
    bool     m_gpuCull    = false;
    std::array<bool, kMaxStaticViews> m_cullDispatched{};
    std::array<CullResourceSet, kMaxStaticViews> m_resourceSet{};
    mutable std::array<bool, kMaxStaticViews> m_argsCopied{};
    std::unique_ptr<GpuUploads> m_gpu;
    std::unique_ptr<InstanceCull> m_cull;
    DescriptorRingHeap*           m_frameRing = nullptr;
    mutable bool m_compiled = false;
    mutable std::vector<RenderItem> m_items;
    mutable std::vector<uint32_t> m_itemGBuffer;
    mutable std::vector<uint32_t> m_itemDepth;
    mutable std::vector<GBufferBatch> m_gbuffer;
    mutable std::vector<DepthBatch> m_depth;
    std::array<ViewSlot, kMaxStaticViews> m_views{};
};

} // namespace Dark
