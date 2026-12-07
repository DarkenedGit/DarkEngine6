#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <gtest/gtest.h>

#include "Core/Log.h"
#include "ECS/World.h"
#include "Render/FrameComposer.h"
#include "Render/FrameFeatures.h"
#include "Render/LightingInputs.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderer.h"
#include "Render/ShadowFeature.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

// registerCoreFeatures: the GBuffer, Decals, Gtao, Ssr, Lighting, LocalVolumes, SsrCapture, Translucent,
// Post and Overlay entries and the game slot as render features declared on a host list from a
// SceneRenderer without pipelines.

using namespace Dark;

namespace
{
    std::vector<std::string> g_errors;
    void                     captureErrors(LogLevel level, LogCategory, const char* message)
    {
        if (level == LogLevel::Error)
            g_errors.emplace_back(message);
    }
    struct ErrorCapture
    {
        ErrorCapture()
        {
            g_errors.clear();
            Log::addCapture(&captureErrors);
        }
        ~ErrorCapture()
        {
            Log::removeCapture(&captureErrors);
        }
    };

    Rg::TextureDesc absDesc(uint32_t format)
    {
        Rg::TextureDesc d;
        d.sizeMode = Rg::SizeMode::Absolute;
        d.width    = 1280;
        d.height   = 720;
        d.format   = format;
        return d;
    }

    // Registry order: stage, then registration.
    constexpr PassId kCore[] = { PassId::GBuffer,      PassId::Decals,     PassId::Gtao,        PassId::Ssr,  PassId::Lighting,
                                 PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post, PassId::Overlay };

    bool isCore(PassId id)
    {
        return std::find(std::begin(kCore), std::end(kCore), id) != std::end(kCore);
    }

    std::vector<PassId> ids(std::initializer_list<PassId> l)
    {
        return std::vector<PassId>(l);
    }

    // A registered and created core bundle with every frame input set.
    struct Bundle
    {
        SceneRenderer                         scene;
        RenderFeatureRegistry                 registry;
        Renderer                              renderer{ RendererTestDevice{} };
        World                                 world;
        Camera3D                              camera;
        GtaoSettings                          gtao;
        SsrSettings                           ssr;
        DeferredResolveInput                  resolve;
        DebugTileRequest                      tiles;
        TonemapSettings                       post;
        Math::Matrix4f                        viewProj;
        AutoExposureState                     exposureState;
        AutoExposureResult                    exposureResult;
        AutoExposureSettings                  exposureSettings;
        CoreAutoExposure                      exposure;
        int                                   gbufferRuns     = 0;
        int                                   translucentRuns = 0;
        int                                   beforeRuns      = 0;
        int                                   beforePostRuns  = 0;
        std::function<void(Rg::PassContext&, const WorldDrawContext&)> gbufferDraw     = [this](Rg::PassContext&, const WorldDrawContext&) { ++gbufferRuns; };
        std::function<void(Rg::PassContext&, const WorldDrawContext&)> translucentDraw = [this](Rg::PassContext&, const WorldDrawContext&) { ++translucentRuns; };
        std::function<void(Rg::PassContext&)> beforeCapture   = [this](Rg::PassContext&) { ++beforeRuns; };
        std::function<void(Rg::PassContext&)> beforePostDraw  = [this](Rg::PassContext&) { ++beforePostRuns; };

        Bundle()
        {
            registerCoreFeatures(registry, scene);
            FeatureCreateInfo info;
            info.renderer = &renderer;
            created       = registry.createAll(info);
            exposure.state       = &exposureState;
            exposure.result      = &exposureResult;
            exposure.settings    = &exposureSettings;
            exposure.envExposure = 2.0f;
            exposure.dt          = 1.0f / 60.0f;
        }
        CoreFrameInputs inputs()
        {
            CoreFrameInputs in;
            in.world                = &world;
            in.camera               = &camera;
            in.gtao                 = &gtao;
            in.ssr                  = &ssr;
            in.resolve              = &resolve;
            in.gbuffer              = CoreDrawHook::of(gbufferDraw);
            in.translucent          = CoreDrawHook::of(translucentDraw);
            in.beforeSsrCapture     = CorePassHook::of(beforeCapture);
            in.beforeSsrCaptureName = "SsrCapture.Test";
            in.debugTiles           = &tiles;
            in.post                 = &post;
            in.viewProj             = &viewProj;
            in.autoExposure         = &exposure;
            in.beforePost           = CorePassHook::of(beforePostDraw);
            in.beforePostName       = "Post.Test";
            return in;
        }
        bool created = false;
    };

    // The compiled Sandbox order of the core entries. Every other list entry is an opaque host pass.
    // `imports`: the list resources are imported (otherwise the scene-target passes log and skip).
    std::vector<PassId> coreOrder(const RenderFeatureRegistry& registry, Rg::RenderGraph& graph, FeatureFrame& features, bool imports = true)
    {
        uint32_t           count = 0;
        const FeaturePass* list  = sandboxFeatures(count);
        graph.beginFrame(1280, 720);
        features.begin(list, count);
        for (uint32_t r = 0; imports && r < kRenderResourceCount; ++r)
        {
            const auto res    = static_cast<RenderResource>(r);
            Rg::Layout layout = Rg::Layout::ShaderResource;
            if (res == RenderResource::Swap || res == RenderResource::Hdr)
                layout = Rg::Layout::RenderTarget;
            features.importResource(graph, res, reinterpret_cast<ID3D12Resource*>(static_cast<uintptr_t>(0x100 + r * 0x10)), absDesc(res == RenderResource::Depth ? 40 : 10), layout);
        }
        for (uint32_t i = 0; i < count; ++i)
            if (!isCore(list[i].id) && list[i].id != PassId::Game)
                features.set(list[i].id, [](Rg::PassContext&) {});
        registry.declare(features, FrameView{});
        std::vector<PassId> out;
        if (!features.compileFrame(graph, "test"))
            return out;
        for (PassId id : features.compiledOrder())
            if (isCore(id) && (out.empty() || out.back() != id))
                out.push_back(id);
        return out;
    }

    bool hasPass(const Rg::RenderGraph& graph, const char* name)
    {
        for (uint32_t p = 0; p < graph.passCount(); ++p)
            if (std::string(graph.passName(p)) == name)
                return true;
        return false;
    }

    size_t errorsWith(const char* text)
    {
        return static_cast<size_t>(std::count_if(g_errors.begin(), g_errors.end(), [text](const std::string& e) { return e.find(text) != std::string::npos; }));
    }

    // An imported HDR-sized texture for importTracked (it reads only the description).
    struct StubTexture final : public ID3D12Resource
    {
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override
        {
            if (ppv)
                *ppv = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override
        {
            return 1;
        }
        ULONG STDMETHODCALLTYPE Release() override
        {
            return 1;
        }
        HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override
        {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override
        {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override
        {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE SetName(LPCWSTR) override
        {
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void** ppv) override
        {
            if (ppv)
                *ppv = nullptr;
            return E_NOINTERFACE;
        }
        HRESULT STDMETHODCALLTYPE Map(UINT, const D3D12_RANGE*, void**) override
        {
            return E_NOTIMPL;
        }
        void STDMETHODCALLTYPE                Unmap(UINT, const D3D12_RANGE*) override {}
        D3D12_RESOURCE_DESC STDMETHODCALLTYPE GetDesc() override
        {
            D3D12_RESOURCE_DESC d{};
            d.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width            = 1280;
            d.Height           = 720;
            d.DepthOrArraySize = 1;
            d.MipLevels        = 1;
            d.Format           = DXGI_FORMAT_R16G16B16A16_FLOAT;
            d.SampleDesc.Count = 1;
            return d;
        }
        D3D12_GPU_VIRTUAL_ADDRESS STDMETHODCALLTYPE GetGPUVirtualAddress() override
        {
            return 0;
        }
        HRESULT STDMETHODCALLTYPE WriteToSubresource(UINT, const D3D12_BOX*, const void*, UINT, UINT) override
        {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE ReadFromSubresource(void*, UINT, UINT, UINT, const D3D12_BOX*) override
        {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE GetHeapProperties(D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS*) override
        {
            return E_NOTIMPL;
        }
    };

    // A host's declared passes ahead of Post (the echo shape): one pass reading the copy, Depth and
    // Attrib and rewriting HDR.
    struct DeclaredPost
    {
        int               calls = 0;
        CorePostInputs    seen;
        Rg::TextureHandle operator()(FeatureBuilder& b, const CorePostInputs& in)
        {
            ++calls;
            seen                  = in;
            Rg::TextureHandle out = in.hdr;
            b.graph().addPass<Rg::NoData>(
                "Post.Declared",
                [&](Rg::PassBuilder& pb, Rg::NoData&)
                {
                    pb.read(in.copy, Rg::Use::PixelSrv);
                    pb.read(in.depth, Rg::Use::PixelSrv);
                    pb.read(in.attrib, Rg::Use::PixelSrv);
                    out = pb.readWrite(in.hdr, Rg::Use::RenderTarget);
                },
                [](Rg::PassContext&, const Rg::NoData&) {});
            return out;
        }
    };

    uint32_t passIndex(const Rg::RenderGraph& graph, const char* name)
    {
        for (uint32_t p = 0; p < graph.passCount(); ++p)
            if (std::string(graph.passName(p)) == name)
                return p;
        return Rg::kNoPass;
    }

    std::vector<std::string> missingInputs()
    {
        std::vector<std::string> out;
        const std::string        prefix = "SceneRenderer: ";
        for (const std::string& e : g_errors)
        {
            const size_t at = e.find(" is missing a frame input");
            if (at != std::string::npos)
                out.push_back(e.substr(prefix.size(), at - prefix.size()));
        }
        return out;
    }
} // namespace

TEST(SceneRendererCoreFeatures, RegistersTheTenEntriesAndTheGameSlotByStage)
{
    SceneRenderer         scene;
    RenderFeatureRegistry registry;
    registerCoreFeatures(registry, scene);
    ASSERT_EQ(registry.count(), 11u);
    const PassId       passes[] = { PassId::GBuffer,    PassId::Decals,      PassId::Gtao, PassId::Ssr,  PassId::Lighting, PassId::LocalVolumes,
                                    PassId::SsrCapture, PassId::Translucent, PassId::Game, PassId::Post, PassId::Overlay };
    const FeatureStage stages[] = { FeatureStage::GBuffer,     FeatureStage::PostGBuffer, FeatureStage::PostGBuffer, FeatureStage::PostGBuffer, FeatureStage::Lighting, FeatureStage::Lighting,
                                    FeatureStage::Transparent, FeatureStage::Transparent, FeatureStage::Transparent, FeatureStage::Post,        FeatureStage::Overlay };
    for (uint32_t i = 0; i < 11; ++i)
    {
        EXPECT_EQ(registry.feature(i)->pass(), passes[i]) << i;
        EXPECT_EQ(registry.feature(i)->stage(), stages[i]) << i;
        EXPECT_STREQ(registry.feature(i)->name(), passName(passes[i])) << i;
    }

    ErrorCapture errors;
    registerCoreFeatures(registry, scene);
    EXPECT_EQ(registry.count(), 11u);
    EXPECT_EQ(g_errors.size(), 11u);
}

TEST(SceneRendererCoreFeatures, CreateNeedsARenderer)
{
    ErrorCapture          errors;
    SceneRenderer         scene;
    RenderFeatureRegistry registry;
    registerCoreFeatures(registry, scene);
    EXPECT_FALSE(registry.createAll(FeatureCreateInfo{}));
    for (uint32_t i = 0; i < registry.count(); ++i)
        EXPECT_FALSE(registry.isCreated(i)) << i;

    Renderer          renderer(RendererTestDevice{});
    FeatureCreateInfo info;
    info.renderer = &renderer;
    EXPECT_TRUE(registry.createAll(info));
    for (uint32_t i = 0; i < registry.count(); ++i)
        EXPECT_TRUE(registry.isCreated(i)) << i;
}

TEST(SceneRendererCoreFeatures, DeclaredEntriesRunInListOrder)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    bundle.scene.setCoreFrame(bundle.inputs());

    Rg::RenderGraph graph;
    FeatureFrame    features;
    // Without the SSR pipelines SsrCapture is only the host's pass ahead of it; without the overlay
    // pipeline Overlay adds nothing.
    EXPECT_EQ(coreOrder(bundle.registry, graph, features),
              ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post }));
    EXPECT_TRUE(features.orderOk());
    EXPECT_TRUE(missingInputs().empty());
}

TEST(SceneRendererCoreFeatures, SkippedAutoExposureMeterLogsOnceWhenMeteringIsRequested)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    bundle.scene.setCoreFrame(bundle.inputs());

    // The test device has no auto-exposure pipeline, so it cannot meter. Auto mode still asks the Post
    // pass to meter, which is where the skip is logged (once); the host query itself never logs.
    ASSERT_EQ(bundle.exposureSettings.mode, ExposureMode::Auto);
    const auto skipLogs = [] { return std::count_if(g_errors.begin(), g_errors.end(), [](const std::string& e) { return e.find("metering skipped") != std::string::npos; }); };
    EXPECT_EQ(skipLogs(), 0);

    Rg::RenderGraph graph;
    FeatureFrame    features;
    coreOrder(bundle.registry, graph, features);
    EXPECT_EQ(skipLogs(), 1);
    coreOrder(bundle.registry, graph, features);
    EXPECT_EQ(skipLogs(), 1);

    // The environment exposure holds: nothing adapts without a meter.
    EXPECT_FLOAT_EQ(bundle.exposureResult.finalExposure, bundle.exposure.envExposure);
}

TEST(SceneRendererCoreFeatures, BeforePostCopyWithoutATargetSkipsOnlyTheHook)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    bundle.exposureSettings.mode = ExposureMode::Manual; // the test device cannot meter
    CoreFrameInputs in           = bundle.inputs();
    in.beforePostCopy            = { "Post.Echo.Copy", "DE.Echo.BeautyCopy", nullptr };
    bundle.scene.setCoreFrame(in);

    // The hook would sample a copy nobody wrote this frame: it is skipped (logged once), Post is not.
    Rg::RenderGraph graph;
    FeatureFrame    features;
    for (int frame = 0; frame < 2; ++frame)
    {
        const std::vector<PassId> order = coreOrder(bundle.registry, graph, features);
        EXPECT_NE(std::find(order.begin(), order.end(), PassId::Post), order.end());
        EXPECT_FALSE(hasPass(graph, "Post.Echo.Copy"));
        EXPECT_FALSE(hasPass(graph, "Post.Test"));
    }
    EXPECT_EQ(std::count_if(g_errors.begin(), g_errors.end(), [](const std::string& e) { return e.find("beforePost copy") != std::string::npos; }), 1);
}

TEST(SceneRendererCoreFeatures, DeclaredBeforePostPassesTakeTheCopyAndFeedPost)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    bundle.exposureSettings.mode = ExposureMode::Manual; // the test device cannot meter
    StubTexture     copyTarget;
    DeclaredPost    declared;
    CoreFrameInputs in  = bundle.inputs();
    in.beforePostCopy   = { "Post.Echo.Copy", "DE.Echo.BeautyCopy", &copyTarget };
    in.beforePostPasses = CorePassDeclare::of(declared);
    bundle.scene.setCoreFrame(in);

    Rg::RenderGraph           graph;
    FeatureFrame              features;
    const std::vector<PassId> order = coreOrder(bundle.registry, graph, features);
    EXPECT_NE(std::find(order.begin(), order.end(), PassId::Post), order.end());
    EXPECT_EQ(declared.calls, 1);
    EXPECT_TRUE(declared.seen.hdr.valid());
    EXPECT_TRUE(declared.seen.depth.valid());
    EXPECT_TRUE(declared.seen.attrib.valid());
    EXPECT_TRUE(declared.seen.copy.valid());
    // The declared passes replace the opaque hook; the copy is a declared pass ahead of them.
    EXPECT_FALSE(hasPass(graph, "Post.Test"));
    const uint32_t copy = passIndex(graph, "Post.Echo.Copy");
    const uint32_t pass = passIndex(graph, "Post.Declared");
    ASSERT_NE(copy, Rg::kNoPass);
    ASSERT_NE(pass, Rg::kNoPass);
    // Tonemap reads the HDR the declared pass wrote: it runs after it, from its render-target layout.
    const uint32_t tonemap = passIndex(graph, "Post.Tonemap");
    ASSERT_NE(tonemap, Rg::kNoPass);
    EXPECT_LT(graph.passOrder(copy), graph.passOrder(pass));
    EXPECT_LT(graph.passOrder(pass), graph.passOrder(tonemap));
    const uint16_t hdrRes       = graph.findResource("Hdr");
    bool           fromDeclared = false;
    for (const Rg::BarrierRec& br : graph.barriers())
        if (br.resource == hdrRes && br.pass == tonemap)
            fromDeclared = br.before.layout == Rg::Layout::RenderTarget;
    EXPECT_TRUE(fromDeclared);
    // The graph plans the copy's transition into the declared reader.
    const uint16_t copyRes   = graph.findResource("DE.Echo.BeautyCopy");
    bool           copyToSrv = false;
    for (const Rg::BarrierRec& br : graph.barriers())
        if (br.resource == copyRes && br.pass == pass)
            copyToSrv = !br.tracked && br.after.layout == Rg::Layout::ShaderResource;
    EXPECT_TRUE(copyToSrv);
}

TEST(SceneRendererCoreFeatures, DeclaredBeforePostPassesWithoutACopyTargetSkipOnlyThem)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    bundle.exposureSettings.mode = ExposureMode::Manual;
    DeclaredPost    declared;
    CoreFrameInputs in  = bundle.inputs();
    in.beforePostCopy   = { "Post.Echo.Copy", "DE.Echo.BeautyCopy", nullptr };
    in.beforePostPasses = CorePassDeclare::of(declared);
    bundle.scene.setCoreFrame(in);

    Rg::RenderGraph graph;
    FeatureFrame    features;
    for (int frame = 0; frame < 2; ++frame)
    {
        const std::vector<PassId> order = coreOrder(bundle.registry, graph, features);
        EXPECT_NE(std::find(order.begin(), order.end(), PassId::Post), order.end());
        EXPECT_FALSE(hasPass(graph, "Post.Echo.Copy"));
        EXPECT_FALSE(hasPass(graph, "Post.Declared"));
        EXPECT_FALSE(hasPass(graph, "Post.Test"));
    }
    EXPECT_EQ(declared.calls, 0);
    EXPECT_EQ(errorsWith("beforePost copy"), 1u);
}

TEST(SceneRendererCoreFeatures, HooksRunAtExecute)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    bundle.scene.setCoreFrame(bundle.inputs());

    // No scene targets: GBuffer and Translucent log and skip their draws; the pass ahead of the
    // capture still runs, by its own name.
    Rg::RenderGraph graph;
    FeatureFrame    features;
    (void)coreOrder(bundle.registry, graph, features, false);
    EXPECT_TRUE(hasPass(graph, "SsrCapture.Test"));
    EXPECT_TRUE(hasPass(graph, "Post.Test"));
    EXPECT_EQ(bundle.beforeRuns, 0);
    EXPECT_EQ(bundle.beforePostRuns, 0);
    ASSERT_TRUE(graph.execute());
    EXPECT_EQ(bundle.beforeRuns, 1);
    EXPECT_EQ(bundle.beforePostRuns, 1);
    EXPECT_EQ(bundle.gbufferRuns, 0);
    EXPECT_EQ(bundle.translucentRuns, 0);
}

TEST(SceneRendererCoreFeatures, UnnamedBeforeCaptureHookKeepsTheCapture)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    for (int frame = 0; frame < 2; ++frame)
    {
        g_errors.clear();
        CoreFrameInputs in      = bundle.inputs();
        in.beforeSsrCaptureName = nullptr;
        bundle.scene.setCoreFrame(in);
        Rg::RenderGraph graph;
        FeatureFrame    features;
        // Without the SSR pipelines the capture adds nothing: no empty stand-in, no hook pass.
        EXPECT_EQ(coreOrder(bundle.registry, graph, features),
                  ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::Translucent, PassId::Post }))
            << frame;
        EXPECT_TRUE(features.orderOk()) << frame;
        for (uint32_t p = 0; p < graph.passCount(); ++p)
            EXPECT_STRNE(graph.passName(p), "SsrCapture") << frame;
        EXPECT_TRUE(missingInputs().empty()) << frame;
        EXPECT_EQ(errorsWith("beforeSsrCapture hook has no name"), frame == 0 ? 1u : 0u) << frame;
    }
    EXPECT_EQ(bundle.beforeRuns, 0);
}

TEST(SceneRendererCoreFeatures, UnnamedBeforePostHookKeepsPost)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    for (int frame = 0; frame < 2; ++frame)
    {
        g_errors.clear();
        CoreFrameInputs in = bundle.inputs();
        in.beforePostName  = nullptr;
        bundle.scene.setCoreFrame(in);
        Rg::RenderGraph graph;
        FeatureFrame    features;
        EXPECT_EQ(coreOrder(bundle.registry, graph, features),
                  ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post }))
            << frame;
        EXPECT_TRUE(features.orderOk()) << frame;
        EXPECT_TRUE(hasPass(graph, "Post.Tonemap")) << frame;
        EXPECT_FALSE(hasPass(graph, "Post.Test")) << frame;
        EXPECT_TRUE(missingInputs().empty()) << frame;
        EXPECT_EQ(errorsWith("beforePost hook has no name"), frame == 0 ? 1u : 0u) << frame;
    }
    EXPECT_EQ(bundle.beforePostRuns, 0);
}

TEST(SceneRendererCoreFeatures, PostEntryRunsTheAutoExposureInput)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    // Without the metering pipeline the entry applies the artistic exposure: no sample, no correction,
    // the state kept for the frame the meter comes back.
    bundle.exposureState.ev = 0.75f;
    bundle.exposureResult   = { 0.5f, 0.25f, 9.0f };
    bundle.scene.setCoreFrame(bundle.inputs());
    Rg::RenderGraph graph;
    FeatureFrame    features;
    (void)coreOrder(bundle.registry, graph, features);
    EXPECT_EQ(bundle.exposureResult.measuredLuma, 0.0f);
    EXPECT_EQ(bundle.exposureResult.evCorrection, 0.0f);
    EXPECT_EQ(bundle.exposureResult.finalExposure, 2.0f);
    EXPECT_EQ(bundle.exposureState.ev, 0.75f);

    // Without the input the host's result is not touched.
    bundle.exposureResult = { 0.5f, 0.25f, 9.0f };
    CoreFrameInputs in    = bundle.inputs();
    in.autoExposure       = nullptr;
    bundle.scene.setCoreFrame(in);
    Rg::RenderGraph graph2;
    FeatureFrame    features2;
    (void)coreOrder(bundle.registry, graph2, features2);
    EXPECT_EQ(bundle.exposureResult.measuredLuma, 0.5f);
    EXPECT_EQ(bundle.exposureResult.finalExposure, 9.0f);
    EXPECT_TRUE(hasPass(graph2, "Post.Tonemap"));
}

TEST(SceneRendererCoreFeatures, MissingFrameInputsKeepEmptyEntriesAndLogOnce)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    const auto needInputs = ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::Translucent, PassId::Post });
    for (int frame = 0; frame < 2; ++frame)
    {
        g_errors.clear();
        Rg::RenderGraph graph;
        FeatureFrame    features;
        EXPECT_EQ(coreOrder(bundle.registry, graph, features), needInputs) << frame;
        EXPECT_TRUE(features.orderOk()) << frame;
        EXPECT_EQ(graph.passCount(), features.compiledOrder().size()) << frame;
        EXPECT_EQ(missingInputs().size(), frame == 0 ? needInputs.size() : 0u) << frame;
    }
}

TEST(SceneRendererCoreFeatures, EachEntryNeedsOnlyItsOwnInputs)
{
    struct Case
    {
        const char*              cleared;
        std::vector<std::string> missing;
    };
    const Case cases[] = {
        { "world", { "LocalVolumes" } },
        { "camera", { "Decals", "GTAO", "SSR", "LocalVolumes" } },
        { "gtao", { "GTAO" } },
        { "ssr", { "SSR" } },
        { "resolve", { "Decals", "Lighting", "LocalVolumes" } },
        { "gbuffer", { "GBuffer" } },
        { "translucent", { "Translucent" } },
        { "beforeSsrCaptureName", {} },
        { "beforeSsrCapture", {} },
        { "ssrEnv", {} },
        { "debugTiles", {} },
        { "post", { "Post" } },
        { "viewProj", { "Post" } },
        { "autoExposure", {} },
        { "beforePostName", {} },
        { "beforePost", {} },
    };
    for (const Case& c : cases)
    {
        ErrorCapture errors;
        Bundle       bundle;
        ASSERT_TRUE(bundle.created);
        CoreFrameInputs   in      = bundle.inputs();
        const std::string cleared = c.cleared;
        if (cleared == "world")
            in.world = nullptr;
        else if (cleared == "camera")
            in.camera = nullptr;
        else if (cleared == "gtao")
            in.gtao = nullptr;
        else if (cleared == "ssr")
            in.ssr = nullptr;
        else if (cleared == "resolve")
            in.resolve = nullptr;
        else if (cleared == "gbuffer")
            in.gbuffer = {};
        else if (cleared == "translucent")
            in.translucent = {};
        else if (cleared == "beforeSsrCaptureName")
            in.beforeSsrCaptureName = nullptr;
        else if (cleared == "beforeSsrCapture")
            in.beforeSsrCapture = {};
        else if (cleared == "debugTiles")
            in.debugTiles = nullptr;
        else if (cleared == "post")
            in.post = nullptr;
        else if (cleared == "viewProj")
            in.viewProj = nullptr;
        else if (cleared == "autoExposure")
            in.autoExposure = nullptr;
        else if (cleared == "beforePostName")
            in.beforePostName = nullptr;
        else if (cleared == "beforePost")
            in.beforePost = {};
        bundle.scene.setCoreFrame(in);

        Rg::RenderGraph     graph;
        FeatureFrame        features;
        std::vector<PassId> expected =
            ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post });
        // Without the SSR pipelines, SsrCapture has a pass only for the hook (or its empty pass).
        if (cleared == "beforeSsrCapture" || cleared == "beforeSsrCaptureName")
            expected.erase(std::find(expected.begin(), expected.end(), PassId::SsrCapture));
        EXPECT_EQ(coreOrder(bundle.registry, graph, features), expected) << c.cleared;
        EXPECT_EQ(missingInputs(), c.missing) << c.cleared;
        // An absent optional input never drops the core pass; only a required one leaves the empty pass.
        const bool required = cleared == "post" || cleared == "viewProj";
        EXPECT_EQ(hasPass(graph, "Post.Tonemap"), !required) << c.cleared;
        EXPECT_EQ(hasPass(graph, "Post"), required) << c.cleared;
        EXPECT_EQ(hasPass(graph, "Post.Test"), !required && cleared != "beforePost" && cleared != "beforePostName") << c.cleared;
    }
}

TEST(SceneRendererCoreFeatures, RegisterShadowFeatureBindsTheSceneMaps)
{
    SceneRenderer scene;
    ShadowFeature feature;
    registerShadowFeature(scene, feature);
    ASSERT_EQ(scene.features().count(), 3u);
    EXPECT_EQ(scene.features().feature(0), &feature.cull());
    EXPECT_EQ(scene.features().feature(1), &feature.directional());
    EXPECT_EQ(scene.features().feature(2), &feature.local());
    EXPECT_NE(feature.skinnedShadowPipeline(), nullptr);
    EXPECT_NE(feature.skinRing(), nullptr);
    // The scene's (uncreated) maps: the debug toggle reaches both, and there is no depth view.
    feature.setDebugEnabled(false);
    EXPECT_FALSE(feature.shadowMaps().debugEnabled());
    EXPECT_FALSE(feature.localShadowMaps().debugEnabled());
    int views = 0;
    feature.forEachDepthView([&views](const Math::Matrix4f&, const Frustum3f&) { ++views; });
    EXPECT_EQ(views, 0);
}

TEST(SceneRendererCoreFeatures, DrawHookPassesTheWorldDrawsThrough)
{
    MeshPipeline            mesh;
    MeshPipeline            meshTransparent;
    SkinnedMeshPipeline     skinned;
    SkinnedMeshPipeline     skinnedTransparent;
    SkinningUploadRing      ring;
    const WorldDrawContext  draws{ mesh, meshTransparent, skinned, skinnedTransparent, ring };
    const WorldDrawContext* seen  = nullptr;
    int                     calls = 0;
    auto                    draw  = [&](Rg::PassContext&, const WorldDrawContext& d)
    {
        seen = &d;
        ++calls;
    };
    const CoreDrawHook hook = CoreDrawHook::of(draw);
    ASSERT_NE(hook.fn, nullptr);
    struct Data
    {
        Rg::TextureHandle out;
    };
    Rg::RenderGraph graph;
    graph.beginFrame(4, 4);
    const Rg::TextureHandle back = graph.importBackBuffer(reinterpret_cast<ID3D12Resource*>(static_cast<uintptr_t>(0xB0)), 4, 4, DXGI_FORMAT_B8G8R8A8_UNORM);
    graph.addPass<Data>("Hook.Test", [&](Rg::PassBuilder& b, Data& d) { d.out = b.write(back); }, [&](Rg::PassContext& c, const Data&) { hook(c, draws); });
    ASSERT_TRUE(graph.compile());
    ASSERT_TRUE(graph.execute());
    EXPECT_EQ(calls, 1);
    ASSERT_EQ(seen, &draws);
    EXPECT_EQ(&seen->mesh, &mesh);
    EXPECT_EQ(&seen->skinRing, &ring);
}

namespace
{
    // A game feature that adds one opaque pass named `passName` (none when null) and records the
    // world draws it was handed.
    struct FakeGameFeature final : IGameFeature
    {
        explicit FakeGameFeature(const char* n) :
            passName(n)
        {
        }
        void addPasses(FeatureBuilder& b, Renderer& renderer, const WorldDrawContext& draws) override
        {
            ++calls;
            sawRenderer = &renderer;
            mesh        = &draws.mesh;
            ring        = &draws.skinRing;
            seenId      = b.id();
            if (passName)
                b.opaque(passName, {}, { RenderResource::Hdr }, [](Rg::PassContext&) {});
        }
        const char*               passName;
        int                       calls       = 0;
        const Renderer*           sawRenderer = nullptr;
        const MeshPipeline*       mesh        = nullptr;
        const SkinningUploadRing* ring        = nullptr;
        PassId                    seenId      = PassId::Count;
    };

    // Graph pass names in compiled order.
    std::vector<std::string> compiledNames(const Rg::RenderGraph& graph)
    {
        std::vector<std::string> out;
        for (const uint32_t p : graph.order())
            out.emplace_back(graph.passName(p));
        return out;
    }

    bool inside(const void* p, const SceneRenderer& scene)
    {
        const char* const base = reinterpret_cast<const char*>(&scene);
        return reinterpret_cast<const char*>(p) >= base && reinterpret_cast<const char*>(p) < base + sizeof(SceneRenderer);
    }
} // namespace

TEST(SceneRendererCoreFeatures, EmptyGameSlotAddsNoPassAndKeepsEveryCoreEntry)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    // The test device cannot meter, and a requested meter logs; these tests assert a clean log.
    bundle.exposureSettings.mode = ExposureMode::Manual;
    bundle.scene.setCoreFrame(bundle.inputs());

    Rg::RenderGraph graph;
    FeatureFrame    features;
    EXPECT_EQ(coreOrder(bundle.registry, graph, features),
              ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post }));
    EXPECT_TRUE(features.orderOk());
    const std::vector<PassId>& order = features.compiledOrder();
    EXPECT_EQ(std::find(order.begin(), order.end(), PassId::Game), order.end());
    EXPECT_TRUE(hasPass(graph, "Translucent"));
    EXPECT_TRUE(missingInputs().empty());
    EXPECT_TRUE(g_errors.empty());

    // Missing frame inputs do not give the slot a placeholder pass either.
    bundle.scene.setCoreFrame(CoreFrameInputs{});
    (void)coreOrder(bundle.registry, graph, features);
    for (const PassId id : features.compiledOrder())
        EXPECT_NE(id, PassId::Game);
    for (const std::string& entry : missingInputs())
        EXPECT_NE(entry, "Game");
}

TEST(SceneRendererCoreFeatures, GameFeaturesRunInTheSlotInTheOrderAdded)
{
    ErrorCapture    errors;
    Bundle          bundle;
    FakeGameFeature first("Game.First");
    FakeGameFeature idle(nullptr);
    FakeGameFeature second("Game.Second");
    ASSERT_TRUE(bundle.created);
    // The test device cannot meter, and a requested meter logs; these tests assert a clean log.
    bundle.exposureSettings.mode = ExposureMode::Manual;
    ASSERT_TRUE(bundle.scene.addGameFeature(&first));
    ASSERT_TRUE(bundle.scene.addGameFeature(&idle));
    ASSERT_TRUE(bundle.scene.addGameFeature(&second));
    bundle.scene.setCoreFrame(bundle.inputs());

    Rg::RenderGraph graph;
    FeatureFrame    features;
    EXPECT_EQ(coreOrder(bundle.registry, graph, features),
              ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post }));
    EXPECT_TRUE(features.orderOk());
    for (const FakeGameFeature* f : { &first, &idle, &second })
    {
        EXPECT_EQ(f->calls, 1);
        EXPECT_EQ(f->seenId, PassId::Game);
        EXPECT_EQ(f->sawRenderer, &bundle.renderer);
        EXPECT_TRUE(inside(f->mesh, bundle.scene));
        EXPECT_TRUE(inside(f->ring, bundle.scene));
        EXPECT_EQ(f->mesh, first.mesh);
        EXPECT_EQ(f->ring, first.ring);
    }
    EXPECT_NE(static_cast<const void*>(first.mesh), static_cast<const void*>(first.ring));

    // Clouds -> the slot's passes in the order added -> Translucent.
    const std::vector<std::string> names = compiledNames(graph);
    const auto                     at    = [&names](const char* n) { return std::find(names.begin(), names.end(), n) - names.begin(); };
    ASSERT_LT(at("Game.First"), static_cast<std::ptrdiff_t>(names.size()));
    ASSERT_LT(at("Game.Second"), static_cast<std::ptrdiff_t>(names.size()));
    EXPECT_EQ(at("Clouds") + 1, at("Game.First"));
    EXPECT_EQ(at("Game.First") + 1, at("Game.Second"));
    EXPECT_EQ(at("Game.Second") + 1, at("Translucent"));
    const std::vector<PassId>& order = features.compiledOrder();
    EXPECT_EQ(std::count(order.begin(), order.end(), PassId::Game), 1);

    // Removed: the next frame skips it.
    bundle.scene.removeGameFeature(&first);
    (void)coreOrder(bundle.registry, graph, features);
    EXPECT_EQ(first.calls, 1);
    EXPECT_EQ(second.calls, 2);
    EXPECT_FALSE(hasPass(graph, "Game.First"));
    EXPECT_TRUE(hasPass(graph, "Game.Second"));
    EXPECT_TRUE(g_errors.empty());
}

TEST(SceneRendererCoreFeatures, AddGameFeatureRejectsNullAndDuplicatesAndShutdownForgets)
{
    ErrorCapture    errors;
    SceneRenderer   scene;
    FakeGameFeature feature("Game.Test");
    EXPECT_FALSE(scene.addGameFeature(nullptr));
    EXPECT_TRUE(scene.addGameFeature(&feature));
    EXPECT_FALSE(scene.addGameFeature(&feature));
    EXPECT_EQ(g_errors.size(), 2u);
    scene.removeGameFeature(&feature);
    EXPECT_TRUE(scene.addGameFeature(&feature));
    scene.shutdown();
    EXPECT_TRUE(scene.addGameFeature(&feature)); // shutdown dropped it
}

TEST(SceneRendererCoreFeatures, FrameSetupReachesTheSceneAndOffEntriesPublishDisabledOutputs)
{
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);
    bundle.scene.setCoreFrame(bundle.inputs());
    struct Off : IFrameSetupHook
    {
        const char* name() const override
        {
            return "Off";
        }
        void setupFrame(const FrameView&, FrameSetup& setup) override
        {
            setup.disabled.set(EnginePass::Gtao);
            setup.disabled.set(EnginePass::Ssr);
        }
    } off;
    FrameComposer composer;
    ASSERT_TRUE(composer.setupHooks().add(&off));
    uint32_t           count = 0;
    const FeaturePass* list  = sandboxFeatures(count);
    FrameView          view;
    view.holdTemporal = true;
    composer.begin(bundle.renderer, view, list, count, FrameShadows{});
    EXPECT_TRUE(composer.view().holdTemporal);
    EXPECT_EQ(composer.view().setup.disabled.bits, EnginePassMask::bit(EnginePass::Gtao) | EnginePassMask::bit(EnginePass::Ssr));
    bundle.scene.requestHistories(composer, bundle.renderer);
    EXPECT_EQ(bundle.scene.frameSetup(), composer.view().setup);

    Rg::RenderGraph graph;
    FeatureFrame    features;
    EXPECT_EQ(coreOrder(bundle.registry, graph, features),
              ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post }));
    const GtaoOutput* gtao = graph.blackboard().tryGet<GtaoOutput>();
    const SsrOutput*  ssr  = graph.blackboard().tryGet<SsrOutput>();
    ASSERT_NE(gtao, nullptr);
    ASSERT_NE(ssr, nullptr);
    EXPECT_STREQ(graph.disabledOutputName(gtao->compose), "Gtao.Compose");
    EXPECT_FALSE(gtao->full.valid());
    EXPECT_STREQ(graph.disabledOutputName(ssr->full), "Ssr.Full");
    EXPECT_STREQ(graph.disabledOutputName(ssr->conf), "Ssr.Conf");

    composer.setupHooks().remove(&off);
    composer.begin(bundle.renderer, FrameView{}, list, count, FrameShadows{});
    EXPECT_FALSE(composer.view().setup.disabled.any());
    EXPECT_FALSE(composer.view().holdTemporal);
    bundle.scene.requestHistories(composer, bundle.renderer);
    EXPECT_FALSE(bundle.scene.frameSetup().disabled.any());
}

TEST(SceneRendererCoreFeatures, DefaultAsyncComputeWithoutAComputeQueueStaysOnGraphics)
{
    Bundle bundle;
    ASSERT_TRUE(bundle.created);
    ASSERT_FALSE(bundle.renderer.asyncComputeReady());
    FrameComposer composer;
    EXPECT_FALSE(composer.asyncCompute());
    // What the hosts do every frame.
    composer.setAsyncCompute(bundle.renderer.debugState().asyncCompute);
    EXPECT_TRUE(composer.asyncCompute());
    EXPECT_FALSE(composer.asyncComputeActive(bundle.renderer));
    uint32_t           count     = 0;
    uint32_t           syncCount = 0;
    const FeaturePass* list      = sandboxFeatures(count, composer.asyncComputeActive(bundle.renderer));
    EXPECT_EQ(list, sandboxFeatures(syncCount, false));
    composer.begin(bundle.renderer, FrameView{}, list, count, FrameShadows{});
    EXPECT_FALSE(composer.graph().options().asyncCompute);
}

TEST(SceneRendererCoreFeatures, ResolveSetupRunsTheHooksOnceAndBeginKeepsTheResult)
{
    Bundle bundle;
    ASSERT_TRUE(bundle.created);
    struct Off : IFrameSetupHook
    {
        int         calls = 0;
        const char* name() const override
        {
            return "Off";
        }
        void setupFrame(const FrameView&, FrameSetup& setup) override
        {
            ++calls;
            setup.disabled.set(EnginePass::DirectionalShadows);
            setup.disabled.set(EnginePass::LocalShadows);
            setup.disabled.set(EnginePass::Gtao);
        }
    } off;
    FrameComposer composer;
    ASSERT_TRUE(composer.setupHooks().add(&off));
    FrameView view;
    view.holdTemporal = true;
    const FrameSetup setup = composer.resolveSetup(view);
    EXPECT_EQ(off.calls, 1);
    EXPECT_TRUE(setup.disabled.has(EnginePass::DirectionalShadows));
    EXPECT_TRUE(setup.disabled.has(EnginePass::LocalShadows));
    EXPECT_TRUE(setup.disabled.has(EnginePass::Gtao));
    EXPECT_EQ(composer.view().setup, setup);
    uint32_t           count = 0;
    const FeaturePass* list  = sandboxFeatures(count);
    composer.begin(bundle.renderer, view, list, count, FrameShadows{});
    EXPECT_EQ(off.calls, 1); // begin did not resolve again
    EXPECT_TRUE(composer.view().holdTemporal);
    EXPECT_EQ(composer.view().setup, setup);

    composer.setupHooks().remove(&off);
    composer.begin(bundle.renderer, FrameView{}, list, count, FrameShadows{});
    EXPECT_EQ(off.calls, 1);
    EXPECT_FALSE(composer.view().setup.disabled.any());
}

TEST(SceneRendererCoreFeatures, AShadowHookDropsTheShadowPassesAndPublishesDisabledOutputs)
{
    Bundle bundle;
    ASSERT_TRUE(bundle.created);
    ShadowFeature feature;
    registerShadowFeature(bundle.registry, feature);
    FeatureCreateInfo info;
    info.renderer = &bundle.renderer;
    ASSERT_TRUE(bundle.registry.createAll(info)); // marks the new shadow entries created
    bundle.scene.setCoreFrame(bundle.inputs());
    struct Off : IFrameSetupHook
    {
        const char* name() const override
        {
            return "OffShadows";
        }
        void setupFrame(const FrameView&, FrameSetup& setup) override
        {
            setup.disabled.set(EnginePass::DirectionalShadows);
            setup.disabled.set(EnginePass::LocalShadows);
        }
    } off;
    FrameComposer composer;
    ASSERT_TRUE(composer.setupHooks().add(&off));
    FrameView view;
    composer.resolveSetup(view);
    uint32_t           count = 0;
    const FeaturePass* list  = sandboxFeatures(count);
    composer.begin(bundle.renderer, view, list, count, bundle.scene.frameShadows());

    Rg::RenderGraph graph;
    FeatureFrame    features;
    graph.beginFrame(1280, 720);
    features.begin(list, count);
    for (uint32_t r = 0; r < kRenderResourceCount; ++r)
    {
        const auto res = static_cast<RenderResource>(r);
        features.importResource(graph, res, reinterpret_cast<ID3D12Resource*>(static_cast<uintptr_t>(0x100 + r * 0x10)), absDesc(res == RenderResource::Depth ? 40 : 10),
                                res == RenderResource::Shadow || res == RenderResource::LocalShadow ? Rg::Layout::DepthStencilWrite : Rg::Layout::ShaderResource);
    }
    for (uint32_t i = 0; i < count; ++i)
        if (!bundle.registry.find(list[i].id) && list[i].id != PassId::Game)
            features.set(list[i].id, [](Rg::PassContext&) {});
    bundle.registry.declare(features, composer.view());
    ASSERT_TRUE(features.compileFrame(graph, "test"));
    EXPECT_TRUE(hasPass(graph, "FrameCull"));
    EXPECT_FALSE(hasPass(graph, "Shadows"));
    EXPECT_FALSE(hasPass(graph, "LocalShadows"));
    EXPECT_TRUE(features.handle(RenderResource::Shadow).disabledOutput());
    EXPECT_TRUE(features.handle(RenderResource::LocalShadow).disabledOutput());
    EXPECT_STREQ(graph.disabledOutputName(features.handle(RenderResource::Shadow)), "Shadows");
    EXPECT_STREQ(graph.disabledOutputName(features.handle(RenderResource::LocalShadow)), "LocalShadows");
}

TEST(SceneRendererCoreFeatures, DisabledDeferredLightingStillPublishesConstantsForLocalVolumes)
{
    // Turning DeferredLighting off must still copy this frame's lighting constants for LocalVolumes
    // (its execute reads m_resolveLighting). The CoreFeatures device has no lighting PSO, so this
    // hits the hook-off placeholder, not the fullscreen draw.
    ErrorCapture errors;
    Bundle       bundle;
    ASSERT_TRUE(bundle.created);

    LightingConstants lighting{};
    lighting.lighting       = 1.0f;
    lighting.invViewProj[0] = 3.25f;
    lighting.invViewProj[15] = 9.5f;
    lighting.fogDensity     = 0.4f;
    bundle.resolve.viewProj     = &bundle.viewProj;
    bundle.resolve.prevViewProj = &bundle.viewProj;
    bundle.resolve.gtao         = &bundle.gtao;
    bundle.resolve.ssr          = &bundle.ssr;
    bundle.resolve.lighting     = &lighting;
    bundle.scene.setCoreFrame(bundle.inputs());

    struct Off : IFrameSetupHook
    {
        const char* name() const override
        {
            return "OffLighting";
        }
        void setupFrame(const FrameView&, FrameSetup& setup) override
        {
            setup.disabled.set(EnginePass::DeferredLighting);
        }
    } off;
    FrameComposer composer;
    ASSERT_TRUE(composer.setupHooks().add(&off));
    FrameView          view;
    const FrameSetup   setup = composer.resolveSetup(view);
    bundle.scene.setFrameSetup(setup);
    EXPECT_TRUE(bundle.scene.frameSetup().disabled.has(EnginePass::DeferredLighting));
    EXPECT_FALSE(bundle.scene.frameSetup().disabled.has(EnginePass::LocalLights));

    auto run = [&]() {
        Rg::RenderGraph graph;
        FeatureFrame    features;
        // No imported scene targets (same as HooksRunAtExecute): GBuffer skips the draw; the hook-off
        // Lighting placeholder still runs and publishes constants.
        EXPECT_EQ(coreOrder(bundle.registry, graph, features, false),
                  ids({ PassId::GBuffer, PassId::Decals, PassId::Gtao, PassId::Ssr, PassId::Lighting, PassId::LocalVolumes, PassId::SsrCapture, PassId::Translucent, PassId::Post }));
        EXPECT_TRUE(hasPass(graph, "Lighting"));
        ASSERT_TRUE(graph.execute());
    };
    run();
    EXPECT_FLOAT_EQ(bundle.scene.resolveLighting().lighting, 1.0f);
    EXPECT_FLOAT_EQ(bundle.scene.resolveLighting().invViewProj[0], 3.25f);
    EXPECT_FLOAT_EQ(bundle.scene.resolveLighting().invViewProj[15], 9.5f);
    EXPECT_FLOAT_EQ(bundle.scene.resolveLighting().fogDensity, 0.4f);

    lighting.invViewProj[0] = 7.5f;
    lighting.fogDensity     = 0.2f;
    run();
    EXPECT_FLOAT_EQ(bundle.scene.resolveLighting().invViewProj[0], 7.5f);
    EXPECT_FLOAT_EQ(bundle.scene.resolveLighting().fogDensity, 0.2f);
    EXPECT_FLOAT_EQ(bundle.scene.resolveLighting().lighting, 1.0f);
}
