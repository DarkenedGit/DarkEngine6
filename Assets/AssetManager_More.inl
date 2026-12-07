    AssetRef<Image> AssetManager::loadMemoryImage(const std::string& key, const void* bytes, size_t byteCount)
    {
        if (key.empty() || !bytes || byteCount == 0)
            return {};
        if (AssetRef<Image> existing = tryGetInterned<Image>(key, InternLookup::KeepStale))
            return existing;
        // decodeOnce runs the factory before it returns, so the caller's buffer outlives the decode.
        AssetRef<Image> decoded = m_images.decodeOnce(key,
                                                      [bytes, byteCount]() -> AssetRef<Image> {
                                                          auto img = std::make_shared<Image>();
                                                          if (!img->createFromMemory(bytes, byteCount))
                                                              return {};
                                                          return img;
                                                      });
        return internDecodedImage(key, decoded);
    }

    AssetRef<AnimationSet> AssetManager::internAnimationSetLocked(const std::string& modelKey, const GltfCpuModel& cpu)
    {
        const std::string animKey = modelKey + "#anims";
        if (AssetRef<AnimationSet> existing = findInternedLocked<AnimationSet>(animKey))
            return existing;

        if (cpu.skeleton.joints.empty() && cpu.clips.empty())
            return {};

        auto set = std::make_shared<AnimationSet>();
        set->setFromParsed(cpu);
        AssetRef<AnimationSet> interned = internLoadedLocked<AnimationSet>(animKey, set);
        DE_LOG_INFO("AssetManager: cached AnimationSet '{}' id={} clips={}", animKey, interned->id, interned->clipCount());
        return interned;
    }

    AssetRef<Model> AssetManager::loadModel(const std::string& virtualPath)
    {
        const std::filesystem::path path = resolve(virtualPath);
        if (path.empty())
        {
            reportMissingContent(MissingContentKind::Model, virtualPath);
            return {};
        }
        return loadModelFile(path);
    }

    AssetRef<Model> AssetManager::loadModelFile(const std::filesystem::path& absPath)
    {
        std::error_code ec;
        if (absPath.empty() || !std::filesystem::is_regular_file(absPath, ec) || ec)
        {
            DE_LOG_ERROR("AssetManager: model file not found '{}'", pathUtf8(absPath));
            return {};
        }
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(absPath, ec);
        const std::filesystem::path path      = ec ? absPath : canonical;
        const std::string           key       = ImageCache::normalizePath(path);
        if (AssetRef<Model> existing = tryGetInterned<Model>(key))
            return existing;

        GltfCpuModel cpu;
        if (!parseGltfFile(path, cpu))
            return {};

        auto model = std::make_shared<Model>();
        if (!model->createFromParsed(*this, cpu, path))
            return {};

        std::lock_guard<std::mutex> lock(m_mutex);
        if (AssetRef<Model> existing = findInternedLocked<Model>(key))
            return existing;
        AssetRef<Model> interned = internLoadedLocked<Model>(key, model);
        interned->setAnimationSet(internAnimationSetLocked(key, cpu));
        DE_LOG_INFO("AssetManager: cached model '{}' id={}", pathUtf8(path), interned->id);
        return interned;
    }

    AssetRef<AnimationSet> AssetManager::loadAnimationSet(const std::string& virtualPath)
    {
        const std::filesystem::path path = resolve(virtualPath);
        if (path.empty())
        {
            DE_LOG_ERROR("AssetManager: animation set source not found '{}'", virtualPath);
            return {};
        }
        const std::string key     = ImageCache::normalizePath(path);
        const std::string animKey = key + "#anims";
        if (AssetRef<AnimationSet> existing = tryGetInterned<AnimationSet>(animKey))
            return existing;

        GltfCpuModel cpu;
        if (!parseGltfFile(path, cpu))
            return {};
        if (cpu.skeleton.joints.empty() && cpu.clips.empty())
        {
            DE_LOG_TRACE("AssetManager: no skeleton or clips in '{}'", virtualPath);
            return {};
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        AssetRef<AnimationSet> set = internAnimationSetLocked(key, cpu);
        if (AssetRef<Model> model = findInternedLocked<Model>(key, InternLookup::KeepStale))
        {
            if (!model->animationSet())
                model->setAnimationSet(set);
        }
        return set;
    }

    AssetRef<AnimGraphDef> AssetManager::loadAnimGraph(const std::string& virtualPath)
    {
        const std::filesystem::path path = resolve(virtualPath);
        if (path.empty())
        {
            DE_LOG_ERROR("AssetManager: anim graph not found '{}'", virtualPath);
            return {};
        }
        return loadAnimGraphFile(path);
    }

    AssetRef<AnimGraphDef> AssetManager::loadAnimGraphFile(const std::filesystem::path& absPath)
    {
        std::error_code ec;
        if (absPath.empty() || !std::filesystem::is_regular_file(absPath, ec) || ec)
        {
            DE_LOG_ERROR("AssetManager: anim graph file not found '{}'", pathUtf8(absPath));
            return {};
        }
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(absPath, ec);
        const std::filesystem::path path      = ec ? absPath : canonical;
        const std::string           key       = ImageCache::normalizePath(path);
        if (AssetRef<AnimGraphDef> existing = tryGetInterned<AnimGraphDef>(key))
            return existing;

        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            DE_LOG_ERROR("AssetManager: cannot open anim graph '{}'", pathUtf8(path));
            return {};
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();

        std::string modelPath;
        if (!peekAnimGraphModelPath(text.c_str(), modelPath))
        {
            DE_LOG_ERROR("AssetManager: anim graph '{}' missing model path", pathUtf8(path));
            return {};
        }

        AssetRef<AnimationSet> set = loadAnimationSet(modelPath);
        if (!set)
        {
            const std::string localVirt = virtualPathFromAbsolute(path);
            if (!localVirt.empty())
            {
                std::filesystem::path gltfVirt(localVirt);
                gltfVirt.replace_extension(".gltf");
                set = loadAnimationSet(gltfVirt.generic_string());
                if (!set)
                {
                    gltfVirt.replace_extension(".glb");
                    set = loadAnimationSet(gltfVirt.generic_string());
                }
            }
        }
        if (!set)
        {
            DE_LOG_ERROR("AssetManager: anim graph '{}' could not load model '{}'", pathUtf8(path), modelPath);
            return {};
        }

        auto graph = std::make_shared<AnimGraphDef>();
        if (!parseAnimGraphJson(text.c_str(), *set, *graph))
            return {};
        graph->animSet = set;

        std::lock_guard<std::mutex> lock(m_mutex);
        if (AssetRef<AnimGraphDef> existing = findInternedLocked<AnimGraphDef>(key))
            return existing;
        AssetRef<AnimGraphDef> interned = internLoadedLocked<AnimGraphDef>(key, graph);
        DE_LOG_INFO("AssetManager: cached AnimGraph '{}' id={}", pathUtf8(path), interned->id);
        return interned;
    }

    AssetRef<AnimGraphDef> AssetManager::tryLoadAnimGraphForModel(const std::string& gltfVirtualPath)
    {
        std::filesystem::path vp(gltfVirtualPath);
        vp.replace_extension(".anim.json");
        const std::string jsonPath = vp.generic_string();
        if (resolve(jsonPath).empty())
            return {};
        return loadAnimGraph(jsonPath);
    }

    AssetRef<HsmGraphDef> AssetManager::tryLoadHsmGraph(const std::string& virtualPath)
    {
        if (resolve(virtualPath).empty())
            return {};
        return loadHsmGraph(virtualPath);
    }

    AssetRef<HsmGraphDef> AssetManager::loadHsmGraph(const std::string& virtualPath)
    {
        const std::filesystem::path path = resolve(virtualPath);
        if (path.empty())
        {
            DE_LOG_ERROR("AssetManager: HSM graph not found '{}'", virtualPath);
            return {};
        }
        AssetRef<HsmGraphDef> graph = loadHsmGraphFile(path);
        if (graph && graph->sourcePath.empty())
            graph->sourcePath = virtualPath;
        return graph;
    }

    AssetRef<HsmGraphDef> AssetManager::loadHsmGraphFile(const std::filesystem::path& absPath)
    {
        std::error_code ec;
        if (absPath.empty() || !std::filesystem::is_regular_file(absPath, ec) || ec)
        {
            DE_LOG_ERROR("AssetManager: HSM graph file not found '{}'", pathUtf8(absPath));
            return {};
        }
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(absPath, ec);
        const std::filesystem::path path      = ec ? absPath : canonical;
        const std::string           key       = ImageCache::normalizePath(path);
        if (AssetRef<HsmGraphDef> existing = tryGetInterned<HsmGraphDef>(key))
            return existing;

        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            DE_LOG_ERROR("AssetManager: cannot open HSM graph '{}'", pathUtf8(path));
            return {};
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();

        auto graph = std::make_shared<HsmGraphDef>();
        if (!parseHsmGraphJson(text.c_str(), *graph))
            return {};
        graph->sourcePath = path.generic_string();

        std::lock_guard<std::mutex> lock(m_mutex);
        if (AssetRef<HsmGraphDef> existing = findInternedLocked<HsmGraphDef>(key))
            return existing;
        AssetRef<HsmGraphDef> interned = internLoadedLocked<HsmGraphDef>(key, graph);
        DE_LOG_INFO("AssetManager: cached HsmGraph '{}' id={}", pathUtf8(path), interned->id);
        return interned;
    }

    AssetRef<DialogueGraphDef> AssetManager::tryLoadDialogueGraph(const std::string& virtualPath)
    {
        if (resolve(virtualPath).empty())
            return {};
        return loadDialogueGraph(virtualPath);
    }

    AssetRef<DialogueGraphDef> AssetManager::loadDialogueGraph(const std::string& virtualPath)
    {
        const std::filesystem::path path = resolve(virtualPath);
        if (path.empty())
        {
            DE_LOG_ERROR(LogCategory::AI, "AssetManager: dialogue graph not found '{}'", virtualPath);
            return {};
        }
        AssetRef<DialogueGraphDef> graph = loadDialogueGraphFile(path);
        if (graph && graph->sourcePath.empty())
            graph->sourcePath = virtualPath;
        return graph;
    }

    AssetRef<DialogueGraphDef> AssetManager::loadDialogueGraphFile(const std::filesystem::path& absPath)
    {
        std::error_code ec;
        if (absPath.empty() || !std::filesystem::is_regular_file(absPath, ec) || ec)
        {
            DE_LOG_ERROR(LogCategory::AI, "AssetManager: dialogue graph file not found '{}'", pathUtf8(absPath));
            return {};
        }
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(absPath, ec);
        const std::filesystem::path path      = ec ? absPath : canonical;
        const std::string           key       = ImageCache::normalizePath(path);
        if (AssetRef<DialogueGraphDef> existing = tryGetInterned<DialogueGraphDef>(key))
            return existing;

        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            DE_LOG_ERROR(LogCategory::AI, "AssetManager: cannot open dialogue graph '{}'", pathUtf8(path));
            return {};
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();

        auto graph = std::make_shared<DialogueGraphDef>();
        if (!parseDialogueGraph(text, *graph))
            return {};
        graph->sourcePath = path.generic_string();

        std::lock_guard<std::mutex> lock(m_mutex);
        if (AssetRef<DialogueGraphDef> existing = findInternedLocked<DialogueGraphDef>(key))
            return existing;
        AssetRef<DialogueGraphDef> interned = internLoadedLocked<DialogueGraphDef>(key, graph);
        DE_LOG_INFO(LogCategory::AI, "AssetManager: cached DialogueGraph '{}' id={}", pathUtf8(path), static_cast<const Asset&>(*interned).id);
        return interned;
    }

    AssetRef<Image> AssetManager::missingImage()
    {
        static constexpr const char* kKey = "missing:image";
        if (AssetRef<Image> existing = tryGetInterned<Image>(kKey, InternLookup::KeepStale))
            return existing;
        AssetRef<Image> decoded = m_images.decodeOnce(kKey,
                                                      []() -> AssetRef<Image> {
                                                          const std::vector<uint8_t> rgba = makeMissingTexturePixels();
                                                          auto img = std::make_shared<Image>();
                                                          if (!img->createFromRGBA(rgba.data(), kMissingTextureSize, kMissingTextureSize, kMissingTextureSize * 4))
                                                              return {};
                                                          return img;
                                                      });
        return internDecodedImage(kKey, decoded);
    }

    AssetRef<Model> AssetManager::missingModel()
    {
        static constexpr const char* kKey = "missing:model";
        if (AssetRef<Model> existing = tryGetInterned<Model>(kKey))
            return existing;
        GltfCpuModel cpu;
        makeMissingModelCpu(cpu);
        auto model = std::make_shared<Model>();
        if (!model->createFromParsed(*this, cpu, std::filesystem::path(kKey)))
            return {};
        std::lock_guard<std::mutex> lock(m_mutex);
        return internLoadedLocked<Model>(kKey, model);
    }

    AssetRef<Audio::SoundClip> AssetManager::silentClip()
    {
        static constexpr const char* kKey = "missing:audio";
        if (AssetRef<Audio::SoundClip> existing = findAudio(kKey))
            return existing;
        auto clip = std::make_shared<Audio::SoundClip>();
        if (!clip->createTone(440.0f, kMissingAudioSeconds, 0.0f))
            return {};
        clip->setKey(kKey);
        return internSoundClip(std::move(clip), kKey);
    }

    AssetRef<Image> AssetManager::loadImageOrFallback(const std::string& virtualPath)
    {
        if (!resolve(virtualPath).empty())
        {
            if (AssetRef<Image> img = loadImage(virtualPath); img && img->valid())
                return img;
        }
        reportMissingContent(MissingContentKind::Texture, virtualPath);
        return missingImage();
    }

    AssetRef<Model> AssetManager::loadModelOrFallback(const std::string& virtualPath)
    {
        if (!resolve(virtualPath).empty())
        {
            if (AssetRef<Model> model = loadModel(virtualPath); model && model->valid())
                return model;
        }
        reportMissingContent(MissingContentKind::Model, virtualPath);
        return missingModel();
    }

    AssetRef<Audio::SoundClip> AssetManager::loadAudioOrFallback(const std::string& virtualPath)
    {
        if (!resolve(virtualPath).empty())
        {
            if (AssetRef<Audio::SoundClip> clip = loadAudio(virtualPath); clip && clip->valid())
                return clip;
        }
        reportMissingContent(MissingContentKind::Audio, virtualPath);
        return silentClip();
    }
