#include "Assets/AssetManager.h"
#include "Audio/SoundClip.h"
#include "Animation/AnimGraph.h"
#include "Animation/AnimGraphJson.h"
#include "AI/HsmGraph.h"
#include "AI/HsmGraphJson.h"
#include "Play/DialogueGraph.h"
#include "Play/DialogueGraphJson.h"
#include "Animation/AnimationSet.h"
#include "Assets/GltfLoader.h"
#include "Assets/Image.h"
#include "Assets/ImageCache.h"
#include "Assets/Model.h"
#include "Assets/Material.h"
#include "Assets/MissingContent.h"
#include "Core/ConfinedPath.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Core/PathText.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

namespace Dark
{
    struct AssetManager::AssetChunk
    {
        struct Slot
        {
            std::atomic<Asset*> published{ nullptr };
        };

        Slot slots[AssetManager::kAssetChunkSize];
    };
}

namespace Dark
{

    AssetManager::AssetManager()  = default;
    AssetManager::~AssetManager() = default;

    void AssetManager::erasePathEntriesLocked(AssetID id)
    {
        std::erase_if(m_pathToID, [id](const auto& kv) { return kv.second == id; });
    }

    void AssetManager::publishLocked(AssetID id, Asset* asset)
    {
        if (id == NULL_ASSET || asset == nullptr)
            return;
        const uint32_t index = static_cast<uint32_t>(id);
        if (static_cast<AssetID>(index) != id)
        {
            DE_LOG_ERROR("AssetManager: id {} does not fit the publish table", id);
            return;
        }
        const uint32_t chunkIndex = index >> kAssetChunkShift;
        const uint32_t slot       = index & (kAssetChunkSize - 1u);
        if (chunkIndex >= kAssetMaxChunks)
        {
            DE_LOG_ERROR("AssetManager: id {} exceeds the publish table", id);
            return;
        }
        if (!m_chunkOwner[chunkIndex])
        {
            m_chunkOwner[chunkIndex] = std::unique_ptr<AssetChunk>(new AssetChunk());
            m_chunks[chunkIndex].store(m_chunkOwner[chunkIndex].get(), std::memory_order_release);
        }
        m_chunkOwner[chunkIndex]->slots[slot].published.store(asset, std::memory_order_release);
    }

    void AssetManager::unpublishLocked(AssetID id)
    {
        if (id == NULL_ASSET)
            return;
        const uint32_t index = static_cast<uint32_t>(id);
        if (static_cast<AssetID>(index) != id)
            return;
        const uint32_t chunkIndex = index >> kAssetChunkShift;
        const uint32_t slot       = index & (kAssetChunkSize - 1u);
        if (chunkIndex >= kAssetMaxChunks)
            return;
        AssetChunk* chunk = m_chunkOwner[chunkIndex].get();
        if (!chunk)
            return;
        chunk->slots[slot].published.store(nullptr, std::memory_order_release);
    }

    const Asset* AssetManager::findAsset(AssetID id) const
    {
        if (id == NULL_ASSET)
            return nullptr;
        const uint32_t index = static_cast<uint32_t>(id);
        if (static_cast<AssetID>(index) != id)
            return nullptr;
        const uint32_t chunkIndex = index >> kAssetChunkShift;
        const uint32_t slot       = index & (kAssetChunkSize - 1u);
        if (chunkIndex >= kAssetMaxChunks)
            return nullptr;
        AssetChunk* chunk = m_chunks[chunkIndex].load(std::memory_order_acquire);
        if (!chunk)
            return nullptr;
        return chunk->slots[slot].published.load(std::memory_order_acquire);
    }

    bool AssetManager::mountDirectory(const std::filesystem::path& dir)
    {
        if (dir.empty())
        {
            DE_LOG_WARN("AssetManager: mount path is empty");
            return false;
        }

        std::error_code             ec;
        const std::filesystem::path abs = std::filesystem::absolute(dir, ec);
        if (ec)
        {
            DE_LOG_WARN("AssetManager: cannot resolve mount path '{}': {}", pathUtf8(dir), ec.message());
            return false;
        }

        if (!std::filesystem::exists(abs, ec) || ec)
        {
            DE_LOG_WARN("AssetManager: mount path does not exist: {} (cwd={})", pathUtf8(abs), pathUtf8(std::filesystem::current_path()));
            return false;
        }

        if (!std::filesystem::is_directory(abs, ec) || ec)
        {
            DE_LOG_WARN("AssetManager: mount path is not a directory: {}", pathUtf8(abs));
            return false;
        }

        const std::filesystem::path  canonical = std::filesystem::weakly_canonical(abs, ec);
        const std::filesystem::path& mounted   = ec ? abs : canonical;

        std::lock_guard<std::mutex> lock(m_mutex);

        // Skip duplicate mounts.
        for (const auto& existing : m_mounts)
        {
            if (existing == mounted)
                return false;
        }

        m_mounts.push_back(mounted);
        DE_LOG_INFO("AssetManager: mounted '{}'", pathUtf8(m_mounts.back()));
        return true;
    }

    int AssetManager::mountContentRoots()
    {
        namespace fs = std::filesystem;
        const std::vector<fs::path> candidates = contentRootCandidates();
        int added = 0;
        for (const fs::path& c : candidates)
        {
            std::error_code ec;
            if (c.empty() || !fs::exists(c, ec) || ec || !fs::is_directory(c, ec) || ec)
                continue;

            if (mountDirectory(c))
                ++added;
        }

        bool anyMounted = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            anyMounted = !m_mounts.empty();
        }
        if (!anyMounted)
        {
            std::string listed;
            for (const fs::path& c : candidates)
            {
                if (!listed.empty())
                    listed += " | ";
                listed += pathUtf8(c);
            }
            DE_LOG_ERROR("AssetManager: no content directory found. Tried: {}", listed.empty() ? std::string("<none>") : listed);
        }
        return added;
    }


    void AssetManager::clearMounts()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_mounts.clear();
    }

    std::filesystem::path AssetManager::resolve(const std::string& vpath) const
    {
        // Virtual paths come from content data. Rooted, drive, ':' and ".." paths are refused, and
        // a hit whose links lead outside its mount is skipped. The file system is not touched
        // under m_mutex.
        const std::filesystem::path relative = pathFromText(vpath);
        if (!isPlainRelativePath(relative))
            return {};
        std::vector<std::filesystem::path> mounts;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            mounts = m_mounts;
        }
        return findConfinedFile(relative, mounts, kNoFileSizeCap, ConfinedKind::AnyEntry).path;
    }

    std::string AssetManager::virtualPathFromAbsolute(const std::filesystem::path& absPath) const
    {
        const std::string norm = foldedPathKey(absPath);
        if (norm.empty())
            return {};

        std::vector<std::filesystem::path> mounts;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            mounts = m_mounts;
        }
        std::string rest;
        for (const auto& mount : mounts)
        {
            if (foldedKeyBelow(norm, foldedPathKey(mount), &rest))
                return rest;
        }
        return {};
    }

    bool acceptJobPath(const AssetManager& assets, const std::filesystem::path& path, std::filesystem::path* canonicalOut)
    {
        if (canonicalOut)
            canonicalOut->clear();
        if (path.empty())
            return false;

        std::filesystem::path absolute = path;
        if (!absolute.is_absolute())
        {
            absolute = assets.resolve(pathUtf8(path));
            if (absolute.empty())
                return false;
        }

        std::error_code ec;
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(absolute, ec);
        if (ec)
            return false;
        const std::string norm = foldedPathKey(canonical);
        if (norm.empty())
            return false;

        std::vector<std::filesystem::path> mounts;
        {
            std::lock_guard<std::mutex> lock(assets.m_mutex);
            mounts = assets.m_mounts;
        }
        for (const std::filesystem::path& mount : mounts)
        {
            if (foldedKeyBelow(norm, foldedPathKey(mount)))
            {
                if (canonicalOut)
                    *canonicalOut = canonical;
                return true;
            }
        }
        return false;
    }

    AssetID AssetManager::registerAsset(AssetRef<Asset> asset, const std::string& cacheKey)
    {
        if (!asset)
        {
            DE_LOG_ERROR("AssetManager::registerAsset: null asset");
            return NULL_ASSET;
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        const AssetID id = allocID();
        asset->id        = id;
        m_assets[id]     = std::move(asset);
        publishLocked(id, m_assets[id].get());
        if (!cacheKey.empty())
            m_pathToID[cacheKey] = id;
        DE_LOG_INFO("AssetManager: registered id={} type={}", id, static_cast<unsigned>(m_assets[id]->type));
        return id;
    }

    AssetRef<Material> AssetManager::internMaterial(AssetRef<Material> mat, const std::string& cacheKey)
    {
        if (!mat)
        {
            DE_LOG_ERROR("AssetManager::internMaterial: null material");
            return {};
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        if (mat->id != NULL_ASSET && cacheKey.empty())
            return mat;

        if (!cacheKey.empty())
        {
            if (AssetRef<Material> existing =
                    findInternedLocked<Material>(cacheKey, InternLookup::EraseMissingOrWrongType))
                return existing;
            if (mat->id != NULL_ASSET)
            {
                m_pathToID[cacheKey] = mat->id;
                return mat;
            }
        }

        const AssetID id = allocID();
        mat->id          = id;
        m_assets[id]     = mat;
        publishLocked(id, m_assets[id].get());
        if (!cacheKey.empty())
            m_pathToID[cacheKey] = id;
        DE_LOG_INFO("AssetManager: interned material id={}", id);
        return mat;
    }

    AssetRef<Audio::SoundClip> AssetManager::internSoundClip(AssetRef<Audio::SoundClip> clip, const std::string& cacheKey)
    {
        if (!clip)
        {
            DE_LOG_ERROR("AssetManager::internSoundClip: null clip");
            return {};
        }
        clip->type = AssetType::Audio;

        std::lock_guard<std::mutex> lock(m_mutex);
        if (clip->id != NULL_ASSET && cacheKey.empty())
            return clip;

        if (!cacheKey.empty())
        {
            if (AssetRef<Audio::SoundClip> existing =
                    findInternedLocked<Audio::SoundClip>(cacheKey, InternLookup::EraseMissingOrWrongType))
                return existing;
            if (clip->id != NULL_ASSET)
            {
                m_pathToID[cacheKey] = clip->id;
                return clip;
            }
        }

        const AssetID id = allocID();
        clip->id         = id;
        m_assets[id]     = clip;
        publishLocked(id, m_assets[id].get());
        if (!cacheKey.empty())
            m_pathToID[cacheKey] = id;
        DE_LOG_INFO("AssetManager: interned audio id={}", id);
        return clip;
    }

    AssetRef<Audio::SoundClip> AssetManager::findAudio(const std::string& cacheKey)
    {
        if (cacheKey.empty())
            return {};
        return tryGetInterned<Audio::SoundClip>(cacheKey, InternLookup::EraseMissingOrWrongType);
    }

    AssetRef<Audio::SoundClip> AssetManager::loadAudio(const std::string& virtualPath)
    {
        const std::filesystem::path path = resolve(virtualPath);
        if (path.empty())
        {
            reportMissingContent(MissingContentKind::Audio, virtualPath);
            return {};
        }
        const std::string key = std::string("a:") + ImageCache::normalizePath(path);
        if (AssetRef<Audio::SoundClip> existing = tryGetInterned<Audio::SoundClip>(key, InternLookup::KeepStale))
            return existing;
        auto clip = std::make_shared<Audio::SoundClip>();
        if (!clip->loadWav(path))
            return {};
        clip->setKey(key);
        return internSoundClip(std::move(clip), key);
    }

    AssetRef<Asset> AssetManager::get(AssetID id) const
    {
        if (id == NULL_ASSET)
            return {};
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_assets.find(id);
        if (it == m_assets.end())
            return {};
        return it->second;
    }

    void AssetManager::unload(AssetID id)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        unpublishLocked(id);
        m_assets.erase(id);
        erasePathEntriesLocked(id);
    }

    void AssetManager::collectGarbage()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // Erasing a Model drops its AnimationSet ref during the walk. Another pass
        // collects that set, and a third collects images the set or a material held.
        for (int pass = 0; pass < 8; ++pass)
        {
            std::vector<AssetID> removed;
            for (auto it = m_assets.begin(); it != m_assets.end();)
            {
                if (it->second.use_count() == 1)
                {
                    const AssetID id = it->first;
                    unpublishLocked(id);
                    removed.push_back(id);
                    it = m_assets.erase(it);
                }
                else
                {
                    ++it;
                }
            }
            if (removed.empty())
                break;
            for (const AssetID id : removed)
                erasePathEntriesLocked(id);
        }
        DE_LOG_TRACE("AssetManager: GC pass complete ({} assets remaining)", m_assets.size());
    }

    size_t AssetManager::assetCount() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_assets.size();
    }

    size_t AssetManager::pathMappingCount() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_pathToID.size();
    }

    AssetRef<Image> AssetManager::internDecodedImage(const std::string& key, AssetRef<Image> img)
    {
        if (!img || !img->valid())
            return {};
        std::lock_guard<std::mutex> lock(m_mutex);
        return internLoadedLocked<Image>(key, img);
    }

    AssetRef<Image> AssetManager::internImage(AssetRef<Image> image, const std::string& cacheKey)
    {
        if (cacheKey.empty())
        {
            DE_LOG_ERROR("AssetManager::internImage: empty cache key");
            return {};
        }
        return internDecodedImage(cacheKey, std::move(image));
    }

    AssetRef<Image> AssetManager::loadImageFile(const std::filesystem::path& absPath)
    {
        const std::string key = ImageCache::fileKey(absPath);
        if (AssetRef<Image> existing = tryGetInterned<Image>(key, InternLookup::KeepStale))
            return existing;
        AssetRef<Image> decoded = m_images.decodeOnce(key,
                                                      [&absPath]() -> AssetRef<Image> {
                                                          auto img = std::make_shared<Image>();
                                                          if (!img->createFromFile(absPath))
                                                              return {};
                                                          return img;
                                                      });
        return internDecodedImage(key, decoded);
    }

    AssetRef<Image> AssetManager::loadImage(const std::string& virtualPath)
    {
        const std::filesystem::path path = resolve(virtualPath);
        if (path.empty())
        {
            reportMissingContent(MissingContentKind::Texture, virtualPath);
            return {};
        }
        return loadImageFile(path);
    }

    AssetRef<Image> AssetManager::loadSolidImage(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    {
        const std::string key = ImageCache::solidKey(r, g, b, a);
        if (AssetRef<Image> existing = tryGetInterned<Image>(key, InternLookup::KeepStale))
            return existing;
        AssetRef<Image> decoded = m_images.decodeOnce(key,
                                                      [r, g, b, a]() -> AssetRef<Image> {
                                                          auto img = std::make_shared<Image>();
                                                          if (!img->createSolidColor(r, g, b, a))
                                                              return {};
                                                          return img;
                                                      });
        return internDecodedImage(key, decoded);
    }

#include "Assets/AssetManager_More.inl"

} // namespace Dark
