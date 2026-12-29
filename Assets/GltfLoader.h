#pragma once

#include "Animation/AnimationClip.h"
#include "Animation/Skeleton.h"
#include "Assets/Material.h"
#include "Math/Matrix4f.h"
#include "Assets/MeshData.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Dark
{

    // Encoded bytes of an embedded image. Primitives that use the same glTF image share one buffer.
    using GltfImageBytes = std::shared_ptr<const std::vector<uint8_t>>;

    struct GltfImageBlob
    {
        std::filesystem::path file;
        GltfImageBytes        bytes;
        int                   imageIndex = -1;

        bool hasBytes() const { return bytes && !bytes->empty(); }
    };

    struct GltfCpuPrimitive
    {
        MeshData          mesh;
        Math::Matrix4f    localToRoot = Math::Matrix4f();
        float             baseColor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
        float             metallic     = 0.0f;
        float             roughness    = 1.0f;
        bool              translucent  = false;
        bool              doubleSided  = false;
        bool              skinned      = false;
        MaterialAlphaMode alphaMode    = MaterialAlphaMode::Opaque;
        GltfImageBlob     albedo;
        GltfImageBlob     normal;
        GltfImageBlob     metallicRoughness;
        GltfImageBlob     occlusion;
        GltfImageBlob     emissive;
        float             normalScale  = 1.0f;
        float             ao           = 1.0f; // occlusionTexture.strength
        float             alphaCutoff    = 0.5f;
        float             emissiveColor[3]{ 1.0f, 1.0f, 1.0f };
        float             emissiveScalar = 0.0f; // 1 if any emissiveFactor > 0 (intern success is decided at createFromParsed)
        int               albedoImageIndex = -1;
        int               mrImageIndex     = -1;
        int               occImageIndex    = -1;
        int               normalImageIndex = -1;
        int               emisImageIndex   = -1;
        int               materialIndex    = -1;
        std::string       materialName;
        std::string       meshName;
        // glTF node that instances this primitive, or -1 when the mesh was not reached through a node.
        // Morph weight channels store the same index on AnimChannel::node.
        int32_t           morphNode = -1;
    };

    struct GltfCpuModel
    {
        std::vector<GltfCpuPrimitive> primitives;
        std::string                   generator;
        Skeleton                      skeleton;
        std::vector<AnimationClip>    clips;
    };

    // Document, GLB, and each external buffer stay at or under this size.
    inline constexpr uint64_t kMaxGltfFileBytes = 64ull * 1024ull * 1024ull;
    // Sparse accessors can declare a huge count with a tiny payload. Unpack allocates from count.
    inline constexpr uint32_t kMaxGltfAccessorCount = 1u << 20;
    inline constexpr uint32_t kMaxGltfNodes         = 65536;
    inline constexpr uint32_t kMaxGltfNodeDepth     = 256;
    // Unpacked bytes for one parseGltfFile call. Equality with the limit is allowed.
    inline constexpr uint64_t kMaxGltfMorphDeltaBytes = 256ull * 1024ull * 1024ull;
    inline constexpr uint64_t kMaxGltfMeshDataBytes   = 512ull * 1024ull * 1024ull;
    inline constexpr uint64_t kMaxGltfAnimationBytes  = 128ull * 1024ull * 1024ull;

    // CPU-only parse (no GPU). Used by AssetManager::loadModel and unit tests.
    bool parseGltfFile(const std::filesystem::path& path, GltfCpuModel& out);

} // namespace Dark
