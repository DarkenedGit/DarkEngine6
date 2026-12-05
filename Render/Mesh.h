#pragma once

#include "Assets/MeshData.h"

#include <cstdint>
#include <d3d12.h>
#include <vector>
#include <wrl/client.h>

namespace Dark
{
    class Renderer;

    using Microsoft::WRL::ComPtr;

    // Interleaved vertex matching the BasicMesh shader input layout.
    struct MeshVertex
    {
        Math::Vector3f point;   // 0
        Math::Vector3f normal;  // 12
        Math::Vector2f uv;      // 24
        Math::Vector4f tangent; // 32 xyz + w bitangent sign
    };
    static_assert(sizeof(MeshVertex) == 48, "static VB stride");

    struct SkinnedMeshVertex
    {
        Math::Vector3f point;         // 0
        Math::Vector3f normal;        // 12
        Math::Vector2f uv;            // 24
        Math::Vector4f tangent;       // 32
        uint32_t       joints;        // 48
        uint32_t       packedWeights; // 52
        uint32_t       pad[2];        // 56; 8 bytes → 64
    };
    static_assert(sizeof(SkinnedMeshVertex) == 64, "skinned VB stride");

    uint32_t packBlendWeightsUnorm8(float w0, float w1, float w2, float w3);

    // GPU mesh built from MeshData (default-heap VB/IB).
    class Mesh
    {
    public:
        Mesh() = default;

        // Uploads mesh data to the GPU. The copy is queued (COPY queue when
        // available); the CPU does not wait. Returns an invalid mesh on failure.
        [[nodiscard]] static Mesh Create(Renderer& renderer, const MeshData& data);

        // Non-throwing upload. On failure `out` is left empty and false is returned.
        static bool tryCreate(Renderer& renderer, const MeshData& data, Mesh& out);
        static bool tryCreateSkinned(Renderer& renderer, const MeshData& data, Mesh& out);

        // pointList: POINTLIST + DrawInstanced(vertexCount). Shadow capture
        // must keep the default (indexed triangle list).
        void draw(ID3D12GraphicsCommandList* cmd, bool pointList = false) const;
        void drawInstanced(ID3D12GraphicsCommandList* cmd, uint32_t instanceCount, uint32_t startInstance = 0) const;
        void drawIndirect(ID3D12GraphicsCommandList* cmd, ID3D12CommandSignature* signature, ID3D12Resource* args, UINT64 argOffset) const;

        uint32_t indexCount() const
        {
            return m_indexCount;
        }
        uint32_t vertexCount() const
        {
            return m_vertexCount;
        }
        bool valid() const
        {
            return m_vb != nullptr && m_indexCount > 0;
        }

        // 0 until tryCreate or tryCreateSkinned uploads. Process-local, not a pointer.
        uint32_t sortKey() const
        {
            return m_sortKey;
        }

        // Same id counter as a successful upload, without creating GPU buffers.
        static Mesh takeSortIdentity();

        // Hands default-heap buffers to the renderer. tryCreate returns before the
        // copy queue finishes, so dropping a Mesh immediately deletes them early.
        void deferRelease(Renderer& renderer);

    private:
        static bool uploadBuffers(Renderer& renderer, const void* verts, uint64_t vbBytes, uint32_t stride, const uint32_t* indices, uint32_t indexCount, Mesh& out);
        static uint32_t allocateSortKey();

        ComPtr<ID3D12Resource>   m_vb;
        ComPtr<ID3D12Resource>   m_ib;
        D3D12_VERTEX_BUFFER_VIEW m_vbv{};
        D3D12_INDEX_BUFFER_VIEW  m_ibv{};
        uint32_t                 m_indexCount  = 0;
        uint32_t                 m_vertexCount = 0;
        uint32_t                 m_sortKey     = 0;
    };

    // Meshes swapped out while a draw that references them may still be recorded or in flight.
    // tick hands them to Renderer::deferRelease, which frees on the graphics fence.
    class GpuMeshRetire
    {
    public:
        void push(Mesh&& mesh);
        void takeFrom(GpuMeshRetire& other);
        // Every parked mesh goes to renderer->deferRelease. A null renderer (no GPU) frees them now.
        void tick(Renderer* renderer);
        size_t size() const { return m_items.size(); }
        // Frees now: only when no GPU work can reference the meshes.
        void clear() { m_items.clear(); }

    private:
        std::vector<Mesh> m_items;
    };
} // namespace Dark
