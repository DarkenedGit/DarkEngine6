#include "Assets/Model.h"
#include "Assets/AssetManager.h"
#include "Assets/GltfLoader.h"
#include "Assets/Image.h"
#include "Assets/ImageCache.h"
#include "Assets/MissingContent.h"
#include "Core/Log.h"
#include "Core/PathText.h"
#include "Math/Color.h"
#include "Math/Vector4f.h"

#include <cctype>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace Dark
{
    namespace
    {
        const char* colorSpaceKeySuffix(Color::ColorSpace space)
        {
            switch (space)
            {
            case Color::ColorSpace::Linear:
                return "#cs-linear";
            case Color::ColorSpace::sRGB:
                return "#cs-srgb";
            default:
                return "#cs-unknown";
            }
        }

        AssetRef<Image> cloneWithColorSpace(AssetManager& assets, const AssetRef<Image>& src, Color::ColorSpace space, const std::string& baseKey)
        {
            if (baseKey.empty() || !src || !src->valid() || !src->pixels())
                return {};
            auto copy = std::make_shared<Image>();
            bool ok   = false;
            if (src->format() == ImageFormat::R32F)
                ok = copy->createFromR32Float(reinterpret_cast<const float*>(src->pixels()), src->width(), src->height(), src->rowPitchBytes());
            else if (src->format() == ImageFormat::RGBA32F)
                ok = copy->createFromRgba32f(reinterpret_cast<const float*>(src->pixels()), src->width(), src->height(), src->rowPitchBytes());
            else
                ok = copy->createFromRGBA(src->pixels(), src->width(), src->height(), src->rowPitchBytes());
            if (!ok)
                return {};
            copy->setColorSpace(space);
            return assets.internImage(std::move(copy), baseKey + colorSpaceKeySuffix(space));
        }

        AssetRef<Image> applyColorSpace(AssetManager& assets, AssetRef<Image> img, Color::ColorSpace space, const std::string& baseKey)
        {
            if (!img || !img->valid())
                return {};
            if (!img->colorSpaceWasDefaulted())
            {
                if (img->colorSpace() == space)
                    return img;
                return cloneWithColorSpace(assets, img, space, baseKey);
            }
            img->setColorSpace(space);
            return img;
        }

        // missingAsPlaceholder is only for the base-color slot. GpuResourceCache stores one GPU
        // texture per image id and keeps the first TextureUsage; a missing normal, ORM or
        // emissive file must not intern missingImage() under that usage, or a later primitive
        // whose albedo is the same image fails ensureMaterial and the model is dropped. Those
        // slots stay empty so resolveMapOrDefault binds the existing default maps.
        AssetRef<Image> internGltfBlob(AssetManager& assets, const GltfImageBlob& blob, const std::string& pathKey, Color::ColorSpace space, bool missingAsPlaceholder = false)
        {
            AssetRef<Image> img;
            std::string     key;
            if (!blob.file.empty())
            {
                std::error_code ec;
                if (!std::filesystem::is_regular_file(blob.file, ec))
                {
                    reportMissingContent(MissingContentKind::Texture, pathUtf8(blob.file));
                    return missingAsPlaceholder ? assets.missingImage() : AssetRef<Image>{};
                }
                key = ImageCache::fileKey(blob.file);
                img = assets.loadImageFile(blob.file);
            }
            else if (blob.hasBytes())
            {
                key = ImageCache::gltfKey(pathKey, blob.imageIndex);
                img = assets.loadMemoryImage(key, blob.bytes->data(), blob.bytes->size());
            }
            if (!img || !img->valid())
                return {};
            return applyColorSpace(assets, std::move(img), space, key);
        }

        char asciiLower(char c)
        {
            return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        bool startsWithIgnoreCase(std::string_view s, std::string_view prefix)
        {
            if (s.size() < prefix.size())
                return false;
            for (size_t i = 0; i < prefix.size(); ++i)
            {
                if (asciiLower(s[i]) != asciiLower(prefix[i]))
                    return false;
            }
            return true;
        }

        bool endsWithIgnoreCase(std::string_view s, std::string_view suffix)
        {
            if (s.size() < suffix.size())
                return false;
            const size_t off = s.size() - suffix.size();
            for (size_t i = 0; i < suffix.size(); ++i)
            {
                if (asciiLower(s[off + i]) != asciiLower(suffix[i]))
                    return false;
            }
            return true;
        }

        bool containsIgnoreCase(std::string_view s, std::string_view needle)
        {
            if (needle.empty() || s.size() < needle.size())
                return false;
            for (size_t i = 0; i + needle.size() <= s.size(); ++i)
            {
                bool ok = true;
                for (size_t j = 0; j < needle.size(); ++j)
                {
                    if (asciiLower(s[i + j]) != asciiLower(needle[j]))
                    {
                        ok = false;
                        break;
                    }
                }
                if (ok)
                    return true;
            }
            return false;
        }

        std::string_view collisionNameStem(std::string_view name)
        {
            const size_t slash = name.find(" / ");
            if (slash != std::string_view::npos)
                return name.substr(0, slash);
            return name;
        }
    } // namespace

    bool isCollisionPartName(std::string_view name)
    {
        const std::string_view stem = collisionNameStem(name);
        if (stem.empty())
            return false;
        if (startsWithIgnoreCase(stem, "col_") || startsWithIgnoreCase(stem, "phys_"))
            return true;
        if (endsWithIgnoreCase(stem, "_col") || endsWithIgnoreCase(stem, "_phys"))
            return true;
        if (containsIgnoreCase(stem, "_colconv") || endsWithIgnoreCase(stem, "_hull"))
            return true;
        if (containsIgnoreCase(stem, "_colmesh") || containsIgnoreCase(stem, "_trimesh"))
            return true;
        if (containsIgnoreCase(stem, "_colbox") || containsIgnoreCase(stem, "_colsphere") || containsIgnoreCase(stem, "_colcapsule"))
            return true;
        return false;
    }


    Model::Model()
    {
        type = AssetType::Model;
    }

    bool Model::createFromFile(AssetManager& assets, const std::filesystem::path& path)
    {
        GltfCpuModel cpu;
        if (!parseGltfFile(path, cpu))
            return false;
        return createFromParsed(assets, cpu, path);
    }

    bool Model::createFromParsed(AssetManager& assets, const GltfCpuModel& cpu, const std::filesystem::path& path)
    {
        m_opaque.clear();
        m_translucent.clear();
        m_collision.clear();
        m_bounds = Math::AABox3f::Empty();
        m_skeleton.reset();
        type     = AssetType::Model;

        if (!cpu.skeleton.joints.empty())
            m_skeleton = cpu.skeleton;

        const std::string pathKey = ImageCache::normalizePath(path);
        for (size_t i = 0; i < cpu.primitives.size(); ++i)
        {
            const GltfCpuPrimitive& src = cpu.primitives[i];
            if (src.mesh.positions.empty() || src.mesh.indices.empty())
            {
                DE_LOG_ERROR("Model: empty mesh for primitive {}", i);
                continue;
            }

            Part part;
            part.mesh           = src.mesh;
            part.localToRoot    = src.localToRoot;
            part.translucent    = src.translucent;
            part.skinned        = src.skinned;
            part.materialIndex  = src.materialIndex;
            if (!src.meshName.empty() && !src.materialName.empty())
                part.name = src.meshName + " / " + src.materialName;
            else if (!src.meshName.empty())
                part.name = src.meshName;
            else if (!src.materialName.empty())
                part.name = src.materialName;
            else
                part.name = "Part " + std::to_string(i);

            AssetRef<Image> albedo = internGltfBlob(assets, src.albedo, pathKey, Color::ColorSpace::sRGB, true);
            if (!albedo || !albedo->valid())
            {
                const std::string solidKey = ImageCache::solidKey(255, 255, 255, 255);
                albedo                     = applyColorSpace(assets, assets.loadSolidImage(255, 255, 255, 255), Color::ColorSpace::sRGB, solidKey);
            }

            auto mat = std::make_shared<Material>();
            if (!mat->createFromAlbedoImage(albedo, src.baseColor[0], src.baseColor[1], src.baseColor[2], src.baseColor[3]))
            {
                DE_LOG_ERROR("Model: material create failed for primitive {}", i);
                continue;
            }
            mat->setMetallicRoughness(src.metallic, src.roughness);
            mat->setAlphaMode(src.alphaMode);
            mat->setNormalScale(src.normalScale);
            mat->setAo(src.ao);
            mat->setAlphaCutoff(src.alphaCutoff);
            mat->setEmissiveColor(src.emissiveColor[0], src.emissiveColor[1], src.emissiveColor[2]);

            if (AssetRef<Image> nrm = internGltfBlob(assets, src.normal, pathKey, Color::ColorSpace::Linear))
                mat->setNormalImage(std::move(nrm));
            AssetRef<Image> emis = internGltfBlob(assets, src.emissive, pathKey, Color::ColorSpace::sRGB);
            if (emis)
                mat->setEmissiveImage(emis);
            const bool internedEmis = emis && emis->valid();
            const bool anyFactor    = src.emissiveColor[0] > 0.0f || src.emissiveColor[1] > 0.0f || src.emissiveColor[2] > 0.0f;
            const bool defaultWhite = src.emissiveColor[0] == 1.0f && src.emissiveColor[1] == 1.0f && src.emissiveColor[2] == 1.0f;
            const bool emissiveOn   = internedEmis || src.emissiveScalar > 0.0f || (anyFactor && !defaultWhite);
            mat->setEmissive(emissiveOn ? 1.0f : 0.0f);

            AssetRef<Image> mr  = internGltfBlob(assets, src.metallicRoughness, pathKey, Color::ColorSpace::Linear);
            AssetRef<Image> occ = internGltfBlob(assets, src.occlusion, pathKey, Color::ColorSpace::Linear);
            if (mr || occ)
            {
                auto packed = std::make_shared<Image>();
                if (packOrmImage(occ.get(), mr.get(), *packed))
                {
                    const int         ormIdx = src.materialIndex >= 0 ? src.materialIndex : static_cast<int>(i);
                    const std::string ormKey = pathKey + "#orm" + std::to_string(ormIdx);
                    packed                   = assets.internImage(std::move(packed), ormKey);
                    if (packed)
                        mat->setOrmImage(std::move(packed));
                }
            }
            const std::string matKey = (src.materialIndex >= 0)
                ? pathKey + "#mat" + std::to_string(src.materialIndex)
                : pathKey + "#prim" + std::to_string(i);
            mat = assets.internMaterial(mat, matKey);
            if (!mat || mat->id == NULL_ASSET)
            {
                DE_LOG_ERROR("Model: internMaterial failed for primitive {}", i);
                continue;
            }
            part.material = std::move(mat);

            addPart(std::move(part));
        }

        if (!valid())
        {
            DE_LOG_ERROR("Model: no visual or collision primitives in '{}'", pathUtf8(path));
            return false;
        }
        if (skinned() && m_bounds.IsValid())
        {
            const Math::Vector3f c = m_bounds.Center();
            const Math::Vector3f e = m_bounds.Extents() * 1.25f;
            m_bounds               = Math::AABox3f::FromCenterExtents(c, e);
        }
        m_sourcePath = path;
        DE_LOG_INFO("Model: '{}' opaque {} translucent {} collision {} joints {}", pathUtf8(path), m_opaque.size(), m_translucent.size(), m_collision.size(), jointCount());
        return true;
    }

    bool Model::createFromParts(std::vector<Part> parts)
    {
        m_opaque.clear();
        m_translucent.clear();
        m_collision.clear();
        m_bounds = Math::AABox3f::Empty();
        m_skeleton.reset();
        m_animSet.reset();
        type = AssetType::Model;

        for (size_t i = 0; i < parts.size(); ++i)
        {
            Part& part = parts[i];
            if (part.mesh.positions.empty() || part.mesh.indices.empty())
            {
                DE_LOG_ERROR("Model: empty mesh for part {}", i);
                continue;
            }
            addPart(std::move(part));
        }

        if (!valid())
        {
            DE_LOG_ERROR("Model: no visual or collision parts");
            return false;
        }
        DE_LOG_INFO("Model: procedural opaque {} translucent {} collision {}", m_opaque.size(), m_translucent.size(), m_collision.size());
        return true;
    }

    void Model::addPart(Part part)
    {
        const bool col     = isCollisionPartName(part.name);
        part.collisionOnly = col;
        if (col)
        {
            m_collision.push_back(std::move(part));
            return;
        }
        expandBoundsFromPart(part);
        if (part.translucent)
            m_translucent.push_back(std::move(part));
        else
            m_opaque.push_back(std::move(part));
    }

    void Model::expandBoundsFromPart(const Part& part)
    {
        for (const Math::Vector3f& p : part.mesh.positions)
        {
            const Math::Vector4f wp = part.localToRoot * Math::Vector4f(p.x, p.y, p.z, 1.0f);
            m_bounds.ExpandToInclude(Math::Vector3f(wp.x, wp.y, wp.z));
        }
    }

    uint32_t Model::partCount() const
    {
        return static_cast<uint32_t>(m_opaque.size() + m_translucent.size());
    }

    const Model::Part* Model::partAt(uint32_t index) const
    {
        if (index < m_opaque.size())
            return &m_opaque[index];
        index -= static_cast<uint32_t>(m_opaque.size());
        if (index < m_translucent.size())
            return &m_translucent[index];
        return nullptr;
    }

    void Model::setSourcePath(std::filesystem::path path)
    {
        m_sourcePath = std::move(path);
    }

    bool Model::skinned() const
    {
        for (const Part& p : m_opaque)
        {
            if (p.skinned)
                return true;
        }
        for (const Part& p : m_translucent)
        {
            if (p.skinned)
                return true;
        }
        return false;
    }

    const Skeleton* Model::skeleton() const
    {
        return m_skeleton ? &*m_skeleton : nullptr;
    }

    uint32_t Model::jointCount() const
    {
        return m_skeleton ? static_cast<uint32_t>(m_skeleton->joints.size()) : 0;
    }

    void Model::setAnimationSet(AssetRef<AnimationSet> set)
    {
        m_animSet = std::move(set);
    }

    void Model::setSkeleton(Skeleton skeleton)
    {
        m_skeleton = std::move(skeleton);
    }

    AssetRef<Model> internProceduralModel(AssetManager& assets, MeshData mesh, AssetRef<Material> material, const std::string& cacheKey)
    {
        if (material && material->id == NULL_ASSET)
            material = assets.internMaterial(material);
        if (!material || material->id == NULL_ASSET)
        {
            DE_LOG_ERROR("internProceduralModel: material is not interned");
            return {};
        }
        if (mesh.positions.empty() || mesh.indices.empty())
        {
            DE_LOG_ERROR("internProceduralModel: empty mesh");
            return {};
        }

        Model::Part part;
        part.mesh     = std::move(mesh);
        part.material = std::move(material);

        auto model = std::make_shared<Model>();
        if (!model->createFromParts({ std::move(part) }))
            return {};
        if (assets.registerAsset(model, cacheKey) == NULL_ASSET)
        {
            DE_LOG_ERROR("internProceduralModel: registerAsset failed");
            return {};
        }
        return model;
    }

} // namespace Dark
