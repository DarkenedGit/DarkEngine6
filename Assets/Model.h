#pragma once

#include "Animation/AnimationSet.h"
#include "Animation/Skeleton.h"
#include "Assets/AssetHandle.h"
#include "Assets/Material.h"
#include "Math/AABox3f.h"
#include "Math/Matrix4f.h"
#include "Assets/MeshData.h"

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace Dark
{

    class AssetManager;
    struct GltfCpuModel;

    // CPU glTF asset. GPU meshes live on GpuModel in GpuResourceCache.
    class Model : public Asset
    {
    public:
        struct Part
        {
            MeshData           mesh;
            AssetRef<Material> material;
            Math::Matrix4f     localToRoot;
            bool               translucent   = false;
            bool               skinned        = false;
            bool               collisionOnly  = false;
            int                materialIndex  = -1;
            std::string        name;
        };

        Model();

        bool createFromFile(AssetManager& assets, const std::filesystem::path& path);
        // Moves each primitive mesh out of `cpu`. Skeleton and clips stay for AnimationSet intern.
        bool createFromParsed(AssetManager& assets, GltfCpuModel& cpu, const std::filesystem::path& path);
        // Runtime-authored parts (procedural meshes). Computes bounds from mesh * localToRoot.
        bool createFromParts(std::vector<Part> parts);

        const std::vector<Part>& opaque() const { return m_opaque; }
        const std::vector<Part>& translucent() const { return m_translucent; }
        const std::vector<Part>& collisionParts() const { return m_collision; }
        const Math::AABox3f&     bounds() const { return m_bounds; }

        uint32_t     partCount() const;
        const Part*  partAt(uint32_t index) const;
        const std::filesystem::path& sourcePath() const { return m_sourcePath; }
        void                         setSourcePath(std::filesystem::path path);

        bool hasVisual() const { return !m_opaque.empty() || !m_translucent.empty(); }
        bool hasCollision() const { return !m_collision.empty(); }
        bool valid() const { return hasVisual() || hasCollision(); }
        bool hasOpaque() const { return !m_opaque.empty(); }
        bool hasTranslucent() const { return !m_translucent.empty(); }

        bool             skinned() const;
        const Skeleton*  skeleton() const;
        uint32_t         jointCount() const;
        AssetRef<AnimationSet> animationSet() const { return m_animSet; }
        void             setAnimationSet(AssetRef<AnimationSet> set);
        void             setSkeleton(Skeleton skeleton);

    private:
        void expandBoundsFromPart(const Part& part);
        void addPart(Part part);

        std::vector<Part>       m_opaque;
        std::vector<Part>       m_translucent;
        std::vector<Part>       m_collision;
        Math::AABox3f           m_bounds = Math::AABox3f::Empty();
        std::optional<Skeleton> m_skeleton;
        AssetRef<AnimationSet>  m_animSet;
        std::filesystem::path   m_sourcePath;
    };

    // Interns material if needed, then registers a one-part opaque model.
    AssetRef<Model> internProceduralModel(AssetManager& assets, MeshData mesh, AssetRef<Material> material, const std::string& cacheKey = {});

    // Name filter for `_col` / `_phys` / `col_` and geom suffixes. Not a Physics dependency.
    bool isCollisionPartName(std::string_view name);

} // namespace Dark
