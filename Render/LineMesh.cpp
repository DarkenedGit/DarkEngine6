#include "LineMesh.h"
#include "Render/GpuAllocator.h"
#include "Render/Renderer.h"
#include "Core/HrCheck.h"
#include "Core/Log.h"

#include <utility>
#include <vector>

namespace Dark
{

        LineMesh LineMesh::Create(Renderer& renderer, const LineMeshData& data)
        {
            LineMesh mesh;
            if (data.positions.empty() || data.indices.empty())
            {
                DE_LOG_ERROR("LineMesh::Create: empty data");
                return mesh;
            }

            const uint64_t vbBytes = data.positions.size() * sizeof(Math::Vector3f);
            const uint64_t ibBytes = data.indices.size() * sizeof(uint32_t);

            mesh.m_vertexCount = static_cast<uint32_t>(data.positions.size());
            mesh.m_indexCount  = static_cast<uint32_t>(data.indices.size());

            GpuAllocator* allocator = renderer.gpuAllocator();
            if (!allocator)
            {
                DE_LOG_ERROR("LineMesh::Create: no GpuAllocator");
                return {};
            }
            // A default-heap buffer is created in COMMON. COPY_DEST is ignored and warns (#1328).
            if (!allocator->createBuffer(vbBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE, L"DE.LineMesh.VB", mesh.m_vb)
                || !allocator->createBuffer(ibBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE, L"DE.LineMesh.IB", mesh.m_ib))
                return {};

            GpuResource uploadVb;
            GpuResource uploadIb;
            if (!allocator->createBuffer(vbBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.LineMesh.UploadVB", uploadVb)
                || !allocator->createBuffer(ibBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.LineMesh.UploadIB", uploadIb))
                return {};

            {
                void* mapped = nullptr;
                if (FailedHr(uploadVb->Map(0, nullptr, &mapped), "Map line VB"))
                    return {};
                memcpy(mapped, data.positions.data(), static_cast<size_t>(vbBytes));
                uploadVb->Unmap(0, nullptr);
            }
            {
                void* mapped = nullptr;
                if (FailedHr(uploadIb->Map(0, nullptr, &mapped), "Map line IB"))
                    return {};
                memcpy(mapped, data.indices.data(), static_cast<size_t>(ibBytes));
                uploadIb->Unmap(0, nullptr);
            }

            if (!renderer.submitBufferCopies(mesh.m_vb.get(), uploadVb.get(), vbBytes, mesh.m_ib.get(), uploadIb.get(), ibBytes))
                return {};
            renderer.deferRelease(std::move(uploadVb));
            renderer.deferRelease(std::move(uploadIb));

            mesh.m_vbv.BufferLocation = mesh.m_vb->GetGPUVirtualAddress();
            mesh.m_vbv.StrideInBytes  = sizeof(Math::Vector3f);
            mesh.m_vbv.SizeInBytes    = static_cast<UINT>(vbBytes);
            mesh.m_ibv.BufferLocation = mesh.m_ib->GetGPUVirtualAddress();
            mesh.m_ibv.Format         = DXGI_FORMAT_R32_UINT;
            mesh.m_ibv.SizeInBytes    = static_cast<UINT>(ibBytes);

            DE_LOG_INFO("LineMesh: {} verts, {} indices", mesh.m_vertexCount, mesh.m_indexCount);
            return mesh;
        }

        void LineMesh::draw(ID3D12GraphicsCommandList* cmd) const
        {
            if (!cmd || !valid())
                return;
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
            cmd->IASetVertexBuffers(0, 1, &m_vbv);
            cmd->IASetIndexBuffer(&m_ibv);
            cmd->DrawIndexedInstanced(m_indexCount, 1, 0, 0, 0);
        }

        void LineMesh::deferRelease(Renderer& renderer)
        {
            renderer.deferRelease(std::move(m_vb));
            renderer.deferRelease(std::move(m_ib));
            *this = LineMesh{};
        }
} // namespace Dark::Render
