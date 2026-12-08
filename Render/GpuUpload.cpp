#include "Render/GpuUpload.h"
#include "Assets/AssetManager.h"
#include "Assets/Image.h"
#include "Assets/Model.h"
#include "Render/GpuIbl.h"
#include "Render/GpuResourceCache.h"
#include "Render/IblBake.h"
#include "Render/Renderer.h"
#include "Core/Log.h"

#include <memory>

namespace Dark
{

    std::shared_ptr<Texture2D> loadAndUploadTexture(Renderer& renderer, AssetManager& assets, const std::string& virtualPath)
    {
        AssetRef<Image> img = assets.loadImage(virtualPath);
        if (!img || !img->valid())
            return {};
        if (!renderer.gpuResources().ensureTexture(img, Color::TextureUsage::Hud))
            return {};
        return renderer.gpuResources().texture(img->id);
    }

    namespace
    {
        constexpr const char* kMissingHudImageKey = "missing:image:hud";

        // A Hud copy of the checker with its own asset id. GpuResourceCache keeps the first
        // TextureUsage per image id; a Hud upload of missingImage() would take the slot that a
        // missing albedo needs, and ensureMaterial then drops that model.
        AssetRef<Image> missingHudImage(AssetManager& assets)
        {
            const AssetRef<Image> src = assets.missingImage();
            if (!src || !src->valid() || !src->pixels() || src->format() != ImageFormat::RGBA8)
                return {};
            auto copy = std::make_shared<Image>();
            if (!copy->createFromRGBA(src->pixels(), src->width(), src->height(), src->rowPitchBytes()))
                return {};
            return assets.internImage(std::move(copy), kMissingHudImageKey);
        }
    }

    std::shared_ptr<Texture2D> loadAndUploadTextureOrFallback(Renderer& renderer, AssetManager& assets, const std::string& virtualPath)
    {
        AssetRef<Image> img = assets.loadImageOrFallback(virtualPath);
        if (!img || !img->valid())
            return {};
        if (img == assets.missingImage())
        {
            img = missingHudImage(assets);
            if (!img || !img->valid())
                return {};
        }
        if (!renderer.gpuResources().ensureTexture(img, Color::TextureUsage::Hud))
            return {};
        return renderer.gpuResources().texture(img->id);
    }

    AssetRef<Model> loadAndUploadModel(Renderer& renderer, AssetManager& assets, const std::string& virtualPath)
    {
        AssetRef<Model> model = assets.loadModel(virtualPath);
        if (!model || !model->valid())
            return {};
        if (!renderer.gpuResources().ensureModel(model))
            return {};
        return model;
    }

    AssetRef<Model> loadAndUploadModelOrFallback(Renderer& renderer, AssetManager& assets, const std::string& virtualPath)
    {
        AssetRef<Model> model = assets.loadModelOrFallback(virtualPath);
        if (!model || !model->valid())
            return {};
        if (!renderer.gpuResources().ensureModel(model))
            return {};
        return model;
    }

    AssetRef<Model> loadAndUploadModelFile(Renderer& renderer, AssetManager& assets, const std::filesystem::path& absPath)
    {
        AssetRef<Model> model = assets.loadModelFile(absPath);
        if (!model || !model->valid())
            return {};
        if (!renderer.gpuResources().ensureModel(model))
            return {};
        return model;
    }

    AssetRef<Model> registerAndUploadModel(Renderer& renderer, AssetManager& assets, AssetRef<Model> model, const std::string& cacheKey)
    {
        if (!model || !model->valid())
            return {};
        if (model->id == NULL_ASSET && assets.registerAsset(model, cacheKey) == NULL_ASSET)
        {
            DE_LOG_ERROR(LogCategory::Render, "registerAndUploadModel: registerAsset failed");
            return {};
        }
        if (!renderer.gpuResources().ensureModel(model))
            return {};
        return model;
    }

    AssetRef<Model> internAndUploadProceduralModel(Renderer& renderer, AssetManager& assets, MeshData mesh, AssetRef<Material> material, const std::string& cacheKey)
    {
        AssetRef<Model> model = internProceduralModel(assets, std::move(mesh), std::move(material), cacheKey);
        if (!model)
            return {};
        if (!renderer.gpuResources().ensureModel(model))
            return {};
        return model;
    }

    namespace
    {
        void bindDummyIbl(Renderer& renderer)
        {
            renderer.setIblSrvs(renderer.iblDummyCubeCpu(), renderer.iblDummyCubeCpu(), renderer.iblDummyLutCpu());
            renderer.gpuResources().retainBoundIbl({});
        }
    } // namespace

    bool loadAndBakeIbl(Renderer& renderer, AssetManager& assets, IblSettings& ibl, AssetID& imageId)
    {
        imageId     = NULL_ASSET;
        ibl.enabled = false;

        if (ibl.virtualPath.empty())
        {
            bindDummyIbl(renderer);
            return false;
        }
        if (!renderer.hasSceneBuffers())
            return false;

        AssetRef<Image> img = assets.loadImage(ibl.virtualPath);
        if (!img || !img->valid() || img->format() != ImageFormat::RGBA32F)
        {
            DE_LOG_ERROR(LogCategory::Render, "Ibl: failed to load '{}' — using ambient", ibl.virtualPath);
            if (ibl.virtualPath != kDefaultIblVirtualPath)
            {
                bindDummyIbl(renderer);
                return false;
            }

            static bool loggedFallback = false;
            if (!loggedFallback)
            {
                DE_LOG_INFO(LogCategory::Render, "Ibl: using in-memory studio gradient fallback");
                loggedFallback = true;
            }
            auto generated = std::make_shared<Image>();
            if (!IblBake::fillStudioGradient(*generated, 128, 64))
            {
                bindDummyIbl(renderer);
                return false;
            }
            img = assets.internImage(generated, std::string(kDefaultIblVirtualPath) + "#generated");
            if (!img || !img->valid())
            {
                bindDummyIbl(renderer);
                return false;
            }
        }

        if (!renderer.gpuResources().ensureIbl(img))
        {
            bindDummyIbl(renderer);
            return false;
        }

        GpuIbl* gpuIbl = renderer.gpuResources().ibl(img->id);
        if (!gpuIbl || !gpuIbl->isReady())
        {
            bindDummyIbl(renderer);
            return false;
        }

        renderer.ensureIblBrdfLut();
        renderer.setIblSrvs(gpuIbl->irradianceCpu(), gpuIbl->prefilterCpu(), renderer.iblBrdfLutCpu());
        renderer.gpuResources().retainBoundIbl(img);
        imageId     = img->id;
        ibl.enabled = true;
        return true;
    }

    bool iblGpuReady(const GpuResourceCache& gpu, AssetID imageId)
    {
        const GpuIbl* ibl = gpu.ibl(imageId);
        return ibl && ibl->isReady();
    }

} // namespace Dark
