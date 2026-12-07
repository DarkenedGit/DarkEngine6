#pragma once
#include "Assets/AssetHandle.h"
#include "Assets/ImageCache.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace Dark
{

    class Model;
    class Material;
    class Image;
    class AnimationSet;
    class AnimGraphDef;
    class HsmGraphDef;
    class DialogueGraphDef;

    namespace Audio
    {
        class SoundClip;
    }

    // Type tag for find<T>(). Unknown types stay None so a miss is a null, not a bad cast.
    template <typename T> struct AssetTypeOf
    {
        static constexpr AssetType value = AssetType::None;
    };
    template <> struct AssetTypeOf<Model> { static constexpr AssetType value = AssetType::Model; };
    template <> struct AssetTypeOf<Material> { static constexpr AssetType value = AssetType::Material; };
    template <> struct AssetTypeOf<Image> { static constexpr AssetType value = AssetType::Texture2D; };
    template <> struct AssetTypeOf<AnimationSet> { static constexpr AssetType value = AssetType::AnimationSet; };
    template <> struct AssetTypeOf<AnimGraphDef> { static constexpr AssetType value = AssetType::AnimGraph; };
    template <> struct AssetTypeOf<HsmGraphDef> { static constexpr AssetType value = AssetType::HsmGraph; };
    template <> struct AssetTypeOf<DialogueGraphDef> { static constexpr AssetType value = AssetType::DialogueGraph; };
    template <> struct AssetTypeOf<Audio::SoundClip> { static constexpr AssetType value = AssetType::Audio; };

    class AssetManager
    {
    public:
        AssetManager();
        ~AssetManager();

        // Register a root content directory. True when this call added a mount.
        bool mountDirectory(const std::filesystem::path& dir);

        // Mount every existing directory from contentRootCandidates().
        // Returns how many mounts were newly added. Logs an error when none are mounted.
        int mountContentRoots();

        // Drops every mount. Used after a content reload so overlay roots can be replaced.
        void clearMounts();

        // Take ownership of a runtime-created asset; sets asset->id. Returns id or NULL_ASSET.
        // Optional cacheKey (usually TextureCache::normalizePath) enables path-based reuse like loadModel.
        AssetID registerAsset(AssetRef<Asset> asset, const std::string& cacheKey = {});

        // Lookup by id (shared ownership with the manager).
        AssetRef<Asset> get(AssetID id) const;

        template <typename T> AssetRef<T> getAs(AssetID id) const
        {
            return std::dynamic_pointer_cast<T>(get(id));
        }

        // Non-owning. No lock, hash, refcount, or dynamic_cast.
        // Valid until unload or collectGarbage. Render frames use this.
        const Asset* findAsset(AssetID id) const;

        template <typename T> const T* find(AssetID id) const
        {
            const Asset* asset = findAsset(id);
            if (!asset || asset->type != AssetTypeOf<T>::value)
                return nullptr;
            return static_cast<const T*>(asset);
        }

        // Unload a specific asset
        void unload(AssetID id);

        // Release assets only the manager still holds. Repeats so a parent drop
        // (Model -> AnimationSet -> images) is collected in the same call.
        void collectGarbage();

        // First mount / virtualPath that exists (file or folder) and stays inside that mount after
        // links are resolved. Empty for rooted, drive, ':' or ".." paths.
        std::filesystem::path resolve(const std::string& virtualPath) const;

        // Mount-relative virtual path for an absolute file, or empty if it is not under a mount.
        std::string virtualPathFromAbsolute(const std::filesystem::path& absPath) const;

        size_t assetCount() const;
        size_t pathMappingCount() const;

        ImageCache&       imageCache() { return m_images; }
        const ImageCache& imageCache() const { return m_images; }
        ImageCache&       textureCache() { return m_images; }
        const ImageCache& textureCache() const { return m_images; }

        AssetRef<class Image> loadImage(const std::string& virtualPath);
        AssetRef<class Image> loadImageFile(const std::filesystem::path& absPath);
        AssetRef<class Image> loadSolidImage(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);
        AssetRef<class Image> loadMemoryImage(const std::string& key, const void* bytes, size_t byteCount);
        AssetRef<class Image> internImage(AssetRef<class Image> image, const std::string& cacheKey);

        // Cached glTF / GLB. Same resolved path returns the same Model instance.
        // Interns Model + AnimationSet only. Does not load *.anim.json.
        AssetRef<class Model> loadModel(const std::string& virtualPath);
        AssetRef<class Model> loadModelFile(const std::filesystem::path& absPath);

        // CPU-only. Looks up path + "#anims", or parses the glTF.
        // Static meshes (no skin, no clips) return an empty ref (Trace, not Error).
        AssetRef<class AnimationSet> loadAnimationSet(const std::string& virtualPath);

        // Assigns id if needed. Idempotent. Empty cacheKey = one-off; non-empty reuses m_pathToID.
        AssetRef<class Material> internMaterial(AssetRef<class Material> mat, const std::string& cacheKey = {});

        // Interns *.anim.json. Resolves the JSON "model" field via loadAnimationSet.
        AssetRef<class AnimGraphDef> loadAnimGraph(const std::string& virtualPath);
        AssetRef<class AnimGraphDef> loadAnimGraphFile(const std::filesystem::path& absPath);

        // stem + ".anim.json" if that file exists; empty ref if missing (not an error).
        AssetRef<class AnimGraphDef> tryLoadAnimGraphForModel(const std::string& gltfVirtualPath);

        AssetRef<class HsmGraphDef> loadHsmGraph(const std::string& virtualPath);
        AssetRef<class HsmGraphDef> loadHsmGraphFile(const std::filesystem::path& absPath);
        // Empty ref if the file is missing (not an error).
        AssetRef<class HsmGraphDef> tryLoadHsmGraph(const std::string& virtualPath);

        AssetRef<class DialogueGraphDef> loadDialogueGraph(const std::string& virtualPath);
        AssetRef<class DialogueGraphDef> loadDialogueGraphFile(const std::filesystem::path& absPath);
        // Empty ref if the file is missing (not an error). A bad file logs and returns empty.
        AssetRef<class DialogueGraphDef> tryLoadDialogueGraph(const std::string& virtualPath);

        AssetRef<class Audio::SoundClip> loadAudio(const std::string& virtualPath);
        AssetRef<class Audio::SoundClip> internSoundClip(AssetRef<class Audio::SoundClip> clip, const std::string& cacheKey = {});
        // Already interned clip for this key, or empty. Does not synthesize.
        AssetRef<class Audio::SoundClip> findAudio(const std::string& cacheKey);

        // Engine placeholders (Assets/MissingContent.h): a magenta checker, a magenta unit cube and
        // a short silence. Created on first use and kept interned, so the same asset comes back.
        AssetRef<class Image>            missingImage();
        AssetRef<class Model>            missingModel();
        AssetRef<class Audio::SoundClip> silentClip();
        // The asset at virtualPath, or the placeholder when the file is missing or does not load.
        // Each missing path is logged once.
        AssetRef<class Image>            loadImageOrFallback(const std::string& virtualPath);
        AssetRef<class Model>            loadModelOrFallback(const std::string& virtualPath);
        AssetRef<class Audio::SoundClip> loadAudioOrFallback(const std::string& virtualPath);

    private:
        mutable std::mutex                                      m_mutex;
        std::vector<std::filesystem::path>                      m_mounts;
        std::unordered_map<std::string, AssetID>                m_pathToID;
        std::unordered_map<AssetID, std::shared_ptr<Asset>>     m_assets;
        AssetID                                                 m_nextID = 1;
        ImageCache                                              m_images;

        AssetRef<class Image> internDecodedImage(const std::string& key, AssetRef<class Image> img);

        AssetID allocID()
        {
            return m_nextID++;
        }

        // Caller must hold m_mutex. Raw publish so find() does not take a second ref.
        void publishLocked(AssetID id, Asset* asset);
        void unpublishLocked(AssetID id);

        // Caller must hold m_mutex.
        void erasePathEntriesLocked(AssetID id);

        struct AssetChunk;
        static constexpr uint32_t kAssetChunkShift = 8;
        static constexpr uint32_t kAssetChunkSize  = 1u << kAssetChunkShift;
        static constexpr uint32_t kAssetMaxChunks  = 1024;

        std::unique_ptr<AssetChunk> m_chunkOwner[kAssetMaxChunks];
        std::atomic<AssetChunk*>    m_chunks[kAssetMaxChunks]{};

        // How findInternedLocked treats a path entry that does not yield T.
        enum class InternLookup : uint8_t
        {
            KeepStale,               // leave mapping (image pre-check)
            EraseMissing,            // erase only if id absent from m_assets
            EraseMissingOrWrongType  // erase if missing or wrong dynamic type
        };

        // Caller must hold m_mutex. m_pathToID → m_assets → dynamic_pointer_cast<T>.
        template <typename T>
        AssetRef<T> findInternedLocked(const std::string& key, InternLookup mode = InternLookup::EraseMissing)
        {
            const auto it = m_pathToID.find(key);
            if (it == m_pathToID.end())
                return {};
            const auto asset = m_assets.find(it->second);
            if (asset != m_assets.end())
            {
                if (AssetRef<T> existing = std::dynamic_pointer_cast<T>(asset->second))
                    return existing;
                if (mode == InternLookup::EraseMissingOrWrongType)
                    m_pathToID.erase(it);
                return {};
            }
            if (mode != InternLookup::KeepStale)
                m_pathToID.erase(it);
            return {};
        }

        // Locked try-get used by loaders before doing work outside the mutex.
        template <typename T>
        AssetRef<T> tryGetInterned(const std::string& key, InternLookup mode = InternLookup::EraseMissing)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return findInternedLocked<T>(key, mode);
        }

        // Caller must hold m_mutex. Double-check then assign id + path mapping.
        template <typename T>
        AssetRef<T> internLoadedLocked(const std::string& key, AssetRef<T> asset)
        {
            if (AssetRef<T> existing = findInternedLocked<T>(key, InternLookup::EraseMissing))
                return existing;
            const AssetID id = allocID();
            // Derived graphs keep a string id. The numeric id lives on Asset.
            static_cast<Asset&>(*asset).id = id;
            m_assets[id]     = asset;
            m_pathToID[key]  = id;
            publishLocked(id, m_assets[id].get());
            return asset;
        }

        // Caller must hold m_mutex. Interns clips/skeleton names at modelKey + "#anims".
        AssetRef<class AnimationSet> internAnimationSetLocked(const std::string& modelKey, const struct GltfCpuModel& cpu);

        friend bool acceptJobPath(const AssetManager& assets, const std::filesystem::path& path, std::filesystem::path* canonical);
    };

    // Mount is a prefix of the canonical file. A relative path goes through resolve().
    // True when path resolves under a mount. *canonical, if set, is that weakly-canonical path.
    bool acceptJobPath(const AssetManager& assets, const std::filesystem::path& path, std::filesystem::path* canonical = nullptr);

} // namespace Dark
