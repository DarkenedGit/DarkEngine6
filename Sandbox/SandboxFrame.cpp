#include "SandboxFrame.h"
#include "SandboxApp.h"
#include "SandboxInternal.h"

#include "Game/CamouflageFeature.h"
#include "Game/EchoPipeline.h"
#include "Game/VisionModes.h"

#include "Ui/ImGuiGameChrome.h"

#include "Play/AttachedLights.h"
#include "Play/EnvironmentTick.h"
#include "Play/Carry.h"
#include "Play/CharacterAttach.h"
#include "Play/ContactGrind.h"
#include "Play/HunterCue.h"
#include "Play/ThrowableHost.h"
#include "Play/HunterTick.h"
#include "Gameplay/LootMark.h"
#include "Gameplay/PowerComponents.h"
#include "Gameplay/PowerSystem.h"
#include "Gameplay/QuestZone.h"
#include "Media/MovieCue.h"
#include "Scene/SceneSpawn.h"
#include "Gameplay/PowerCheck.h"
#include "Play/PhysicsGround.h"
#include "Play/PlayBody.h"
#include "Play/PlayLook.h"
#include "Play/PlayMotor.h"
#include "Play/ShoulderCamera.h"
#include "Render/FrameRecord.h"
#include "Play/ShadowCasters.h"
#include "Play/TerrainStream.h"
#include "Terrain/TerrainLodFile.h"
#include "Play/WeaponFire.h"

#include "ECS/Components.h"
#include "Water/WaterStream.h"

#include <format>
#include <memory>
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "Input/InputCodes.h"
#include "Scene/EntityInput.h"
#include "Collision/Collision.h"
#include "Collision/StaticCollision.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Ray3f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Network/NetTypes.h"
#include "Network/Replication.h"
#include "Render/DebugRenderState.h"
#include "Render/DecalBasis.h"
#include "Render/Frustum3f.h"
#include "Render/TaaJitter.h"
#include "Render/MeshGen.h"
#include "Render/Fog.h"
#include "Water/Underwater.h"
#include "Render/PbrLighting.h"
#include "Render/ModelDraw.h"
#include "Render/FrameComposer.h"
#include "Render/FrameView.h"
#include "Render/Profile.h"
#include "Render/MaterialSurface.h"
#include "Render/GpuResourceCache.h"
#include "Render/GpuUpload.h"
#include "Save/PersistentId.h"
#include "Save/ProgressComponents.h"
#include "Assets/Image.h"
#include "Terrain/FoliageSpawn.h"
#include "Terrain/WorldEngineMap.h"
#include "Assets/Material.h"
#include "Assets/Model.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"
#include "Animation/Locomotion.h"
#include "AI/AiComponents.h"
#include "AI/Brain.h"
#include "AI/HsmGraph.h"
#include "Scene/EntityMaster.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsFile.h"
#include "AI/HsmGraphComponent.h"
#include "AI/WalkabilityMesh.h"
#include "Audio/SoundComponents.h"
#include "Animation/AnimNotify.h"
#include "Character/HealthComponent.h"
#include "Character/PlayerMotorComponent.h"
#include "Character/ArmorView.h"
#include "Character/ItemView.h"
#include "Character/ThrowableView.h"
#include "Combat/ArmorComponent.h"
#include "Gameplay/Inventory.h"
#include "Gameplay/ThrowableBelt.h"
#include "Gameplay/ThrowableCatalog.h"
#include "Weapons/ThrowableFlight.h"
#include "Play/PlayerFlashlight.h"
#include "Play/Spawner.h"
#include "Character/ShieldView.h"
#include "Character/SkillSense.h"
#include "Character/SkillXp.h"
#include "Combat/CombatSystem.h"
#include "Combat/DefenseComponent.h"
#include "Combat/Shield.h"
#include "Combat/DamageEvent.h"
#include "Combat/PlayerMode.h"
#include "Combat/HitVolumes.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/JumpAttackDef.h"
#include "Combat/JumpAttackResolve.h"
#include "Combat/PoiseComponent.h"
#include "Combat/StatusDot.h"
#include "Combat/StatusEffectComponent.h"
#include "Particles/ParticleComponents.h"
#include "Particles/ParticlePasses.h"
#include "Particles/ParticleScene.h"
#include "Particles/ParticleTick.h"
#include "Particles/StatusFxDriver.h"
#include "Play/CombatHud.h"
#include "Ui/HudTagComponent.h"
#include "Weapons/HittableComponent.h"
#include "Animation/SkeletonDebug.h"
#include "Render/LinePipeline.h"
#include "Scene/SceneCatalog.h"
#include "Scene/SceneFile.h"
#include "Sky/CloudVolume.h"
#include "Terrain/SplatMap.h"
#include "Terrain/TerrainGrid.h"
#include "Terrain/TerrainTileFile.h"
#include "Water/WaterWaves.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace Dark;
using namespace Math;
using namespace Terrain;
using namespace Audio;

SandboxApp& SandboxFrame::app() const
{
    return *m_app;
}

void SandboxFrame::drawProjectilesGBuffer(ID3D12GraphicsCommandList* cmd, MeshPipeline& mesh, const Matrix4f& viewProj, const Matrix4f& prevViewProj, bool instanced,
                                          const std::vector<int>* rejectedShots)
{
    WeaponLoadout* w = app().localWeapons();
    const Model* model = app().assets().find<Model>(app().m_demo.tracerModelId());
    if (!cmd || !w || !model || !model->hasOpaque())
        return;
    bool any = false;
    for (const LiveProjectile& s : w->projectile().live())
    {
        if (s.alive)
        {
            any = true;
            break;
        }
    }
    if (!any)
        return;

    GpuResourceCache& gpu = app().renderer().gpuResources();
    if (!instanced && !gpu.retainModel(app().assets(), *model))
        return;

    const GpuScope projectiles(cmd, "Projectiles", ProfileColor::Projectiles);
    if (instanced)
    {
        m_drawList.recordOpaque(cmd, gpu, ViewId{ 0 }, StaticPopulation::Projectiles);
        if (!rejectedShots || rejectedShots->empty() || !gpu.retainModel(app().assets(), *model))
            return;
        const float     radius = w->projectile().desc().radius;
        const float     scale  = radius * 2.0f;
        const DebugFill fill   = app().renderer().debugState().fill;
        int             shot   = 0;
        for (const LiveProjectile& s : w->projectile().live())
        {
            const int index = shot++;
            if (!s.alive)
                continue;
            bool rejected = false;
            for (int r : *rejectedShots)
            {
                if (r == index)
                {
                    rejected = true;
                    break;
                }
            }
            if (!rejected)
                continue;
            const Matrix4f world = Matrix4f::ScaleMatrixXYZ(scale, scale, scale) * Matrix4f::TranslationMatrix(s.position.x, s.position.y, s.position.z);
            drawModelOpaqueGBuffer(cmd, gpu, mesh, *model, world, viewProj, prevViewProj, fill);
        }
        return;
    }

    const float     radius = w->projectile().desc().radius;
    const float     scale  = radius * 2.0f;
    const DebugFill fill   = app().renderer().debugState().fill;
    for (const LiveProjectile& s : w->projectile().live())
    {
        if (!s.alive)
            continue;
        const Matrix4f world = Matrix4f::ScaleMatrixXYZ(scale, scale, scale) * Matrix4f::TranslationMatrix(s.position.x, s.position.y, s.position.z);
        drawModelOpaqueGBuffer(cmd, gpu, mesh, *model, world, viewProj, prevViewProj, fill);
    }
}

void SandboxFrame::dropDeadPrevWorlds()
{
    for (auto it = m_prevWorldByEntity.begin(); it != m_prevWorldByEntity.end();)
    {
        if (!app().world().alive(Entity{ it->first }))
            it = m_prevWorldByEntity.erase(it);
        else
            ++it;
    }
}

void SandboxFrame::render()
{
    if (!app().renderer().beginFrame())
    {
        app().requestQuit();
        return;
    }
    frameNoteBeginFrame(app().jobs(), app().renderer().frameIndex());

    // The scene is still unbuilt while the start menu is waiting for a pick.
    // shadowBounds is safe on an empty grid; the water and post path is not.
    if (!app().m_sceneStarted)
    {
        Dark::setGameNavEnabled(app().m_hud.m_menu.visible() && !app().m_hud.m_menu.loading());
        if (app().m_hud.m_imgui.isReady())
            app().m_hud.m_imgui.beginFrame();
        if (app().m_hud.m_imgui.isReady())
            app().m_hud.drawMainMenu();
        else if (!app().m_hud.m_rml.frontActive() && !app().m_hud.m_rml.settingsActive() && !app().m_hud.m_rml.creditsActive())
            app().m_hud.m_menu.draw(app().renderer());
        app().m_hud.m_rml.render(app().renderer());
        if (app().m_hud.m_imgui.isReady())
            app().m_hud.m_imgui.render(app().renderer());
        frameJoinRender(app().jobs(), app().renderer().frameIndex());
        app().renderer().endFrame();
        return;
    }

    // A destroyed mesh keeps its last matrix until the slot is pruned. The id
    // includes the generation, so a recycle misses, until that generation wraps.
    dropDeadPrevWorlds();

    app().m_frame.foliagePipeline().setWind(app().m_sceneWorld.wind, app().m_sceneWorld.windClock.time, app().m_sceneWorld.windClock.prevTime);

    Dark::setGameNavEnabled(app().m_hud.m_menu.visible() || app().m_play.simPaused());
    if (app().m_hud.m_imgui.isReady())
        app().m_hud.m_imgui.beginFrame();

    GpuResourceCache& gpu = app().renderer().gpuResources();
    m_scene.beginSkinningFrame(app().renderer().frameIndex());
    if (m_skinnedInstances.isValid())
        m_skinnedInstances.beginFrame(app().renderer().frameIndex());

    const Frustum3f cameraCull(app().m_sceneWorld.camera.GetCullViewProj());
    const bool selectLocalShadows = app().renderer().debugState().localLights
        && app().renderer().debugState().lightingActive();
    FrameComposer& frame = m_frameComposer;
    FrameView      view;
    // Echolocation strobes: no TAA / GTAO / SSR history from (or into) a held frame, no motion blur.
    view.holdTemporal = app().m_vision.echo > 0.0f;
    view.debug        = &app().renderer().debugState();
    features.vision.setFrame({ { app().m_vision.infrared, app().m_vision.ultraviolet }, &app().m_sceneWorld.camera, app().m_sceneWorld.env.sunDir() });
    const FrameSetup setup = frame.resolveSetup(view);
    m_scene.setFrameSetup(setup);
    m_shadowFeature.updateLocal(app().world(), app().m_sceneWorld.camera, cameraCull, app().renderer().frameIndex(), selectLocalShadows, setup);

    AABox3f sceneBounds = app().m_sceneWorld.terrain.shadowBounds(app().m_sceneWorld.camera);
    app().world().each<MeshComponent>([&](Entity e, MeshComponent& mc) {
        if (mc.primitive == PrimitiveMesh::None)
            return;
        if (const TransformComponent* xf = app().world().get<TransformComponent>(e))
            sceneBounds.ExpandToInclude(xf->position);
    });
    app().world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
        if (!mc.visible)
            return;
        const TransformComponent* xf = app().world().get<TransformComponent>(e);
        if (!xf)
            return;
        const Model* model = app().assets().find<Model>(mc.modelAssetID);
        if (!model || !model->bounds().IsValid())
            return;
        sceneBounds.ExpandToInclude(model->bounds().Transformed(makeWorldMatrix(*xf)));
    });
    if (app().m_chaseOk)
        app().m_chase.expandBounds(sceneBounds);
    m_shadowFeature.updateDirectional(
        app().m_sceneWorld.camera,
        app().m_sceneWorld.env.lightDir(),
        sceneBounds,
        app().m_sceneWorld.env.sunElevation(),
        app().m_sceneWorld.env.weather.cloudCoverage,
        app().renderer().frameIndex(),
        setup);

    const bool instanceStatic = m_drawList.gpuReady() && app().renderer().debugState().instancedStatic && app().renderer().debugState().fill == DebugFill::Solid;
    const bool instanceSkinned = instanceStatic && m_skinnedInstances.isValid();
    m_acceptedMesh.clear();
    m_acceptedModel.clear();
    m_acceptedSkinned.clear();
    m_rejectedShots.clear();
    FrameEntitySet& acceptedMesh = m_acceptedMesh;
    FrameEntitySet& acceptedModel = m_acceptedModel;
    FrameEntitySet& acceptedSkinned = m_acceptedSkinned;
    std::vector<int>& rejectedShots = m_rejectedShots;
    if (instanceStatic)
    {
        m_drawList.beginFrame(app().renderer().frameIndex());
        m_drawList.setIndirect(app().renderer().debugState().instancedIndirect);
        app().world().each<MeshComponent>([&](Entity e, MeshComponent& mc) {
            if (app().world().has<ModelComponent>(e))
                return;
            if (const HealthComponent* hp = app().world().get<HealthComponent>(e); hp && !hp->health.alive())
                return;
            const Mesh* gpuMesh = sandboxPrimitiveMesh(mc.primitive, app().m_demo.cubeMesh(), app().m_demo.crossMesh());
            if (!gpuMesh)
                return;
            const TransformComponent* xf = app().world().get<TransformComponent>(e);
            if (!xf)
                return;
            RenderItem item;
            item.mesh       = gpuMesh;
            item.kind       = RenderItemKind::Static;
            item.population = StaticPopulation::OpaqueMeshes;
            item.world      = makeWorldMatrix(*xf);
            const auto prev = m_prevWorldByEntity.find(e.id());
            item.prevWorld  = prev != m_prevWorldByEntity.end() ? prev->second : item.world;
            const AABox3f local = sandboxPrimitiveBounds(mc.primitive);
            item.worldAabb  = local.IsValid() ? local.Transformed(item.world) : AABox3f::Empty();
            item.color[0]   = 1.0f;
            item.color[1]   = 1.0f;
            item.color[2]   = 1.0f;
            item.color[3]   = 0.0f;
            item.material   = NULL_ASSET;
            float alphaModeMask = 0.0f;
            if (const Material* mat = app().assets().find<Material>(mc.matAssetID))
            {
                gpu.retainMaterial(app().assets(), *mat);
                item.material = mc.matAssetID;
                MeshGBufferConstants surface{};
                applyMaterialSurface(*mat, surface);
                item.color[0]   = surface.color[0];
                item.color[1]   = surface.color[1];
                item.color[2]   = surface.color[2];
                alphaModeMask   = surface.alphaModeMask;
            }
            if (const NetworkedComponent* nc = app().world().get<NetworkedComponent>(e))
                unpackRgba8(nc->colorRgba8, item.color);
            item.color[3]   = mc.emissive;
            item.castShadow = mc.castShadow;
            item.alphaMask  = alphaModeMask > 0.5f;
            if (m_drawList.submit(item))
                acceptedMesh.insert(e.id());
        });
        app().world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
            if (!mc.visible || app().camouflageHides(e))
                return;
            const TransformComponent* xf = app().world().get<TransformComponent>(e);
            const Model* model = app().assets().find<Model>(mc.modelAssetID);
            if (!xf || xf->scale.MagnitudeSqrd() < 1.0e-12f || !model || !model->valid() || !model->hasOpaque() || !gpu.retainModel(app().assets(), *model))
                return;
            GpuModel* gm = gpu.model(model->id);
            if (!gm)
                return;
            const Matrix4f worldMat = makeWorldMatrix(*xf);
            if (m_drawList.submitStaticModel(gpu, *gm, worldMat, StaticPopulation::OpaqueModels, mc.castShadow, model->bounds(), nullptr))
                acceptedModel.insert(e.id());
            if (instanceSkinned && model->skinned())
            {
                const AnimGraphComponent* ag = app().world().get<AnimGraphComponent>(e);
                const AnimPose* pose = skinnedPose(*model, ag);
                Matrix4f prevW = worldMat;
                if (ag && ag->prevWorldValid)
                    prevW = ag->prevWorld;
                if (submitSkinnedModelOpaque(m_skinnedInstances, gpu, *gm, pose, worldMat, prevW, StaticPopulation::OpaqueModels, mc.castShadow, model->bounds()))
                    acceptedSkinned.insert(e.id());
            }
        });
        if (WeaponLoadout* w = app().localWeapons())
        {
            const Model* tracer = app().assets().find<Model>(app().m_demo.tracerModelId());
            if (tracer && tracer->hasOpaque() && gpu.retainModel(app().assets(), *tracer))
            {
                if (GpuModel* gm = gpu.model(tracer->id))
                {
                    const float scale = w->projectile().desc().radius * 2.0f;
                    int shot = 0;
                    for (const LiveProjectile& s : w->projectile().live())
                    {
                        const int index = shot++;
                        if (!s.alive)
                            continue;
                        const Matrix4f world = Matrix4f::ScaleMatrixXYZ(scale, scale, scale) * Matrix4f::TranslationMatrix(s.position.x, s.position.y, s.position.z);
                        const Matrix4f prev  = Matrix4f::ScaleMatrixXYZ(scale, scale, scale) * Matrix4f::TranslationMatrix(s.prevPosition.x, s.prevPosition.y, s.prevPosition.z);
                        if (!m_drawList.submitStaticModel(gpu, *gm, world, StaticPopulation::Projectiles, false, tracer->bounds(), &prev))
                            rejectedShots.push_back(index);
                    }
                }
            }
        }
    }

    // Opaque casters only — same set as G-buffer / forward color. Water, particles, blood, lines stay out.
    // A point light culls foliage once against its range sphere and redraws that list on each face.
    // Views are built here. ShadowFeature dispatches them in execute order.
    const bool gpuCull       = instanceStatic && app().renderer().debugState().instancedIndirect && m_drawList.cullReady();
    if (gpuCull)
    {
        m_drawList.setGpuCull(true);
        uint8_t cullView = 1;
        auto addDepthView = [&](const Matrix4f& lightViewProj, const Frustum3f& lightFrustum) {
            if (cullView >= kMaxStaticViews)
                return;
            float lightVp[16];
            copyMatrix(lightVp, lightViewProj);
            m_drawList.buildView(lightFrustum, lightVp, lightVp, RenderPassKind::Depth, ViewId{ cullView });
            ++cullView;
        };
        m_shadowFeature.forEachDepthView(addDepthView);
        {
            const Matrix4f camVp   = m_scene.beginCameraFrame(app().m_sceneWorld.camera, app().renderer());
            const Matrix4f camPrev = m_scene.havePrevViewProj() ? m_scene.prevViewProj() : camVp;
            float drawVp[16];
            float drawPrev[16];
            copyMatrix(drawVp, camVp);
            copyMatrix(drawPrev, camPrev);
            m_drawList.buildView(Frustum3f(app().m_sceneWorld.camera.GetCullViewProj()), drawVp, drawPrev, RenderPassKind::GBuffer, ViewId{ 0 });
        }
    }

    ShadowCasterHost shadowHost{};
    shadowHost.renderer          = &app().renderer();
    shadowHost.world             = &app().world();
    shadowHost.assets            = &app().assets();
    shadowHost.gpu               = &gpu;
    shadowHost.shadows           = &m_shadowFeature.shadowMaps();
    shadowHost.drawList          = &m_drawList;
    shadowHost.skinned           = &m_skinnedInstances;
    shadowHost.skinnedShadow     = m_shadowFeature.skinnedShadowPipeline();
    shadowHost.skinRing          = m_shadowFeature.skinRing();
    shadowHost.terrain           = &app().m_sceneWorld.terrain;
    shadowHost.foliage           = &app().m_frame.foliagePipeline();
    shadowHost.foliagePrototypes = &app().m_frame.foliagePrototypes();
    shadowHost.foliageRecords    = app().m_sceneWorld.foliage.empty() ? nullptr : &app().m_sceneWorld.foliage;
    shadowHost.foliageDensity    = &app().m_sceneWorld.foliageDensity;
    shadowHost.camera            = &app().m_sceneWorld.camera;
    shadowHost.drawTerrain       = app().m_sceneWorld.showTerrain;
    shadowHost.instanceStatic    = instanceStatic;
    shadowHost.instanceSkinned   = instanceSkinned;
    shadowHost.rejectTinyScale   = true;
    shadowHost.foliageActive     = true;
    shadowHost.acceptedModel     = &acceptedModel;
    shadowHost.acceptedSkinned   = &acceptedSkinned;
    shadowHost.jobs              = &app().jobs();
    shadowHost.skipModel         = &SandboxApp::skipShadowModel;
    shadowHost.drawPrimitives    = &SandboxApp::drawPrimitiveShadowCasters;
    SandboxShadowUser shadowUser{ &app(), &acceptedMesh };
    shadowHost.user = &shadowUser;
    // The FrameCull, Shadows and LocalShadows entries are the registered ShadowFeature; it reads
    // this frame's casters when the graph executes.
    GameplayShadowCasters shadowCasters(shadowHost);
    m_shadowFeature.setFrame(shadowFrameOf(shadowHost, &shadowCasters));

    // The frame graph drives the frame: each entry is declared (or set, for the opaque ones left)
    // here in recording order and run by frame.execute() below in feature-list order, which is also
    // the order check. A pass body runs after this setup code, so it captures only function-scope
    // state; values that cross passes are declared here and filled in order.
    // Every pass in the frame declares its uses (the echo passes included), so async compute follows
    // the debug setting alone.
    frame.setAsyncCompute(app().renderer().debugState().asyncCompute);
    uint32_t           featureCount = 0;
    const FeaturePass* featureList  = sandboxFeatures(featureCount, frame.asyncComputeActive(app().renderer()));
    frame.begin(app().renderer(), view, featureList, featureCount, m_scene.frameShadows());
    m_scene.requestHistories(frame, app().renderer());
    app().m_frame.gpuParticles().planFrame(frame, app().renderer(), app().m_sceneWorld.camera, app().world());
    frame.declare(PassId::ParticleSim, [&](FeatureBuilder& b) { app().m_frame.gpuParticles().addSimPass(b, app().renderer(), app().world(), app().assets()); });

    const bool visionPicture = visionPictureActive(features.vision.decision(), app().m_vision.echo);
    const float underDraw = !visionPicture ? Math::Clamp(app().m_play.runtime().underAmount, 0.0f, 1.0f) : 0.0f;
    const bool instanceColor = instanceStatic;
    Matrix4f             viewProj;
    Matrix4f             prevViewProj;
    Frustum3f            frustum;
    DebugFill            fill        = DebugFill::Solid;
    Vector3f             camPos;
    uint32_t             meshDraws   = 0;
    LightingConstants    lc{};
    DeferredResolveInput resolve;
    const auto drawGBuffer = [&](Rg::PassContext& pass, const WorldDrawContext& worldDraws) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        const Matrix4f viewProjEarly = m_scene.beginCameraFrame(app().m_sceneWorld.camera, app().renderer());
        (void)viewProjEarly;
        {
            const bool writeTag = m_scene.frameSetup().writeSurfaceTag;
            worldDraws.mesh.setWriteSurfaceTag(writeTag);
            worldDraws.skinned.setWriteSurfaceTag(writeTag);
            m_terrainPipeline.setWriteSurfaceTag(writeTag);
            app().m_frame.foliagePipeline().setWriteSurfaceTag(writeTag);
            app().m_frame.grassPipeline().setWriteSurfaceTag(writeTag);
            m_drawList.setWriteSurfaceTag(writeTag);
            m_skinnedInstances.setWriteSurfaceTag(writeTag);
        }

        viewProj     = app().m_sceneWorld.camera.GetViewProj();
        prevViewProj = m_scene.havePrevViewProj() ? m_scene.prevViewProj() : viewProj;
        frustum      = Frustum3f(app().m_sceneWorld.camera.GetCullViewProj());
        fill         = app().renderer().debugState().fill;
        camPos       = app().m_sceneWorld.camera.GetPosition();

        const float skyExposure = 1.0f; // tonemap owns exposure
        const float fogScale    = (app().renderer().debugState().lightingActive() ? 1.0f : 0.0f) * (1.0f - underDraw);
        m_sky.sky.setFrameInputs(
            { &app().m_sceneWorld.camera, &app().m_sceneWorld.env, &m_shadowFeature.shadowMaps(), skyExposure, app().m_sceneWorld.water.params().waterLevel, fogScale });
        const Material* material = nullptr;
        if (app().m_demo.cube().valid())
        {
            if (auto* meshComp = app().world().get<MeshComponent>(app().m_demo.cube()))
                material = app().assets().find<Material>(meshComp->matAssetID);
            else if (const ModelComponent* mo = app().world().get<ModelComponent>(app().m_demo.cube()))
            {
                if (const Model* model = app().assets().find<Model>(mo->modelAssetID))
                {
                    if (const Model::Part* part = model->partAt(0))
                        material = part->material.get();
                }
            }
        }

        // Opaque G-buffer, then the deferred resolve and sky as their own passes.
        {
            {
                const GpuScope gbuffer(cmd, "GBuffer", ProfileColor::GBuffer);
                if (app().m_sceneWorld.showTerrain)
                    app().m_sceneWorld.terrain.drawGBuffer(cmd, m_terrainPipeline, app().m_frame.terrainMaterial(), app().m_sceneWorld.camera, &frustum, &app().renderer().debugState(), &prevViewProj);
                if (app().m_frame.grassPipeline().isValid() && app().m_sceneWorld.grassField.params().enabled)
                {
                    const GpuScope      grassScope(cmd, "Grass", ProfileColor::Grass);
                    GrassFrameConstants grassFrame{};
                    copyMatrix(grassFrame.viewProj, viewProj);
                    copyMatrix(grassFrame.prevViewProj, prevViewProj);
                    grassFrame.heightMetres = app().m_sceneWorld.grassField.params().heightMetres;
                    grassFrame.flexibility  = app().m_sceneWorld.grassField.params().flexibility;
                    grassFrame.faceEdge     = app().m_sceneWorld.grassField.params().faceEdge;
                    grassFrame.faceYaw      = app().m_sceneWorld.grassField.params().faceYaw;
                    grassFrame.faceLean     = app().m_sceneWorld.grassField.params().faceLean;
                    grassFrame.faceSteep    = app().m_sceneWorld.grassField.params().faceSteep;
                    grassFrame.cameraPos[0]   = camPos.x;
                    grassFrame.cameraPos[1]   = camPos.y;
                    grassFrame.cameraPos[2]   = camPos.z;
                    grassFrame.cameraRight[0] = app().m_sceneWorld.camera.GetRight().x;
                    grassFrame.cameraRight[1] = app().m_sceneWorld.camera.GetRight().y;
                    grassFrame.cameraRight[2] = app().m_sceneWorld.camera.GetRight().z;
                    grassFrame.cameraLook[0]  = app().m_sceneWorld.camera.GetLook().x;
                    grassFrame.cameraLook[1]  = app().m_sceneWorld.camera.GetLook().y;
                    grassFrame.cameraLook[2]  = app().m_sceneWorld.camera.GetLook().z;
                    app().m_sceneWorld.grassField.writeFrameInteraction(grassFrame);
                    GrassLodSpan grassLods[kGrassLodCount]{};
                    for (int lod = 0; lod < kGrassLodCount; ++lod)
                    {
                        const GrassField::BladeSpan span = app().m_sceneWorld.grassField.blades(lod);
                        grassLods[lod].blades            = span.data;
                        grassLods[lod].count             = span.count;
                        grassLods[lod].dirty             = &app().m_sceneWorld.grassField.dirtyRanges(lod);
                    }
                    const uint32_t residentTiles = grassRegionBudget().residentTiles;
                    std::vector<GrassTileDraw> grassTiles(residentTiles);
                    const uint32_t grassDraws = app().m_sceneWorld.grassField.visibleTiles(frustum, grassTiles.data(), residentTiles);
                    // The pipeline owns the dirty ranges once draw accepts them.
                    if (app().m_frame.grassPipeline().draw(cmd, app().renderer(), grassLods, app().m_sceneWorld.grassField.tileWind(), app().m_sceneWorld.grassField.tileWindCount(), grassFrame, grassTiles.data(), grassDraws))
                    {
                        for (int lod = 0; lod < kGrassLodCount; ++lod)
                            app().m_sceneWorld.grassField.clearDirty(lod);
                    }
                }
                if (instanceColor && !m_drawList.gpuCullActive())
                {
                    float drawVp[16];
                    float drawPrev[16];
                    copyMatrix(drawVp, viewProj);
                    copyMatrix(drawPrev, prevViewProj);
                    m_drawList.buildView(frustum, drawVp, drawPrev, RenderPassKind::GBuffer, ViewId{ 0 });
                }
                {
                    const GpuScope meshes(cmd, "Opaque Meshes", ProfileColor::OpaqueMeshes);
                    if (instanceColor)
                        m_drawList.recordOpaque(cmd, gpu, ViewId{ 0 }, StaticPopulation::OpaqueMeshes);
                    worldDraws.mesh.bind(cmd, fill);
            if (material && material->isValid())
                app().renderer().gpuResources().bindMaterial(cmd, *material, MeshPipeline::kRootAlbedoSrv);
            MeshGBufferConstants gcb{};
            if (material)
                applyMaterialSurface(*material, gcb);
            else
            {
                gcb.color[0] = 1.0f;
                gcb.color[1] = 1.0f;
                gcb.color[2] = 1.0f;
                gcb.color[3] = 0.0f;
            }
            app().world().each<MeshComponent>([&](Entity e, MeshComponent& mc) {
                if (app().world().has<ModelComponent>(e))
                    return;
                if (const HealthComponent* hp = app().world().get<HealthComponent>(e); hp && !hp->health.alive())
                    return;
                const Mesh* gpuMesh = sandboxPrimitiveMesh(mc.primitive, app().m_demo.cubeMesh(), app().m_demo.crossMesh());
                if (!gpuMesh)
                    return;
                const TransformComponent* xf = app().world().get<TransformComponent>(e);
                if (!xf)
                    return;
                if (const Material* mat = app().assets().find<Material>(mc.matAssetID))
                {
                    gpu.retainMaterial(app().assets(), *mat);
                    gpu.bindMaterial(cmd, *mat, MeshPipeline::kRootAlbedoSrv);
                    applyMaterialSurface(*mat, gcb);
                }
                const Matrix4f worldMat  = makeWorldMatrix(*xf);
                if (instanceColor && acceptedMesh.contains(e.id()))
                {
                    m_prevWorldByEntity[e.id()] = worldMat;
                    return;
                }
                const Matrix4f prevWorld = m_prevWorldByEntity.count(e.id()) ? m_prevWorldByEntity[e.id()] : worldMat;
                fillMeshGBufferXforms(gcb, worldMat, viewProj, prevViewProj, prevWorld);
                if (const NetworkedComponent* nc = app().world().get<NetworkedComponent>(e))
                    unpackRgba8(nc->colorRgba8, gcb.color);
                gcb.color[3] = mc.emissive;
                worldDraws.mesh.setGBufferConstants(cmd, gcb);
                gpuMesh->draw(cmd, fill == DebugFill::Points);
                m_prevWorldByEntity[e.id()] = worldMat;
                ++meshDraws;
            });
                }
                drawProjectilesGBuffer(cmd, worldDraws.mesh, viewProj, prevViewProj, instanceColor, &rejectedShots);
                {
                    const GpuScope models(cmd, "Opaque Models", ProfileColor::OpaqueModels);
                    if (instanceColor)
                        m_drawList.recordOpaque(cmd, gpu, ViewId{ 0 }, StaticPopulation::OpaqueModels);
                    if (instanceSkinned)
                    {
                        float drawVp[16];
                        float drawPrev[16];
                        copyMatrix(drawVp, viewProj);
                        copyMatrix(drawPrev, prevViewProj);
                        m_skinnedInstances.recordGBuffer(cmd, gpu, StaticPopulation::OpaqueModels, drawVp, drawPrev);
                    }
                    app().world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
                if (!mc.visible || app().camouflageHides(e))
                    return;
                const TransformComponent* xf = app().world().get<TransformComponent>(e);
                const Model* model = app().assets().find<Model>(mc.modelAssetID);
                if (!xf || xf->scale.MagnitudeSqrd() < 1.0e-12f || !model || !model->hasOpaque() || !gpu.retainModel(app().assets(), *model))
                    return;
                const Matrix4f worldMat = makeWorldMatrix(*xf);
                const bool accepted = instanceColor && acceptedModel.contains(e.id());
                if (model->skinned())
                {
                    AnimGraphComponent* ag = app().world().get<AnimGraphComponent>(e);
                    const AnimPose* pose = skinnedPose(*model, ag);
                    if (!pose)
                        return;
                    Matrix4f prevW = worldMat;
                    if (ag)
                    {
                        if (ag->prevWorldValid)
                            prevW = ag->prevWorld;
                        ag->prevWorld = worldMat;
                        ag->prevWorldValid = true;
                    }
                    const bool skinnedListed = instanceSkinned && acceptedSkinned.contains(e.id());
                    if (accepted && skinnedListed)
                        return;
                    if (accepted)
                        drawSkinnedModelOpaqueGBufferSkinnedOnly(cmd, gpu, worldDraws.skinned, worldDraws.mesh, worldDraws.skinRing, *model, *pose, worldMat, prevW, viewProj, prevViewProj, fill);
                    else if (skinnedListed)
                        drawModelOpaqueGBuffer(cmd, gpu, worldDraws.mesh, *model, worldMat, viewProj, prevViewProj, fill);
                    else
                        drawSkinnedModelOpaqueGBuffer(cmd, gpu, worldDraws.skinned, worldDraws.mesh, worldDraws.skinRing, *model, *pose, worldMat, prevW, viewProj, prevViewProj, fill);
                }
                else if (!accepted)
                    drawModelOpaqueGBuffer(cmd, gpu, worldDraws.mesh, *model, worldMat, viewProj, prevViewProj, fill);
            });
                }
                if (app().m_sceneWorld.terrain.valid())
                    app().m_frame.foliagePipeline().drawGBuffer(cmd, app().renderer(), app().assets(), app().m_frame.foliagePrototypes(), app().m_sceneWorld.terrain, app().m_sceneWorld.foliage.empty() ? nullptr : &app().m_sceneWorld.foliage, app().m_sceneWorld.foliageDensity, app().m_sceneWorld.camera, viewProj, prevViewProj, frustum);
            }

            worldDraws.mesh.setWriteSurfaceTag(false);
            worldDraws.skinned.setWriteSurfaceTag(false);
            m_terrainPipeline.setWriteSurfaceTag(false);
            app().m_frame.foliagePipeline().setWriteSurfaceTag(false);
            app().m_frame.grassPipeline().setWriteSurfaceTag(false);
            m_drawList.setWriteSurfaceTag(false);
            m_skinnedInstances.setWriteSurfaceTag(false);

            copyMatrix(lc.invViewProj, viewProj.Inverse());
            lc.cameraPos[0]     = camPos.x;
            lc.cameraPos[1]     = camPos.y;
            lc.cameraPos[2]     = camPos.z;
            lc.lightDirWS[0]    = app().m_sceneWorld.env.lightDir().x;
            lc.lightDirWS[1]    = app().m_sceneWorld.env.lightDir().y;
            lc.lightDirWS[2]    = app().m_sceneWorld.env.lightDir().z;
            lc.lighting         = app().renderer().debugState().lightingActive() ? 1.0f : 0.0f;
            lc.lightColor[0]    = app().m_sceneWorld.env.lightColor().x;
            lc.lightColor[1]    = app().m_sceneWorld.env.lightColor().y;
            lc.lightColor[2]    = app().m_sceneWorld.env.lightColor().z;
            {
                const Vector3f pbrSun = pbrSunLightColor(app().m_sceneWorld.env.lightColor());
                lc.pbrLightColor[0]   = pbrSun.x;
                lc.pbrLightColor[1]   = pbrSun.y;
                lc.pbrLightColor[2]   = pbrSun.z;
            }
            lc.emissiveGain     = 4.0f;
            lc.ambientColor[0]  = app().m_sceneWorld.env.ambientColor().x;
            lc.ambientColor[1]  = app().m_sceneWorld.env.ambientColor().y;
            lc.ambientColor[2]  = app().m_sceneWorld.env.ambientColor().z;
            FogGpu fog = makeFogGpu(&app().m_sceneWorld.env, app().m_sceneWorld.water.params().waterLevel, lc.lighting > 0.5f);
            const float air = 1.0f - underDraw;
            fog.fogDensity *= air;
            fog.heightFogDensity *= air;
            fog.volumetricFogDensity *= air;
            fillFogHeightMap(fog, &app().m_sceneWorld.terrain.coarse());
            applyFogToLighting(lc, fog);
            fillIblLightingConstants(lc, app().m_sceneWorld.ibl, app().renderer().debugState().iblEnabled, app().renderer().debugState().iblDebug, iblGpuReady(app().renderer().gpuResources(), app().m_sceneWorld.iblImageId));
            lc.iblNight = 1.0f - app().m_sceneWorld.env.dayFactor();
            fillSsrLightingConstants(lc, app().m_sceneWorld.ssr, app().renderer().debugState().ssrEnabled, m_scene.ssrReady());
            resolve.viewProj     = &viewProj;
            resolve.prevViewProj = &prevViewProj;
            resolve.gtao         = &app().m_sceneWorld.ssao;
            resolve.ssr          = &app().m_sceneWorld.ssr;
            resolve.ssrEnv       = &app().m_sceneWorld.env;
            resolve.lighting     = &lc;
            {
                const FacilityState& facility = app().m_play.facility();
                m_scene.setFogOccluders(facility.blocks, facility.blockCount);
            }
        }
    };
    // The core features (registerCoreFeatures) read `core`, handed over before execute: settings are
    // captured at build; the camera, `resolve` (lc, filled by the GBuffer draws) and the hooks are
    // read at execute.
    CoreFrameInputs core;
    core.gbuffer = CoreDrawHook::of(drawGBuffer);
    core.world   = &app().world();
    core.camera  = &app().m_sceneWorld.camera;
    core.gtao    = &app().m_sceneWorld.ssao;
    core.ssr     = &app().m_sceneWorld.ssr;
    core.ssrEnv  = &app().m_sceneWorld.env;
    core.resolve = &resolve;
    m_scene.features().declare(frame, frame.view());

    D3D12_GPU_VIRTUAL_ADDRESS waterLightsVa   = m_scene.localLightsDummyVa();
    uint32_t                  waterLightCount = 0;
    uint32_t                  waterIndex[kWaterLocalLightMax]{};
    const SsrSettings*        waterSsr = &app().m_sceneWorld.ssr;
    // CPU only: water's local lights, a pass ahead of the SSR capture. Runs at execute (viewProj is
    // filled by GBuffer).
    const auto waterInputs = [&](Rg::PassContext&)
    {
        if (app().renderer().debugState().localLights && app().renderer().debugState().lightingActive() && m_scene.localLightsReady())
        {
            LocalLightCullInput in{};
            in.frustum      = &frustum;
            in.cameraPos    = camPos;
            in.cameraLook   = app().m_sceneWorld.camera.GetLook();
            in.nearZ        = app().m_sceneWorld.camera.GetNearZ();
            in.viewportW    = app().renderer().width();
            in.viewportH    = app().renderer().height();
            in.viewProj     = &viewProj;
            in.localShadows = &m_shadowFeature.localShadowMaps();
            in.fogBoxes     = m_scene.fogOccluders();
            in.fogBoxCount  = m_scene.fogOccluderCount();
            LocalLightDrawLists lists{};
            if (gatherLocalLights(app().world(), in, lists) && lists.count > 0)
            {
                waterLightsVa   = m_scene.uploadLocalLights(app().renderer().frameIndex(), lists);
                waterLightCount = lists.waterCount;
                std::memcpy(waterIndex, lists.waterIndex, sizeof(waterIndex));
            }
        }
    };
    core.beforeSsrCapture     = CorePassHook::of(waterInputs);
    core.beforeSsrCaptureName = "SsrCapture.WaterInputs";
    const bool waterSheet = app().m_sceneWorld.water.wetChunkCount() > 0;
    if (waterSheet || !app().m_sceneWorld.water.ribbons().empty())
    {
        const auto drawWater = [&](Rg::PassContext& pass, const WaterTables& tables)
        {
            ID3D12GraphicsCommandList* const cmd = pass.cmd();
            const GpuScope waterScope(cmd, "Water", ProfileColor::Water);
            uint32_t drawIndex = 0;
            if (waterSheet)
            {
                app().m_sceneWorld.water.draw(cmd, m_water.pipeline(), app().m_sceneWorld.camera, &frustum, &app().m_sceneWorld.env, &app().renderer().debugState(), waterLightsVa, waterLightCount,
                                              waterIndex, app().renderer().frameIndex(), &tables, &m_shadowFeature.shadowMaps(), waterSsr, drawIndex, underDraw, false,
                                              m_scene.frameSetup().waterRemap, m_scene.frameSetup().fogRemap);
                drawIndex = 1;
            }
            for (const WaterWorld::WaterRibbon& stream : app().m_sceneWorld.water.ribbons())
            {
                if (drawIndex >= WaterPipeline::kMaxWaterDrawsPerFrame)
                {
                    static bool s_warned = false;
                    if (!s_warned)
                    {
                        s_warned = true;
                        DE_LOG_WARN(LogCategory::Render, "SandboxApp: water draw cap {} reached; the rest of the streams in view are not drawn (warns once)", WaterPipeline::kMaxWaterDrawsPerFrame);
                    }
                    break;
                }
                WaterParams streamParams = app().m_sceneWorld.water.params();
                streamParams.flowSpeed = stream.flowSpeed;
                if (drawStreamRibbon(cmd, m_water.pipeline(), stream.mesh, stream.bounds, streamParams, app().m_sceneWorld.camera, &frustum, &app().renderer().debugState(),
                                     app().m_sceneWorld.water.time(), app().renderer().frameIndex(), drawIndex, &tables, &m_shadowFeature.shadowMaps(), waterSsr, &app().m_sceneWorld.terrain.coarse(),
                                     &app().m_sceneWorld.env, m_scene.frameSetup().waterRemap, m_scene.frameSetup().fogRemap))
                    ++drawIndex;
            }
        };
        frame.declare(PassId::Water, [&, drawWater](FeatureBuilder& b) { m_water.addWaterPasses(b, app().renderer(), drawWater); });
    }

    CloudFrameInputs clouds;
    clouds.world              = &app().world();
    clouds.camera             = &app().m_sceneWorld.camera;
    clouds.viewProj           = &viewProj;
    clouds.frame.sunDir       = app().m_sceneWorld.env.lightDir();
    clouds.frame.sunColor     = app().m_sceneWorld.env.lightColor();
    clouds.frame.ambientColor = app().m_sceneWorld.env.ambientColor();
    clouds.frame.time         = app().m_sceneWorld.cloudTime;
    clouds.frame.lod          = app().m_frame.cloudLod();
    m_sky.clouds.setFrameInputs(clouds);

    bool lateDepthWrite = false;
    const auto drawBody       = [&](Rg::PassContext& pass, D3D12_GPU_DESCRIPTOR_HANDLE sceneTable, const WorldDrawContext& worldDraws)
    {
        ID3D12GraphicsCommandList* const cmd   = pass.cmd();
        const Entity                     body  = app().possessedBody();
        const TransformComponent*        xf    = body.valid() ? app().world().get<TransformComponent>(body) : nullptr;
        const ModelComponent*            mc    = body.valid() ? app().world().get<ModelComponent>(body) : nullptr;
        const Model*                     model = (mc && xf) ? app().assets().find<Model>(mc->modelAssetID) : nullptr;
        if (xf && model && gpu.retainModel(app().assets(), *model))
        {
            const Matrix4f      worldMat = makeWorldMatrix(*xf);
            AnimGraphComponent* ag       = app().world().get<AnimGraphComponent>(body);
            const AnimPose*     pose     = model->skinned() ? skinnedPose(*model, ag) : nullptr;
            if (ag)
            {
                ag->prevWorld      = worldMat;
                ag->prevWorldValid = true;
            }
            lateDepthWrite = features.camouflage.pipeline().drawModel(cmd, sceneTable, app().renderer().width(), app().renderer().height(), gpu, worldDraws.skinRing, *model, pose, worldMat, viewProj, camPos,
                                                               app().m_sceneWorld.cloudTime, fill);
        }
    };
    // Lives until after execute(): the copy pass reads these, and viewProj, when it records.
    CamouflageBodyBounds camoBody{};
    if (app().m_vision.camouflage)
    {
        const Entity              body  = app().possessedBody();
        const TransformComponent* xf    = body.valid() ? app().world().get<TransformComponent>(body) : nullptr;
        const ModelComponent*     mc    = body.valid() ? app().world().get<ModelComponent>(body) : nullptr;
        const Model*              model = (mc && xf) ? app().assets().find<Model>(mc->modelAssetID) : nullptr;
        if (xf && model)
        {
            // The copy pass projects these bounds when it records, after the G-buffer
            // has written this frame's camera into viewProj. Posed joint boxes cover a
            // skinned body; if the pose or a part cannot be bounded, the copy is the whole target.
            if (model->skinned())
            {
                const AnimPose* pose  = skinnedPose(*model, app().world().get<AnimGraphComponent>(body));
                AABox3f         posed = AABox3f::Empty();
                if (!pose || !camouflagePosedBodyBounds(*model, pose, posed))
                    features.camouflage.setFrameCopyRect(CamouflageCopyRect{ CamouflageCopyKind::Full });
                else
                {
                    camoBody = CamouflageBodyBounds{ posed, makeWorldMatrix(*xf) };
                    features.camouflage.setFrameCopyBodies(&camoBody, 1, &viewProj, app().renderer().width(), app().renderer().height());
                }
            }
            else
            {
                camoBody = CamouflageBodyBounds{ model->bounds(), makeWorldMatrix(*xf) };
                features.camouflage.setFrameCopyBodies(&camoBody, 1, &viewProj, app().renderer().width(), app().renderer().height());
            }
        }
        else
            features.camouflage.setFrameCopyRect(CamouflageCopyRect{ CamouflageCopyKind::Empty });
    }
    features.camouflage.setFrameDraw(app().m_vision.camouflage ? CamouflageFeature::Draw::of(drawBody) : CamouflageFeature::Draw{});

    const auto drawTranslucent = [&](Rg::PassContext& pass, const WorldDrawContext& worldDraws) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        const GpuScope translucent(cmd, "Translucent", ProfileColor::Translucent);
        MeshFrameConstants lit{};
        lit.lightDirWS[0] = app().m_sceneWorld.env.lightDir().x;
        lit.lightDirWS[1] = app().m_sceneWorld.env.lightDir().y;
        lit.lightDirWS[2] = app().m_sceneWorld.env.lightDir().z;
        lit.ambientScale  = 0.22f;
        {
            const Vector3f pbrSun = pbrSunLightColor(app().m_sceneWorld.env.lightColor());
            lit.lightColor[0]     = pbrSun.x;
            lit.lightColor[1]     = pbrSun.y;
            lit.lightColor[2]     = pbrSun.z;
        }
        lit.cameraPos[0]  = camPos.x;
        lit.cameraPos[1]  = camPos.y;
        lit.cameraPos[2]  = camPos.z;
        lit.lighting      = app().renderer().debugState().lightingActive() ? 1.0f : 0.0f;
        std::vector<Entity> translucentEntities;
        std::vector<TranslucentDraw> translucentOrder;
        app().world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
            if (!mc.visible || app().camouflageHides(e))
                return;
            const TransformComponent* xf = app().world().get<TransformComponent>(e);
            const Model* model = app().assets().find<Model>(mc.modelAssetID);
            if (!xf || xf->scale.MagnitudeSqrd() < 1.0e-12f || !model || !model->hasTranslucent() || !gpu.retainModel(app().assets(), *model))
                return;
            const Matrix4f worldMat = makeWorldMatrix(*xf);
            if (model->skinned() && !skinnedPose(*model, app().world().get<AnimGraphComponent>(e)))
                return;
            TranslucentDraw draw;
            draw.user      = static_cast<uint32_t>(translucentEntities.size());
            draw.worldAabb = model->bounds().IsValid() ? model->bounds().Transformed(worldMat) : AABox3f::Empty();
            translucentEntities.push_back(e);
            translucentOrder.push_back(draw);
        });
        sortTranslucent(translucentOrder.data(), static_cast<uint32_t>(translucentOrder.size()), app().m_sceneWorld.camera.GetView());
        for (const TranslucentDraw& draw : translucentOrder)
        {
            const Entity e = translucentEntities[draw.user];
            const ModelComponent* mc = app().world().get<ModelComponent>(e);
            const TransformComponent* xf = app().world().get<TransformComponent>(e);
            const Model* model = (mc && xf) ? app().assets().find<Model>(mc->modelAssetID) : nullptr;
            if (!xf || !model || !gpu.retainModel(app().assets(), *model))
                continue;
            const Matrix4f worldMat = makeWorldMatrix(*xf);
            if (model->skinned())
            {
                const AnimPose* pose = skinnedPose(*model, app().world().get<AnimGraphComponent>(e));
                if (!pose)
                    continue;
                drawSkinnedModelForward(cmd, gpu, worldDraws.skinnedTransparent, worldDraws.meshTransparent, m_shadowFeature.shadowMaps(), worldDraws.skinRing, *model, true, *pose, worldMat, viewProj,
                                        lit, fill);
            }
            else
                drawModelForward(cmd, gpu, worldDraws.meshTransparent, m_shadowFeature.shadowMaps(), *model, true, worldMat, viewProj, lit, fill);
        }
    };
    core.translucent = CoreDrawHook::of(drawTranslucent);

    const auto drawOverlays = [&](Rg::PassContext& pass) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        if (app().m_chaseOk && (app().m_demo.demoScene() || app().m_showDevTools))
        {
            const GpuScope paths(cmd, "Path Debug", ProfileColor::DebugOverlay);
            app().m_chase.drawPaths(cmd, app().renderer(), viewProj);
        }
        m_walkDebug.draw(cmd, app().renderer(), AI::walkabilityMeshSource(&app().m_chase.ai().walkability()), viewProj);
        app().m_demo.drawSkeletonOverlay(cmd, viewProj);
        m_scene.drawDecalVolumes(cmd, app().renderer(), app().m_chase.linePipeline(), viewProj);
    };
    frame.declare(PassId::DebugOverlays, [&, drawOverlays](FeatureBuilder& b) { m_scene.addHdrOverlayPasses(b, app().renderer(), "DebugOverlays", drawOverlays); });

    const auto drawParticles = [&](Rg::PassContext& pass, D3D12_CPU_DESCRIPTOR_HANDLE depthSrv, D3D12_CPU_DESCRIPTOR_HANDLE attribSrv) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        const GpuScope particles(cmd, "Particles", ProfileColor::Particles);
        app().m_frame.gpuParticles().simulateAndDraw(cmd, app().renderer(), app().m_sceneWorld.camera, app().world(), app().assets(), lateDepthWrite,
                                                     GpuParticleFrame{ &pass, depthSrv, attribSrv });
        app().m_frame.particles().beginFrame(app().renderer().frameIndex());
    if (app().m_play.feedback().blood.aliveCount() > 0)
        app().m_frame.particles().draw(cmd, app().m_sceneWorld.camera, app().m_play.feedback().blood, false);
    app().world().each<ParticleEmitterComponent>([&](Entity, ParticleEmitterComponent& pe) {
        if (!pe.runtime)
            return;
        const Material* sprite = nullptr;
        if (const Material* mat = app().assets().find<Material>(pe.matAssetID))
        {
            gpu.retainMaterial(app().assets(), *mat);
            sprite = mat;
        }
        app().m_frame.particles().draw(cmd, app().m_sceneWorld.camera, *pe.runtime, pe.runtime->desc().additiveBlend, sprite);
    });
    if (WeaponLoadout* wFx = app().localWeapons(); wFx && wFx->projectile().impactEmitter().aliveCount() > 0)
        app().m_frame.particles().draw(cmd, app().m_sceneWorld.camera, wFx->projectile().impactEmitter(), true);
    app().m_frame.leafRenderer().draw(cmd, app().m_sceneWorld.camera, app().m_sceneWorld.leafField);

        if (!app().deferredDecals())
            app().m_play.feedback().splats.draw(cmd, app().m_sceneWorld.camera);
    };
    frame.declare(PassId::Particles,
                  [&, drawParticles](FeatureBuilder& b)
                  {
                      GpuParticleSystem& gpu = app().m_frame.gpuParticles();
                      gpu.addDepthCopyPass(b, app().renderer());
                      addParticlesPasses(b, app().renderer(), drawParticles, &gpu.simFrame());
                  });

    if (underDraw > 0.0f && m_water.underwater().isValid())
    {
        const auto underFrame = [&](Rg::PassContext&)
        {
            UnderwaterFrame under{};
            copyMatrix(under.invViewProj, viewProj.Inverse());
            under.cameraPos[0] = camPos.x;
            under.cameraPos[1] = camPos.y;
            under.cameraPos[2] = camPos.z;
            under.waterLevel   = app().m_sceneWorld.water.params().waterLevel;
            under.amount       = underDraw;
            return under;
        };
        // The water surface seen from below.
        const auto drawCeiling = [&](Rg::PassContext& pass, const WaterTables& tables)
        {
            app().m_sceneWorld.water.draw(pass.cmd(), m_water.pipeline(), app().m_sceneWorld.camera, &frustum, &app().m_sceneWorld.env, &app().renderer().debugState(), waterLightsVa, waterLightCount,
                                          waterIndex, app().renderer().frameIndex(), &tables, &m_shadowFeature.shadowMaps(), waterSsr, 0, underDraw, true,
                                          m_scene.frameSetup().waterRemap, m_scene.frameSetup().fogRemap);
        };
        frame.declare(PassId::Underwater, [&, underFrame, drawCeiling](FeatureBuilder& b) { m_water.addUnderwaterPasses(b, app().renderer(), underFrame, drawCeiling, frame.view().setup); });
    }

    // Post (a core feature): the player's post settings and auto exposure, with the echo image as
    // the declared HDR passes ahead of it (game content).
    TonemapSettings postFx = app().playerPostFx();
    postFx.mode            = useAcesTonemap(app().renderer()) ? 1.0f : 0.0f;
    CoreAutoExposure exposure;
    exposure.state       = &app().m_frame.autoExposureState();
    exposure.result      = &app().m_frame.autoExposureResult();
    exposure.settings    = &app().m_frame.autoExposure();
    exposure.envExposure = app().m_sceneWorld.env.exposure();
    exposure.expected    = app().m_sceneWorld.env.expectedMetered();
    exposure.dt          = app().m_frameDt;
    // A vision picture, echolocation, and the underwater column swing the meter. Hold the correction while any is on.
    exposure.hold        = visionPictureActive(features.vision.decision(), app().m_vision.echo) || app().m_play.runtime().underAmount > 0.0f;
    core.post            = &postFx;
    core.viewProj        = &viewProj;
    core.autoExposure    = &exposure;
    // Echolocation as declared passes ahead of Post: a snapshot on chirp frames, then the composite
    // while a snapshot is held. Both declare every resource they touch, so async compute stays on.
    // viewProj and camPos are written by the GBuffer pass body, after every pass is declared: the
    // execute lambdas read them through pointers when they run, never as declare-time copies.
    const auto echoPasses = [&](FeatureBuilder& b, const CorePostInputs& in) -> Rg::TextureHandle
    {
        const Matrix4f* const   frameViewProj = &viewProj;
        const Vector3f* const   frameCamPos   = &camPos;
        EchoPipeline&           echo     = features.echo.pipeline();
        const Rg::TextureHandle snapshot = echo.importSnapshot(b.graph(), app().renderer());
        if (!snapshot.valid())
            return in.hdr;
        Renderer* const   rr      = &app().renderer();
        const bool        capture = app().m_vision.echoCapture && in.attrib.valid();
        Rg::TextureHandle snap    = snapshot;
        if (capture)
        {
            b.addPass<EchoSnapshotPass>(
                "Post.Echo.Snapshot",
                [&](Rg::PassBuilder& pb, EchoSnapshotPass& d)
                {
                    d    = EchoPipeline::declareSnapshot(pb, in.attrib, in.depth, snapshot);
                    snap = d.snapshot;
                },
                [this, rr, frameViewProj, frameCamPos](Rg::PassContext& c, const EchoSnapshotPass& d)
                {
                    EchoSnapshotFrame snapFrame{};
                    copyMatrix(snapFrame.invViewProj, frameViewProj->Inverse());
                    snapFrame.cameraPos[0] = frameCamPos->x;
                    snapFrame.cameraPos[1] = frameCamPos->y;
                    snapFrame.cameraPos[2] = frameCamPos->z;
                    if (!features.echo.pipeline().drawSnapshot(c, d, *rr, snapFrame))
                        return;
                    app().m_vision.echoChirpViewProj = *frameViewProj;
                    app().m_vision.echoChirpPos      = *frameCamPos;
                    app().m_vision.echoHaveChirp     = true;
                    app().m_vision.echoCapture       = false;
                });
        }
        if (!(capture || (app().m_vision.echoHaveChirp && echo.hasSnapshot())))
            return in.hdr;
        // Ping-pong: the composite reads HDR and writes every pixel of the second target, which Post
        // then reads. Without that target or the descriptor ring Post reads HDR unchanged.
        const Rg::TextureHandle target = echo.importHdr(b.graph(), *rr);
        if (!target.valid() || !rr->descriptorRing())
            return in.hdr;
        Rg::TextureHandle out = in.hdr;
        b.addPass<EchoCompositePass>(
            "Post.Echo",
            [&](Rg::PassBuilder& pb, EchoCompositePass& d)
            {
                d   = EchoPipeline::declareComposite(pb, snap, in.depth, in.hdr, target);
                out = d.hdr;
            },
            [this, rr, capture, frameViewProj](Rg::PassContext& c, const EchoCompositePass& d)
            {
                // The chirp's camera is the one the snapshot pass stored (this frame or an earlier one).
                // With no chirp yet the composite still runs as a pass-through: it is the target's only writer.
                EchoCompositeFrame comp{};
                copyMatrix(comp.currInvViewProj, frameViewProj->Inverse());
                if (app().m_vision.echoHaveChirp)
                    copyMatrix(comp.chirpViewProj, app().m_vision.echoChirpViewProj);
                comp.chirpCamera[0] = app().m_vision.echoChirpPos.x;
                comp.chirpCamera[1] = app().m_vision.echoChirpPos.y;
                comp.chirpCamera[2] = app().m_vision.echoChirpPos.z;
                float radius        = Math::Min(app().m_vision.echoChirpAge * features.echo.chirp().speedMetersPerSec, features.echo.chirp().rangeMeters);
                if (capture && !app().m_vision.echoCapture)
                    radius = Math::Max(radius, EchoPipeline::kEdgeMeters);
                comp.radius   = radius;
                comp.strength = app().m_vision.echoHaveChirp ? app().m_vision.echo : 0.0f;
                comp.maxRange = features.echo.chirp().rangeMeters;
                features.echo.pipeline().drawComposite(c, d, *rr, comp);
            });
        return out;
    };
    if (app().m_vision.echo > 0.0f && features.echo.isValid())
    {
        core.beforePostPasses = CorePassDeclare::of(echoPasses);
    }

    const bool       movieBlocks = app().m_movie.blocksWorld();
    DebugTileRequest tiles;
    if (!movieBlocks)
    {
        tiles.gbuffer     = app().m_showGBuffer;
        tiles.velocity    = app().m_showVelocity;
        tiles.ssao        = app().renderer().debugState().ssaoDebug == 1;
        tiles.ssrFull     = app().renderer().debugState().ssrDebug == 1;
        tiles.ssrConf     = app().renderer().debugState().ssrDebug == 2;
        tiles.depth       = app().m_showDepth;
        tiles.sunShadow   = app().m_showShadowMaps;
        tiles.localShadow = app().renderer().debugState().shadowMapTiles;
        core.debugTiles   = &tiles;
    }
    m_scene.setCoreFrame(core);
    // ImGui, the movie and the HUD stay after the graph until Phase 7; endFrame still presents.
    (void)frame.execute("Sandbox");
    // After execute: the Gtao/Ssr passes read last frame's view-proj while the graph records.
    m_scene.endCameraFrame(app().m_sceneWorld.camera, viewProj);

    Health* hudHp = app().localHealth();
    const Entity hudBody = app().possessedBody();
    const HudTagComponent* hudTag = hudBody.valid() ? app().world().get<HudTagComponent>(hudBody) : nullptr;
    const bool showHealth = !movieBlocks && !app().m_hud.m_menu.visible() && hudHp && hudTag && hudTag->kind == HudKind::HealthBar;
    const bool showCrosshair = !movieBlocks && !app().m_hud.m_menu.visible() && hudHp && hudHp->alive() && !app().m_play.simPaused() && !app().m_dialogue.locksWorld();

    app().renderer().stats().drawCalls = app().m_sceneWorld.terrain.lastDrawCalls() + app().m_sceneWorld.water.lastDrawCalls() + meshDraws + 1;
    app().renderer().stats().triangles =
        app().m_sceneWorld.terrain.lastTriangles() + app().m_sceneWorld.water.lastTriangles() + meshDraws * (app().m_demo.cubeMesh().indexCount() / 3);

    app().m_movie.draw(app().renderer());
    if (!app().frameCaptureActive())
        app().m_hud.m_rml.render(app().renderer());
    if (app().m_hud.m_imgui.isReady() && app().m_hud.m_menu.visible())
    {
        app().m_hud.drawMainMenu();
        app().m_hud.m_imgui.render(app().renderer());
    }
    else if (app().m_hud.m_imgui.isReady() && !app().m_hud.m_menu.visible() && app().frameCaptureActive())
    {
        // Frame capture: the baseline PNG is the 3D frame with no HUD, pause card or panels.
        app().m_hud.m_imgui.render(app().renderer());
    }
    else if (app().m_hud.m_imgui.isReady() && !app().m_hud.m_menu.visible())
    {
        app().m_hud.drawNpcInfoOverlay();
        app().m_hud.drawGuardAwareness();
        app().m_hud.drawGuardSpeech();
        app().m_hud.drawDialogue();
        app().m_hud.drawArmorHud();
        if (!movieBlocks)
        {
            const ImGuiViewport* aimVp = ImGui::GetMainViewport();
            const float          vpW   = aimVp ? aimVp->Size.x : 0.0f;
            const float          vpH   = aimVp ? aimVp->Size.y : 0.0f;
            AimHudState          aim   = app().m_play.aimHud(app().m_sceneWorld.camera, vpW, vpH);
            aim.showReticle           = showCrosshair;
            drawAimHud(aim);
        }
        if (showHealth)
            drawHealthBar(hudHp->ratio());
        app().m_hud.drawStaminaBar();
        app().m_hud.drawQuestHud();
        app().m_hud.drawUpgradeHint();
        app().m_hud.drawAlarm();
        app().m_hud.drawBreathBar();
        app().m_hud.drawPickupLabels();
        app().m_hud.drawTargetMarker();
        app().m_hud.drawDefenseText();
        if (app().m_showProfiler)
            app().m_hud.drawProfiler();
        if (app().m_play.simPaused())
            app().m_hud.drawPauseOverlay();
        if (app().m_showDevTools)
            app().m_hud.drawDevTools();
        app().m_play.setSteadyAim(app().m_steadyAim);
        if (app().m_hud.m_showJournal)
            app().m_hud.drawJournal();
        if (app().m_hud.m_showUpgrades)
            app().m_hud.drawUpgrades();
        if (app().m_showInventory)
            app().m_hud.drawInventory();
        if (app().m_hud.m_lootTarget.valid())
            app().m_hud.drawLoot();
        app().m_hud.m_imgui.render(app().renderer());
    }
    else
        app().m_hud.m_menu.draw(app().renderer());
    frameJoinRender(app().jobs(), app().renderer().frameIndex());
    app().renderer().endFrame();
}
