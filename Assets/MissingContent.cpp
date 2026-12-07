#include "Assets/MissingContent.h"

#include "Assets/GltfLoader.h"
#include "Core/Log.h"

#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace Dark
{
    namespace
    {
        std::mutex& reportMutex()
        {
            static std::mutex m;
            return m;
        }

        std::set<std::pair<uint8_t, std::string>>& reported()
        {
            static std::set<std::pair<uint8_t, std::string>> s;
            return s;
        }

        const char* kindName(MissingContentKind kind)
        {
            switch (kind)
            {
            case MissingContentKind::Texture:
                return "texture";
            case MissingContentKind::Model:
                return "model";
            case MissingContentKind::Audio:
                return "audio";
            }
            return "content";
        }
    } // namespace

    bool reportMissingContent(MissingContentKind kind, std::string_view path)
    {
        {
            std::lock_guard<std::mutex> lock(reportMutex());
            if (!reported().emplace(static_cast<uint8_t>(kind), std::string(path)).second)
                return false;
        }
        DE_LOG_WARN("Missing {} '{}': using the engine placeholder (see content/external-content.txt)", kindName(kind), path);
        return true;
    }

    size_t missingContentCount()
    {
        std::lock_guard<std::mutex> lock(reportMutex());
        return reported().size();
    }

    void resetMissingContentLog()
    {
        std::lock_guard<std::mutex> lock(reportMutex());
        reported().clear();
    }

    std::vector<uint8_t> makeMissingTexturePixels()
    {
        std::vector<uint8_t> rgba(static_cast<size_t>(kMissingTextureSize) * kMissingTextureSize * 4);
        for (uint32_t y = 0; y < kMissingTextureSize; ++y)
        {
            for (uint32_t x = 0; x < kMissingTextureSize; ++x)
            {
                const bool magenta = ((x / kMissingTextureCell) + (y / kMissingTextureCell)) % 2 == 0;
                uint8_t*   p       = &rgba[(static_cast<size_t>(y) * kMissingTextureSize + x) * 4];
                p[0]               = magenta ? 255 : 0;
                p[1]               = 0;
                p[2]               = magenta ? 255 : 0;
                p[3]               = 255;
            }
        }
        return rgba;
    }

    void makeMissingModelCpu(GltfCpuModel& out)
    {
        out = GltfCpuModel{};
        GltfCpuPrimitive prim;
        prim.meshName     = "MissingModel";
        prim.materialName = "MissingModel";
        prim.baseColor[0] = 1.0f;
        prim.baseColor[1] = 0.0f;
        prim.baseColor[2] = 1.0f;
        prim.baseColor[3] = 1.0f;

        // Per face: outward normal, then the two in-plane axes u and v with u x v = normal.
        struct Face
        {
            float n[3];
            float u[3];
            float v[3];
        };
        static constexpr Face kFaces[6] = {
            { { 1, 0, 0 }, { 0, 0, -1 }, { 0, 1, 0 } },
            { { -1, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 } },
            { { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } },
            { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },
            { { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 } },
            { { 0, 0, -1 }, { -1, 0, 0 }, { 0, 1, 0 } },
        };
        static constexpr float kCorner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };

        MeshData& m = prim.mesh;
        for (const Face& f : kFaces)
        {
            const uint32_t base = static_cast<uint32_t>(m.positions.size());
            for (const auto& c : kCorner)
            {
                Math::Vector3f p;
                p.x = 0.5f * (f.n[0] + c[0] * f.u[0] + c[1] * f.v[0]);
                p.y = 0.5f * (f.n[1] + c[0] * f.u[1] + c[1] * f.v[1]);
                p.z = 0.5f * (f.n[2] + c[0] * f.u[2] + c[1] * f.v[2]);
                m.positions.push_back(p);
                Math::Vector3f n;
                n.x = f.n[0];
                n.y = f.n[1];
                n.z = f.n[2];
                m.normals.push_back(n);
                Math::Vector2f uv;
                uv.x = 0.5f * (c[0] + 1.0f);
                uv.y = 0.5f * (1.0f - c[1]);
                m.uvs.push_back(uv);
            }
            // Engine fronts have the triangle cross product opposing the outward normal,
            // the same order as MeshGen::addBoxFace. Model::createFromParsed copies these
            // indices unchanged (windEngineFront runs only in extractPrimitive).
            for (const uint32_t i : { 0u, 2u, 1u, 0u, 3u, 2u })
                m.indices.push_back(base + i);
        }
        out.primitives.push_back(std::move(prim));
    }

} // namespace Dark
