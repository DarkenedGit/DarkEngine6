#include "EditorApp.h"

#include "Game/CamouflageFeature.h"
#include "Game/EchoPipeline.h"
#include "Play/ShadowCasters.h"

#include "Editor/EditorInternals.h"
#include "Editor/EditorObject.h"
#include "Scene/SceneFile.h"
#include "ECS/Components.h"
#include "Network/Replication.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Core/UiPalette.h"
#include "Ui/Icons.h"
#include "Ui/ImGuiTheme.h"
#include "Input/InputCodes.h"
#include "Collision/StaticCollision.h"
#include "Math/AABox3f.h"
#include "Math/AABox2f.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Sphere3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Math/Ray3f.h"
#include "Particles/ParticlePasses.h"
#include "Render/LineMesh.h"
#include "Render/MeshGen.h"
#include "Render/TaaJitter.h"
#include "Render/ModelDraw.h"
#include "Render/FrameComposer.h"
#include "Render/FrameView.h"
#include "Render/Profile.h"
#include "Render/MaterialSurface.h"
#include "Render/GpuUpload.h"
#include "Render/Frustum3f.h"
#include "Assets/Material.h"
#include "Assets/Model.h"
#include "Character/HealthComponent.h"
#include "Gameplay/ThrowableBelt.h"
#include "Weapons/WeaponLoadoutComponent.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"
#include "Sky/CloudVolume.h"
#include "Terrain/TerrainLodFile.h"
#include "Sky/Environment.h"
#include "AI/WalkabilityMesh.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::EditorDetail;
using namespace Math;

namespace
{
    struct EditorShadowUser
    {
        EditorApp* app = nullptr;
        const FrameEntitySet* acceptedProp = nullptr;
    };
}

bool EditorApp::camouflageHides(Entity e) const
{
    if (!m_vision.camouflage || !e.valid())
        return false;
    return m_playPlayer.valid() && e.id() == m_playPlayer.id();
}

bool EditorApp::skipShadowModel(void* user, Entity e)
{
    auto* ctx = static_cast<EditorShadowUser*>(user);
    if (!ctx || !ctx->app)
        return false;
    return ctx->app->camouflageHides(e);
}

void EditorApp::drawPrimitiveShadowCasters(void* user, ID3D12GraphicsCommandList* cmd, const Matrix4f& lightViewProj, const Frustum3f& frustum, bool recordThisView)
{
    auto* ctx = static_cast<EditorShadowUser*>(user);
    if (!ctx || !ctx->app)
        return;
    if (!capturingShadowCasters() && !cmd)
        return;
    EditorApp& app = *ctx->app;
    app.world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
        if (!editorShownInMode(so.source, "3d"))
            return;
        const auto* xf = app.world().get<TransformComponent>(e);
        const Mesh* mesh = app.meshForObject(so.source, so.netStandIn);
        if (!xf || !mesh || !mesh->valid() || app.world().get<LocalLightComponent>(e))
            return;
        const Matrix4f worldMat = makeWorldMatrix(*xf);
        // CreateCube(1) and CreateSphere(0.5) both occupy ±0.5.
        const AABox3f local(Vector3f(-0.5f, -0.5f, -0.5f), Vector3f(0.5f, 0.5f, 0.5f));
        if (!frustum.Intersects(local.Transformed(worldMat)))
            return;
        if (recordThisView && ctx->acceptedProp && ctx->acceptedProp->contains(e.id()))
            return;
        if (capturingShadowCasters())
        {
            pushShadowCaster(mesh, worldMat);
            return;
        }
        const Matrix4f wvp = worldMat * lightViewProj;
        app.m_shadowFeature.shadowMaps().pipeline().setWvp(cmd, wvp.m_afEntry);
        mesh->draw(cmd);
    });
}

WeaponLoadout* EditorApp::playWeapons()
{
    if (!m_playMode || !m_playPlayer.valid() || !world().alive(m_playPlayer))
        return nullptr;
    WeaponLoadoutComponent* wlc = world().get<WeaponLoadoutComponent>(m_playPlayer);
    if (!wlc || !wlc->loadout)
        return nullptr;
    return wlc->loadout.get();
}

void EditorApp::submitPlayProjectiles(std::vector<int>& rejected)
{
    WeaponLoadout* weapons = playWeapons();
    if (!weapons)
        return;
    GpuResourceCache& gpu    = renderer().gpuResources();
    const Model* tracer = assets().find<Model>(m_tracerModelId);
    if (!tracer || !tracer->hasOpaque() || !gpu.retainModel(assets(), *tracer))
        return;
    GpuModel* gm = gpu.model(tracer->id);
    if (!gm)
        return;

    const float scale = weapons->projectile().desc().radius * 2.0f;
    int         shot  = 0;
    for (const LiveProjectile& s : weapons->projectile().live())
    {
        const int index = shot++;
        if (!s.alive)
            continue;
        const Matrix4f worldMat = Matrix4f::ScaleMatrixXYZ(scale, scale, scale) * Matrix4f::TranslationMatrix(s.position.x, s.position.y, s.position.z);
        const Matrix4f prev     = Matrix4f::ScaleMatrixXYZ(scale, scale, scale) * Matrix4f::TranslationMatrix(s.prevPosition.x, s.prevPosition.y, s.prevPosition.z);
        if (!m_drawList.submitStaticModel(gpu, *gm, worldMat, StaticPopulation::Projectiles, false, tracer->bounds(), &prev))
            rejected.push_back(index);
    }
}

void EditorApp::drawPlayProjectiles(ID3D12GraphicsCommandList* cmd, MeshPipeline& mesh, const Matrix4f& viewProj, const Matrix4f& prevViewProj, bool instanced, const std::vector<int>* rejectedShots)
{
    WeaponLoadout* weapons = playWeapons();
    const Model* model = assets().find<Model>(m_tracerModelId);
    if (!cmd || !weapons || !model || !model->hasOpaque())
        return;

    bool any = false;
    for (const LiveProjectile& s : weapons->projectile().live())
    {
        if (s.alive)
        {
            any = true;
            break;
        }
    }
    if (!any)
        return;

    GpuResourceCache& gpu = renderer().gpuResources();
    if (!instanced && !gpu.retainModel(assets(), *model))
        return;

    const GpuScope  projectiles(cmd, "Projectiles", ProfileColor::Projectiles);
    const float     scale = weapons->projectile().desc().radius * 2.0f;
    const DebugFill fill  = renderer().debugState().fill;
    auto            drawShot = [&](const LiveProjectile& s) {
        const Matrix4f worldMat = Matrix4f::ScaleMatrixXYZ(scale, scale, scale) * Matrix4f::TranslationMatrix(s.position.x, s.position.y, s.position.z);
        drawModelOpaqueGBuffer(cmd, gpu, mesh, *model, worldMat, viewProj, prevViewProj, fill);
    };

    if (instanced)
    {
        m_drawList.recordOpaque(cmd, gpu, ViewId{ 0 }, StaticPopulation::Projectiles);
        if (!rejectedShots || rejectedShots->empty() || !gpu.retainModel(assets(), *model))
            return;
        int shot = 0;
        for (const LiveProjectile& s : weapons->projectile().live())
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
            if (rejected)
                drawShot(s);
        }
        return;
    }

    for (const LiveProjectile& s : weapons->projectile().live())
    {
        if (s.alive)
            drawShot(s);
    }
}

void EditorApp::renderScene3D()
{
    m_foliagePipeline.setWind(m_sceneWorld.wind, m_sceneWorld.windClock.time, m_sceneWorld.windClock.prevTime);
    GpuResourceCache& gpu = renderer().gpuResources();
    m_camera.ClearSubpixelJitter();
    Vector3f lightDir{};
    Vector3f sunColor{};
    Vector3f ambientColor{};
    gatherEditorLighting(lightDir, sunColor, ambientColor);
    const float ambientScale = (ambientColor.x + ambientColor.y + ambientColor.z) * (1.0f / 3.0f);
    const bool drawTerrain = m_haveTerrain && m_terrainMaterial.isValid() && m_terrainPipeline.isValid();
    const Frustum3f cameraCull(m_camera.GetCullViewProj());
    const bool selectLocalShadows = renderer().debugState().localLights
        && renderer().debugState().lightingActive();
    FrameComposer&  frame = m_frameComposer;
    FrameView       view;
    // m_vision stays across Stop so the next Play keeps its toggles. The picture is play and
    // capture only. setFrame keeps the last modes until this frame writes them.
    const bool playVision = m_playMode || frameCaptureActive();
    // Echolocation strobes: no TAA / GTAO / SSR history from (or into) a held frame, no motion blur.
    view.holdTemporal     = playVision && m_vision.echo > 0.0f;
    view.debug            = &renderer().debugState();
    const float infrared    = playVision ? m_vision.infrared : 0.0f;
    const float ultraviolet = playVision ? m_vision.ultraviolet : 0.0f;
    m_features.vision.setFrame({ { infrared, ultraviolet }, &m_camera, m_sceneWorld.env.sunDir() });
    const FrameSetup setup = frame.resolveSetup(view);
    m_scene.setFrameSetup(setup);
    m_shadowFeature.updateLocal(world(), m_camera, cameraCull, renderer().frameIndex(), selectLocalShadows, setup);
    if (m_playMode)
    {
        const FacilityState& facility = m_play.facility();
        m_scene.setFogOccluders(facility.blocks, facility.blockCount);
    }
    else
        m_scene.setFogOccluders(nullptr, 0);
    AABox3f sceneBounds = drawTerrain
        ? m_sceneWorld.terrain.shadowBounds(m_camera)
        : AABox3f(Vector3f(-22.0f, -2.0f, -22.0f), Vector3f(22.0f, 16.0f, 22.0f));
    world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent&) {
        if (const auto* xf = world().get<TransformComponent>(e))
            sceneBounds.ExpandToInclude(xf->position);
    });
    m_shadowFeature.updateDirectional(m_camera, lightDir, sceneBounds, 0.8f, 0.20f, renderer().frameIndex(), setup);

    const bool instanceStatic = m_drawList.gpuReady() && renderer().debugState().instancedStatic && renderer().debugState().fill == DebugFill::Solid;
    const bool instanceSkinned = instanceStatic && m_skinnedInstances.isValid();
    m_acceptedProp.clear();
    m_acceptedModel.clear();
    m_acceptedSkinned.clear();
    m_rejectedShots.clear();
    FrameEntitySet& acceptedProp = m_acceptedProp;
    FrameEntitySet& acceptedModel = m_acceptedModel;
    FrameEntitySet& acceptedSkinned = m_acceptedSkinned;
    std::vector<int>& rejectedShots = m_rejectedShots;
    if (instanceStatic)
    {
        m_drawList.beginFrame(renderer().frameIndex());
        m_drawList.setIndirect(renderer().debugState().instancedIndirect);
        const AABox3f propLocal(Vector3f(-0.5f, -0.5f, -0.5f), Vector3f(0.5f, 0.5f, 0.5f));
        world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
            if (!editorShownInMode(so.source, "3d"))
                return;
            const auto* xf = world().get<TransformComponent>(e);
            const Mesh* mesh = meshForObject(so.source, so.netStandIn);
            if (!xf || !mesh || !mesh->valid() || world().get<LocalLightComponent>(e))
                return;
            RenderItem item;
            item.mesh       = mesh;
            item.kind       = RenderItemKind::Static;
            item.population = StaticPopulation::OpaqueMeshes;
            item.world      = makeWorldMatrix(*xf);
            item.prevWorld  = item.world;
            item.worldAabb  = propLocal.Transformed(item.world);
            item.castShadow = true;
            float cr = so.color[0];
            float cg = so.color[1];
            float cb = so.color[2];
            if (m_selected.valid() && m_selected.id() == e.id())
            {
                cr = cr * 0.55f + 1.0f * 0.45f;
                cg = cg * 0.55f + 0.85f * 0.45f;
                cb = cb * 0.55f + 0.20f * 0.45f;
            }
            item.color[0] = cr;
            item.color[1] = cg;
            item.color[2] = cb;
            float emissive = 0.0f;
            item.material  = NULL_ASSET;
            float alphaModeMask = 0.0f;
            const Material* surfaceMat = nullptr;
            if (const MeshComponent* mc = world().get<MeshComponent>(e))
            {
                emissive = mc->emissive;
                if (const Material* mat = assets().find<Material>(mc->matAssetID))
                {
                    gpu.retainMaterial(assets(), *mat);
                    surfaceMat    = mat;
                    item.material = mat->id;
                }
            }
            if (!surfaceMat && m_propMaterial && m_propMaterial->isValid())
            {
                gpu.ensureMaterial(m_propMaterial);
                surfaceMat    = m_propMaterial.get();
                item.material = m_propMaterial->id;
            }
            if (surfaceMat)
            {
                MeshGBufferConstants surface{};
                applyMaterialSurface(*surfaceMat, surface);
                alphaModeMask = surface.alphaModeMask;
                emissive      = Max(emissive, surfaceMat->emissive());
            }
            item.color[3]  = emissive;
            item.alphaMask = alphaModeMask > 0.5f;
            if (m_drawList.submit(item))
                acceptedProp.insert(e.id());
        });
        world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
            if (!mc.visible || camouflageHides(e))
                return;
            const auto* xf = world().get<TransformComponent>(e);
            const Model* model = assets().find<Model>(mc.modelAssetID);
            if (!xf || !model || !model->valid() || !model->hasOpaque() || !gpu.retainModel(assets(), *model))
                return;
            GpuModel* gm = gpu.model(model->id);
            if (!gm)
                return;
            const Matrix4f worldMat = makeWorldMatrix(*xf);
            if (m_drawList.submitStaticModel(gpu, *gm, worldMat, StaticPopulation::OpaqueModels, mc.castShadow, model->bounds(), nullptr))
                acceptedModel.insert(e.id());
            if (instanceSkinned && model->skinned())
            {
                const AnimGraphComponent* ag = world().get<AnimGraphComponent>(e);
                const AnimPose* pose = skinnedPose(*model, ag);
                Matrix4f prevW = worldMat;
                if (ag && ag->prevWorldValid)
                    prevW = ag->prevWorld;
                if (submitSkinnedModelOpaque(m_skinnedInstances, gpu, *gm, pose, worldMat, prevW, StaticPopulation::OpaqueModels, mc.castShadow, model->bounds()))
                    acceptedSkinned.insert(e.id());
            }
        });
        submitPlayProjectiles(rejectedShots);
    }

    // A point light culls foliage once against its range sphere and redraws that list on each face.
    // Views are built here. ShadowFeature dispatches them in execute order.
    const bool gpuCull       = instanceStatic && renderer().debugState().instancedIndirect && m_drawList.cullReady();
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
            const Matrix4f camVp   = m_scene.beginCameraFrame(m_camera, renderer());
            const Matrix4f camPrev = m_scene.havePrevViewProj() ? m_scene.prevViewProj() : camVp;
            float drawVp[16];
            float drawPrev[16];
            copyMatrix(drawVp, camVp);
            copyMatrix(drawPrev, camPrev);
            m_drawList.buildView(Frustum3f(m_camera.GetCullViewProj()), drawVp, drawPrev, RenderPassKind::GBuffer, ViewId{ 0 });
        }
    }

    ShadowCasterHost shadowHost{};
    shadowHost.renderer          = &renderer();
    shadowHost.world             = &world();
    shadowHost.assets            = &assets();
    shadowHost.gpu               = &gpu;
    shadowHost.shadows           = &m_shadowFeature.shadowMaps();
    shadowHost.drawList          = &m_drawList;
    shadowHost.skinned           = &m_skinnedInstances;
    shadowHost.skinnedShadow     = m_shadowFeature.skinnedShadowPipeline();
    shadowHost.skinRing          = m_shadowFeature.skinRing();
    shadowHost.terrain           = &m_sceneWorld.terrain;
    shadowHost.foliage           = &m_foliagePipeline;
    shadowHost.foliagePrototypes = &m_foliagePrototypes;
    shadowHost.foliageRecords    = &m_sceneWorld.foliage;
    shadowHost.foliageDensity    = &m_sceneWorld.foliageDensity;
    shadowHost.camera            = &m_camera;
    shadowHost.ground            = &m_groundMesh;
    // CreateGroundPlane(40, 0, 10) is the ±20 square on Y=0.
    shadowHost.groundBounds      = AABox3f(Vector3f(-20.0f, 0.0f, -20.0f), Vector3f(20.0f, 0.0f, 20.0f));
    shadowHost.drawTerrain       = drawTerrain;
    shadowHost.allowGround       = m_showSolid;
    shadowHost.instanceStatic    = instanceStatic;
    shadowHost.instanceSkinned   = instanceSkinned;
    shadowHost.foliageActive     = m_haveTerrain;
    shadowHost.acceptedModel     = &acceptedModel;
    shadowHost.acceptedSkinned   = &acceptedSkinned;
    shadowHost.jobs              = &jobs();
    shadowHost.skipModel         = &EditorApp::skipShadowModel;
    shadowHost.drawPrimitives    = &EditorApp::drawPrimitiveShadowCasters;
    EditorShadowUser shadowUser{ this, &acceptedProp };
    shadowHost.user = &shadowUser;
    // The FrameCull, Shadows and LocalShadows entries are the registered ShadowFeature; it reads
    // this frame's casters when the graph executes.
    GameplayShadowCasters shadowCasters(shadowHost);
    m_shadowFeature.setFrame(shadowFrameOf(shadowHost, &shadowCasters));

    // The frame graph drives the frame: each entry is declared (or set, for the opaque ones left)
    // here in recording order and run by frame.execute() below in feature-list order, which is also
    // the order check. A pass body runs after this setup code, so it captures only function-scope
    // state; values that cross passes are declared here and filled in order.
    frame.setAsyncCompute(renderer().debugState().asyncCompute);
    uint32_t           featureCount = 0;
    const FeaturePass* featureList  = editorFeatures(featureCount, frame.asyncComputeActive(renderer()));
    frame.begin(renderer(), view, featureList, featureCount, m_scene.frameShadows());
    m_scene.requestHistories(frame, renderer());
    m_gpuParticles.planFrame(frame, renderer(), m_camera, world());
    frame.declare(PassId::ParticleSim, [&](FeatureBuilder& b) { m_gpuParticles.addSimPass(b, renderer(), world(), assets()); });

    const bool instanceColor = instanceStatic;
    const DebugFill fill = renderer().debugState().fill;
    Matrix4f             viewProj;
    Matrix4f             prevViewProj;
    bool                 lateDepthWrite = false;
    Vector3f             camPos;
    uint32_t             draws = 0;
    LightingConstants    deferredLighting{};
    DeferredResolveInput resolve;
    const auto drawGBuffer = [&](Rg::PassContext& pass, const WorldDrawContext& worldDraws) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        viewProj     = m_scene.beginCameraFrame(m_camera, renderer());
        prevViewProj = m_scene.havePrevViewProj() ? m_scene.prevViewProj() : viewProj;
        camPos       = m_camera.GetPosition();
        const bool writeTag = m_scene.frameSetup().writeSurfaceTag;
        worldDraws.mesh.setWriteSurfaceTag(writeTag);
        worldDraws.skinned.setWriteSurfaceTag(writeTag);
        m_terrainPipeline.setWriteSurfaceTag(writeTag);
        m_foliagePipeline.setWriteSurfaceTag(writeTag);
        m_grassPipeline.setWriteSurfaceTag(writeTag);
        m_drawList.setWriteSurfaceTag(writeTag);
        m_skinnedInstances.setWriteSurfaceTag(writeTag);

        auto drawMesh = [&](const Mesh& mesh, const Matrix4f& world, const Material* material, float cr, float cg, float cb, float emissive = 0.0f) {
            worldDraws.mesh.bind(cmd, fill);
            if (material && material->isValid())
                gpu.bindMaterial(cmd, *material, MeshPipeline::kRootAlbedoSrv);
            const Matrix4f wvp = world * viewProj;
            MeshGBufferConstants gcb{};
            copyMatrix(gcb.worldViewProj, wvp);
            copyMatrix(gcb.world, world);
            copyMatrix(gcb.prevWorldViewProj, world * prevViewProj);
            if (material && material->isValid())
                applyMaterialSurface(*material, gcb);
            gcb.color[0] = cr;
            gcb.color[1] = cg;
            gcb.color[2] = cb;
            gcb.color[3] = Max(emissive, material && material->isValid() ? material->emissive() : 0.0f);
            worldDraws.mesh.setGBufferConstants(cmd, gcb);
            mesh.draw(cmd, fill == DebugFill::Points);
        };

        if (drawTerrain)
        {
            const Frustum3f frustum(m_camera.GetCullViewProj());
            m_sceneWorld.terrain.drawGBuffer(cmd, m_terrainPipeline, m_terrainMaterial, m_camera, &frustum, &renderer().debugState(), &prevViewProj);
            drawEditorGrass(cmd, viewProj, prevViewProj, frustum);
        }
        else if (m_showSolid && m_groundMesh.valid() && m_groundMaterial)
        {
            const GpuScope meshes(cmd, "Opaque Meshes", ProfileColor::OpaqueMeshes);
            const float* c = m_groundMaterial->baseColor();
            drawMesh(m_groundMesh, Matrix4f{}, m_groundMaterial.get(), c[0], c[1], c[2]);
        }

        if (instanceColor && !m_drawList.gpuCullActive())
        {
            float drawVp[16];
            float drawPrev[16];
            copyMatrix(drawVp, viewProj);
            copyMatrix(drawPrev, prevViewProj);
            const Frustum3f cameraFrustum(m_camera.GetCullViewProj());
            m_drawList.buildView(cameraFrustum, drawVp, drawPrev, RenderPassKind::GBuffer, ViewId{ 0 });
        }

        {
            const GpuScope meshes(cmd, "Opaque Meshes", ProfileColor::OpaqueMeshes);
            if (instanceColor)
                m_drawList.recordOpaque(cmd, gpu, ViewId{ 0 }, StaticPopulation::OpaqueMeshes);
            world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
            if (!editorShownInMode(so.source, "3d"))
                return;
            const auto* xf = world().get<TransformComponent>(e);
            if (!xf)
                return;
            const Mesh* mesh = meshForObject(so.source, so.netStandIn);
            if (!mesh || !mesh->valid() || world().get<LocalLightComponent>(e))
                return;
            const bool selected = m_selected.valid() && m_selected.id() == e.id();
            float cr = so.color[0], cg = so.color[1], cb = so.color[2];
            if (selected)
            {
                cr = cr * 0.55f + 1.0f * 0.45f;
                cg = cg * 0.55f + 0.85f * 0.45f;
                cb = cb * 0.55f + 0.20f * 0.45f;
            }
            float     emissive = 0.0f;
            const Material* material = m_propMaterial.get();
            if (const MeshComponent* mc = world().get<MeshComponent>(e))
            {
                emissive = mc->emissive;
                if (const Material* mat = assets().find<Material>(mc->matAssetID))
                {
                    gpu.retainMaterial(assets(), *mat);
                    material = mat;
                }
            }
            if (instanceColor && acceptedProp.contains(e.id()))
                return;
            drawMesh(*mesh, makeWorldMatrix(*xf), material, cr, cg, cb, emissive);
            ++draws;
        });
        }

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
            world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
                if (!mc.visible || camouflageHides(e))
                    return;
                const auto* xf = world().get<TransformComponent>(e);
                const Model* model = assets().find<Model>(mc.modelAssetID);
                if (!xf || !model || !model->hasOpaque() || !gpu.retainModel(assets(), *model))
                    return;
                const Matrix4f worldMat = makeWorldMatrix(*xf);
                const bool accepted = instanceColor && acceptedModel.contains(e.id());
                if (model->skinned())
                {
                    AnimGraphComponent* ag = world().get<AnimGraphComponent>(e);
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
                    if (!(accepted && skinnedListed))
                    {
                        if (accepted)
                            drawSkinnedModelOpaqueGBufferSkinnedOnly(cmd, gpu, worldDraws.skinned, worldDraws.mesh, worldDraws.skinRing, *model, *pose, worldMat, prevW, viewProj, prevViewProj, fill);
                        else if (skinnedListed)
                            drawModelOpaqueGBuffer(cmd, gpu, worldDraws.mesh, *model, worldMat, viewProj, prevViewProj, fill);
                        else
                            drawSkinnedModelOpaqueGBuffer(cmd, gpu, worldDraws.skinned, worldDraws.mesh, worldDraws.skinRing, *model, *pose, worldMat, prevW, viewProj, prevViewProj, fill);
                    }
                    ++draws;
                }
                else if (!accepted)
                {
                    drawModelOpaqueGBuffer(cmd, gpu, worldDraws.mesh, *model, worldMat, viewProj, prevViewProj, fill);
                    ++draws;
                }
            });
            drawPlayProjectiles(cmd, worldDraws.mesh, viewProj, prevViewProj, instanceColor, &rejectedShots);
            if (m_haveTerrain && m_sceneWorld.terrain.valid())
            {
                const Frustum3f foliageFrustum(m_camera.GetCullViewProj());
                m_foliagePipeline.drawGBuffer(cmd, renderer(), assets(), m_foliagePrototypes, m_sceneWorld.terrain, &m_sceneWorld.foliage, m_sceneWorld.foliageDensity, m_camera, viewProj, prevViewProj, foliageFrustum);
            }
        }

        {
            LightingConstants& lc = deferredLighting;
            copyMatrix(lc.invViewProj, viewProj.Inverse());
            const Vector3f cam = m_camera.GetPosition();
            lc.cameraPos[0]    = cam.x;
            lc.cameraPos[1]    = cam.y;
            lc.cameraPos[2]    = cam.z;
            lc.fogDensity      = 0.0f;
            lc.lightDirWS[0]   = lightDir.x;
            lc.lightDirWS[1]   = lightDir.y;
            lc.lightDirWS[2]   = lightDir.z;
            lc.lighting        = renderer().debugState().lightingActive() ? 1.0f : 0.0f;
            lc.lightColor[0]   = sunColor.x;
            lc.lightColor[1]   = sunColor.y;
            lc.lightColor[2]   = sunColor.z;
            lc.pbrLightColor[0] = sunColor.x;
            lc.pbrLightColor[1] = sunColor.y;
            lc.pbrLightColor[2] = sunColor.z;
            lc.emissiveGain    = 4.0f;
            lc.ambientColor[0] = ambientColor.x;
            lc.ambientColor[1] = ambientColor.y;
            lc.ambientColor[2] = ambientColor.z;
            fillIblLightingConstants(lc, m_sceneWorld.ibl, renderer().debugState().iblEnabled, renderer().debugState().iblDebug, iblGpuReady(renderer().gpuResources(), m_sceneWorld.iblImageId));
            fillSsrLightingConstants(lc, m_sceneWorld.ssr, renderer().debugState().ssrEnabled, m_scene.ssrReady());
            resolve.viewProj     = &viewProj;
            resolve.prevViewProj = &prevViewProj;
            resolve.gtao         = &m_sceneWorld.ssao;
            resolve.ssr          = &m_sceneWorld.ssr;
            resolve.ssrEnv       = nullptr;
            resolve.lighting     = &lc;
        }

        worldDraws.mesh.setWriteSurfaceTag(false);
        worldDraws.skinned.setWriteSurfaceTag(false);
        m_terrainPipeline.setWriteSurfaceTag(false);
        m_foliagePipeline.setWriteSurfaceTag(false);
        m_grassPipeline.setWriteSurfaceTag(false);
        m_drawList.setWriteSurfaceTag(false);
        m_skinnedInstances.setWriteSurfaceTag(false);
    };
    // The core features (registerCoreFeatures) read `core`, handed over before execute: settings are
    // captured at build; the camera, `resolve` (filled by the GBuffer draws) and the hooks are read
    // at execute.
    CoreFrameInputs core;
    core.gbuffer = CoreDrawHook::of(drawGBuffer);
    core.world   = &world();
    core.camera  = &m_camera;
    core.gtao    = &m_sceneWorld.ssao;
    core.ssr     = &m_sceneWorld.ssr;
    core.ssrEnv  = nullptr;
    core.resolve = &resolve;
    SkyFrameInputs sky;
    sky.camera     = &m_camera;
    sky.env        = &m_sceneWorld.env;
    sky.shadows    = &m_shadowFeature.shadowMaps();
    sky.waterLevel = m_sceneWorld.water.params().waterLevel;
    sky.fogScale   = 0.0f;
    m_sky.sky.setFrameInputs(sky);
    m_scene.features().declare(frame, frame.view());
    const bool anyWater = m_sceneWorld.water.wetChunkCount() > 0 || !m_placedWater.empty() || !m_sceneWorld.water.ribbons().empty();
    if (m_haveTerrain && m_waterRendering.pipeline().isValid() && anyWater)
    {
        frame.declare(PassId::Water,
                      [&](FeatureBuilder& b)
                      {
                          m_waterRendering.addWaterPasses(b, renderer(),
                                                 [&](Rg::PassContext& pass, const WaterTables& tables)
                                                 {
                                                     const Frustum3f waterFrustum(m_camera.GetCullViewProj());
                                                     const GpuScope  water(pass.cmd(), "Water", ProfileColor::Water);
                                                     drawPlacedWater(pass.cmd(), waterFrustum, &tables, &m_sceneWorld.ssr);
                                                 });
                      });
    }
    CloudFrameInputs clouds;
    clouds.world              = &world();
    clouds.camera             = &m_camera;
    clouds.viewProj           = &viewProj;
    clouds.frame.sunDir       = lightDir;
    clouds.frame.sunColor     = sunColor;
    clouds.frame.ambientColor = ambientColor;
    clouds.frame.time         = m_sceneWorld.cloudTime;
    m_sky.clouds.setFrameInputs(clouds);

    const auto drawBody = [&](Rg::PassContext& pass, D3D12_GPU_DESCRIPTOR_HANDLE sceneTable, const WorldDrawContext& worldDraws)
    {
        ID3D12GraphicsCommandList* const cmd   = pass.cmd();
        const Entity                     body  = m_playPlayer;
        const TransformComponent*        xf    = body.valid() ? world().get<TransformComponent>(body) : nullptr;
        const ModelComponent*            mc    = body.valid() ? world().get<ModelComponent>(body) : nullptr;
        const Model*                     model = (mc && xf) ? assets().find<Model>(mc->modelAssetID) : nullptr;
        if (xf && model && gpu.retainModel(assets(), *model))
        {
            const Matrix4f      worldMat = makeWorldMatrix(*xf);
            AnimGraphComponent* ag       = world().get<AnimGraphComponent>(body);
            const AnimPose*     pose     = model->skinned() ? skinnedPose(*model, ag) : nullptr;
            if (ag)
            {
                ag->prevWorld      = worldMat;
                ag->prevWorldValid = true;
            }
            lateDepthWrite = m_features.camouflage.pipeline().drawModel(cmd, sceneTable, renderer().width(), renderer().height(), gpu, worldDraws.skinRing, *model, pose, worldMat, viewProj, camPos,
                                                                 m_sceneWorld.cloudTime, fill);
        }
    };
    // Lives until after execute(): the copy pass reads these, and viewProj, when it records.
    CamouflageBodyBounds camoBody{};
    if (playVision && m_vision.camouflage)
    {
        const Entity              body  = m_playPlayer;
        const TransformComponent* xf    = body.valid() ? world().get<TransformComponent>(body) : nullptr;
        const ModelComponent*     mc    = body.valid() ? world().get<ModelComponent>(body) : nullptr;
        const Model*              model = (mc && xf) ? assets().find<Model>(mc->modelAssetID) : nullptr;
        if (xf && model)
        {
            // The copy pass projects these bounds when it records, after the G-buffer
            // has written this frame's camera into viewProj. Posed joint boxes cover a
            // skinned body; if the pose or a part cannot be bounded, the copy is the whole target.
            if (model->skinned())
            {
                const AnimPose* pose  = skinnedPose(*model, world().get<AnimGraphComponent>(body));
                AABox3f         posed = AABox3f::Empty();
                if (!pose || !camouflagePosedBodyBounds(*model, pose, posed))
                    m_features.camouflage.setFrameCopyRect(CamouflageCopyRect{ CamouflageCopyKind::Full });
                else
                {
                    camoBody = CamouflageBodyBounds{ posed, makeWorldMatrix(*xf) };
                    m_features.camouflage.setFrameCopyBodies(&camoBody, 1, &viewProj, renderer().width(), renderer().height());
                }
            }
            else
            {
                camoBody = CamouflageBodyBounds{ model->bounds(), makeWorldMatrix(*xf) };
                m_features.camouflage.setFrameCopyBodies(&camoBody, 1, &viewProj, renderer().width(), renderer().height());
            }
        }
        else
            m_features.camouflage.setFrameCopyRect(CamouflageCopyRect{ CamouflageCopyKind::Empty });
        m_features.camouflage.setFrameDraw(CamouflageFeature::Draw::of(drawBody));
    }
    else
    {
        // addPasses adds the copy and depth write whenever draw.fn is set.
        m_features.camouflage.setFrameCopyRect(CamouflageCopyRect{ CamouflageCopyKind::Empty });
        m_features.camouflage.setFrameDraw({});
    }

    if (m_showGrid && m_gridMesh.valid())
    {
        const auto drawGrid = [&](Rg::PassContext& pass) {
            ID3D12GraphicsCommandList* const cmd = pass.cmd();
            if (!m_showGrid || !m_gridMesh.valid())
                return;
            const GpuScope grid(cmd, "Editor Grid", ProfileColor::Grid);
            LinePipeline& lines = m_linePipeline3D.isValid() ? m_linePipeline3D : m_linePipeline;
            lines.bind(cmd);
            LineFrameConstants lc{};
            copyMatrix(lc.worldViewProj, viewProj);
            lc.color[0] = 0.25f;
            lc.color[1] = 0.55f;
            lc.color[2] = 0.75f;
            lc.color[3] = 1.0f;
            lines.setConstants(cmd, lc);
            m_gridMesh.draw(cmd);
        };
        frame.declare(PassId::EditorGrid, [&, drawGrid](FeatureBuilder& b) { m_scene.addHdrOverlayPasses(b, renderer(), "EditorGrid", drawGrid); });
    }
    if ((m_linePipeline3D.isValid() ? m_linePipeline3D : m_linePipeline).isValid())
    {
        const auto drawGizmos = [&](Rg::PassContext& pass) {
            ID3D12GraphicsCommandList* const cmd = pass.cmd();
            LinePipeline& lines = m_linePipeline3D.isValid() ? m_linePipeline3D : m_linePipeline;
            if (!lines.isValid())
                return;
            const GpuScope gizmos(cmd, "Light Gizmos", ProfileColor::Gizmos);
            lines.bind(cmd);
            world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
                if (!m_selected.valid() || m_selected.id() != e.id())
                    return;
                const auto* xf = world().get<TransformComponent>(e);
                if (!xf)
                    return;

                const LineMesh* gizmo = nullptr;
                Matrix4f        worldMat{};
                float           cr = so.color[0], cg = so.color[1], cb = so.color[2];
                if (editorPointOrSpot(so.source) || (sceneHasComponent(so.source, "ParticleEmitter") && world().get<LocalLightComponent>(e)))
                {
                    const auto* light = world().get<LocalLightComponent>(e);
                    if (!light)
                        return;
                    gizmo = (light->type == LocalLightType::Spot) ? &m_spotLightGizmo : &m_pointLightGizmo;
                    worldMat = (light->type == LocalLightType::Spot)
                        ? makeSpotLightGizmoWorld(*xf, light->range, light->outerConeDeg)
                        : makePointLightGizmoWorld(xf->position, light->range);
                    cr = light->color.x;
                    cg = light->color.y;
                    cb = light->color.z;
                    if (!light->enabled)
                    {
                        cr *= 0.35f;
                        cg *= 0.35f;
                        cb *= 0.35f;
                    }
                }
                else if (sceneLightKind(so.source) == "directional")
                {
                    if (!m_dirLightGizmo.valid())
                        return;
                    gizmo    = &m_dirLightGizmo;
                    worldMat = Matrix4f::ScaleMatrixXYZ(1.0f, 1.0f, 6.0f) * xf->rotation.ToMatrix4()
                        * Matrix4f::TranslationMatrix(xf->position.x, xf->position.y, xf->position.z);
                    if (const auto* dir = world().get<DirectionalLightComponent>(e))
                    {
                        cr = dir->color.x;
                        cg = dir->color.y;
                        cb = dir->color.z;
                        if (!dir->enabled)
                        {
                            cr *= 0.35f;
                            cg *= 0.35f;
                            cb *= 0.35f;
                        }
                    }
                }
                else if (sceneHasComponent(so.source, "CloudVolume"))
                {
                    CloudShape shape = CloudShape::Ellipsoid;
                    if (const CloudVolumeComponent* cloud = world().get<CloudVolumeComponent>(e))
                        shape = cloud->desc.shape;
                    if (shape == CloudShape::Box)
                    {
                        if (!m_cloudBoxGizmo.valid())
                            return;
                        gizmo    = &m_cloudBoxGizmo;
                        worldMat = makeWorldMatrix(*xf);
                    }
                    else
                    {
                        if (!m_pointLightGizmo.valid())
                            return;
                        gizmo    = &m_pointLightGizmo;
                        const Vector3f half = cloudHalfExtents(*xf);
                        worldMat = Matrix4f::ScaleMatrixXYZ(half.x, half.y, half.z) * xf->rotation.ToMatrix4()
                            * Matrix4f::TranslationMatrix(xf->position.x, xf->position.y, xf->position.z);
                    }
                    cr = 0.78f;
                    cg = 0.86f;
                    cb = 1.00f;
                }
                else
                    return;
                if (!gizmo || !gizmo->valid())
                    return;
                const bool selected = true;
                if (selected)
                {
                    cr = cr * 0.35f + 1.00f * 0.65f;
                    cg = cg * 0.35f + 0.85f * 0.65f;
                    cb = cb * 0.35f + 0.20f * 0.65f;
                }
                LineFrameConstants lc{};
                copyMatrix(lc.worldViewProj, worldMat * viewProj);
                lc.color[0] = cr;
                lc.color[1] = cg;
                lc.color[2] = cb;
                lc.color[3] = 1.0f;
                lines.setConstants(cmd, lc);
                gizmo->draw(cmd);
            });
        };
        frame.declare(PassId::EditorGizmos, [&, drawGizmos](FeatureBuilder& b) { m_scene.addHdrOverlayPasses(b, renderer(), "EditorGizmos", drawGizmos); });
    }

    const auto drawOverlays = [&](Rg::PassContext& pass) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        m_walkDebug.draw(cmd, renderer(), AI::walkabilityMeshSource(&m_ai.walkability()), viewProj);
        drawTrailOverlay(cmd, viewProj);
        {
            LinePipeline& volumeLines = m_linePipeline3D.isValid() ? m_linePipeline3D : m_linePipeline;
            m_scene.drawDecalVolumes(cmd, renderer(), volumeLines, viewProj);
        }
    };
    frame.declare(PassId::DebugOverlays, [&, drawOverlays](FeatureBuilder& b) { m_scene.addHdrOverlayPasses(b, renderer(), "DebugOverlays", drawOverlays); });

    const auto drawTranslucent = [&](Rg::PassContext& pass, const WorldDrawContext& worldDraws) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        const GpuScope translucent(cmd, "Translucent", ProfileColor::Translucent);
        MeshFrameConstants lit{};
        lit.lightDirWS[0] = lightDir.x;
        lit.lightDirWS[1] = lightDir.y;
        lit.lightDirWS[2] = lightDir.z;
        lit.ambientScale  = ambientScale;
        lit.lightColor[0] = sunColor.x;
        lit.lightColor[1] = sunColor.y;
        lit.lightColor[2] = sunColor.z;
        const Vector3f cam = m_camera.GetPosition();
        lit.cameraPos[0] = cam.x;
        lit.cameraPos[1] = cam.y;
        lit.cameraPos[2] = cam.z;
        lit.lighting     = renderer().debugState().lightingActive() ? 1.0f : 0.0f;
        std::vector<Entity> translucentEntities;
        std::vector<TranslucentDraw> translucentOrder;
        world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
            if (!mc.visible || camouflageHides(e))
                return;
            const auto* xf = world().get<TransformComponent>(e);
            const Model* model = assets().find<Model>(mc.modelAssetID);
            if (!xf || !model || !model->hasTranslucent() || !gpu.retainModel(assets(), *model))
                return;
            const Matrix4f worldMat = makeWorldMatrix(*xf);
            if (model->skinned() && !skinnedPose(*model, world().get<AnimGraphComponent>(e)))
                return;
            TranslucentDraw draw;
            draw.user      = static_cast<uint32_t>(translucentEntities.size());
            draw.worldAabb = model->bounds().IsValid() ? model->bounds().Transformed(worldMat) : AABox3f::Empty();
            translucentEntities.push_back(e);
            translucentOrder.push_back(draw);
        });
        sortTranslucent(translucentOrder.data(), static_cast<uint32_t>(translucentOrder.size()), m_camera.GetView());
        for (const TranslucentDraw& draw : translucentOrder)
        {
            const Entity e = translucentEntities[draw.user];
            const ModelComponent* mc = world().get<ModelComponent>(e);
            const auto* xf = world().get<TransformComponent>(e);
            const Model* model = (mc && xf) ? assets().find<Model>(mc->modelAssetID) : nullptr;
            if (!xf || !model || !gpu.retainModel(assets(), *model))
                continue;
            const Matrix4f worldMat = makeWorldMatrix(*xf);
            if (model->skinned())
            {
                const AnimPose* pose = skinnedPose(*model, world().get<AnimGraphComponent>(e));
                if (!pose)
                    continue;
                drawSkinnedModelForward(cmd, gpu, worldDraws.skinnedTransparent, worldDraws.meshTransparent, m_shadowFeature.shadowMaps(), worldDraws.skinRing, *model, true, *pose, worldMat, viewProj,
                                        lit, fill);
            }
            else
                drawModelForward(cmd, gpu, worldDraws.meshTransparent, m_shadowFeature.shadowMaps(), *model, true, worldMat, viewProj, lit, fill);
            ++draws;
        }
    };
    core.translucent = CoreDrawHook::of(drawTranslucent);

    const auto drawParticles = [&](Rg::PassContext& pass, D3D12_CPU_DESCRIPTOR_HANDLE depthSrv, D3D12_CPU_DESCRIPTOR_HANDLE attribSrv) {
        ID3D12GraphicsCommandList* const cmd = pass.cmd();
        const GpuScope particles(cmd, "Particles", ProfileColor::Particles);
        m_gpuParticles.simulateAndDraw(cmd, renderer(), m_camera, world(), assets(), lateDepthWrite, GpuParticleFrame{ &pass, depthSrv, attribSrv });
        m_particleRenderer.beginFrame(renderer().frameIndex());
        if (m_play.feedback().blood.aliveCount() > 0)
            m_particleRenderer.draw(cmd, m_camera, m_play.feedback().blood, false);
        world().each<ParticleEmitterComponent>([&](Entity, ParticleEmitterComponent& pe) {
        if (!pe.runtime)
            return;
        const Material* sprite = nullptr;
        if (const Material* mat = assets().find<Material>(pe.matAssetID))
        {
            gpu.retainMaterial(assets(), *mat);
            sprite = mat;
        }
        m_particleRenderer.draw(cmd, m_camera, *pe.runtime, pe.runtime->desc().additiveBlend, sprite);
        ++draws;
    });
        if (WeaponLoadout* weapons = playWeapons())
        {
            const ParticleEmitter& impact = weapons->projectile().impactEmitter();
            if (impact.aliveCount() > 0)
                m_particleRenderer.draw(cmd, m_camera, impact, true);
        }
        m_leafRenderer.draw(cmd, m_camera, m_sceneWorld.leafField);
        if (!deferredDecals())
            m_play.feedback().splats.draw(cmd, m_camera);
    };
    frame.declare(PassId::Particles,
                  [&, drawParticles](FeatureBuilder& b)
                  {
                      m_gpuParticles.addDepthCopyPass(b, renderer());
                      addParticlesPasses(b, renderer(), drawParticles, &m_gpuParticles.simFrame());
                  });

    // Post (a core feature): no auto exposure. Echo, when on, declares its passes ahead of Post.
    // Night sight matches Sandbox's living player: echo replaces it, and edit frames stay at 0.
    TonemapSettings postFx{};
    postFx.mode       = renderer().debugState().aces && renderer().debugState().lightingActive() ? 1.0f : 0.0f;
    postFx.exposure   = 1.0f;
    postFx.nightSight = playVision ? ((m_vision.echo > 0.0f) ? 0.0f : m_vision.nightSight) : 0.0f;
    core.post       = &postFx;
    core.viewProj   = &viewProj;
    // Echolocation as declared passes ahead of Post: a snapshot on chirp frames, then the composite
    // while a snapshot is held. Both declare every resource they touch, so async compute stays on.
    // viewProj and camPos are written by the GBuffer pass body, after every pass is declared: the
    // execute lambdas read them through pointers when they run, never as declare-time copies.
    const auto echoPasses = [&](FeatureBuilder& b, const CorePostInputs& in) -> Rg::TextureHandle
    {
        const Matrix4f* const   frameViewProj = &viewProj;
        const Vector3f* const   frameCamPos   = &camPos;
        EchoPipeline&           echo     = m_features.echo.pipeline();
        const Rg::TextureHandle snapshot = echo.importSnapshot(b.graph(), renderer());
        if (!snapshot.valid())
            return in.hdr;
        Renderer* const   rr      = &renderer();
        const bool        capture = m_vision.echoCapture && in.attrib.valid();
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
                    if (!m_features.echo.pipeline().drawSnapshot(c, d, *rr, snapFrame))
                        return;
                    m_vision.echoChirpViewProj = *frameViewProj;
                    m_vision.echoChirpPos      = *frameCamPos;
                    m_vision.echoHaveChirp     = true;
                    m_vision.echoCapture       = false;
                });
        }
        if (!(capture || (m_vision.echoHaveChirp && echo.hasSnapshot())))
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
                if (m_vision.echoHaveChirp)
                    copyMatrix(comp.chirpViewProj, m_vision.echoChirpViewProj);
                comp.chirpCamera[0] = m_vision.echoChirpPos.x;
                comp.chirpCamera[1] = m_vision.echoChirpPos.y;
                comp.chirpCamera[2] = m_vision.echoChirpPos.z;
                float radius        = Math::Min(m_vision.echoChirpAge * m_features.echo.chirp().speedMetersPerSec, m_features.echo.chirp().rangeMeters);
                if (capture && !m_vision.echoCapture)
                    radius = Math::Max(radius, EchoPipeline::kEdgeMeters);
                comp.radius   = radius;
                comp.strength = m_vision.echoHaveChirp ? m_vision.echo : 0.0f;
                comp.maxRange = m_features.echo.chirp().rangeMeters;
                m_features.echo.pipeline().drawComposite(c, d, *rr, comp);
            });
        return out;
    };
    if (playVision && m_vision.echo > 0.0f && m_features.echo.isValid())
        core.beforePostPasses = CorePassDeclare::of(echoPasses);

    DebugTileRequest tiles;
    if (!m_movie.blocksWorld())
    {
        tiles.gbuffer     = m_showGBuffer;
        tiles.velocity    = m_showVelocity;
        tiles.ssao        = renderer().debugState().ssaoDebug == 1;
        tiles.ssrFull     = renderer().debugState().ssrDebug == 1;
        tiles.ssrConf     = renderer().debugState().ssrDebug == 2;
        tiles.localShadow = renderer().debugState().shadowMapTiles;
        core.debugTiles    = &tiles;
        core.debugTileSize = 160;
    }
    m_scene.setCoreFrame(core);
    // The movie stays after the graph until Phase 7; endFrame still presents.
    (void)frame.execute("Editor 3D");

    m_scene.endCameraFrame(m_camera, viewProj);
    renderer().stats().drawCalls = draws;
    m_movie.draw(renderer());
}

void EditorApp::drawEditorGrass(ID3D12GraphicsCommandList* cmd, const Matrix4f& viewProj, const Matrix4f& prevViewProj, const Frustum3f& frustum)
{
    if (!cmd || !m_grassPipeline.isValid() || !m_sceneWorld.grassField.params().enabled)
        return;

    const GpuScope               grassScope(cmd, "Grass", ProfileColor::Grass);
    Terrain::GrassFrameConstants grassFrame{};
    copyMatrix(grassFrame.viewProj, viewProj);
    copyMatrix(grassFrame.prevViewProj, prevViewProj);
    grassFrame.heightMetres = m_sceneWorld.grassField.params().heightMetres;
    grassFrame.flexibility  = m_sceneWorld.grassField.params().flexibility;
    grassFrame.faceEdge     = m_sceneWorld.grassField.params().faceEdge;
    grassFrame.faceYaw      = m_sceneWorld.grassField.params().faceYaw;
    grassFrame.faceLean     = m_sceneWorld.grassField.params().faceLean;
    grassFrame.faceSteep    = m_sceneWorld.grassField.params().faceSteep;
    {
        const Vector3f eye   = m_camera.GetPosition();
        const Vector3f right = m_camera.GetRight();
        const Vector3f look  = m_camera.GetLook();
        grassFrame.cameraPos[0]   = eye.x;
        grassFrame.cameraPos[1]   = eye.y;
        grassFrame.cameraPos[2]   = eye.z;
        grassFrame.cameraRight[0] = right.x;
        grassFrame.cameraRight[1] = right.y;
        grassFrame.cameraRight[2] = right.z;
        grassFrame.cameraLook[0]  = look.x;
        grassFrame.cameraLook[1]  = look.y;
        grassFrame.cameraLook[2]  = look.z;
    }
    m_sceneWorld.grassField.writeFrameInteraction(grassFrame);

    GrassLodSpan grassLods[Terrain::kGrassLodCount]{};
    for (int lod = 0; lod < Terrain::kGrassLodCount; ++lod)
    {
        const Terrain::GrassField::BladeSpan span = m_sceneWorld.grassField.blades(lod);
        grassLods[lod].blades                     = span.data;
        grassLods[lod].count                      = span.count;
        grassLods[lod].dirty                      = &m_sceneWorld.grassField.dirtyRanges(lod);
    }
    const uint32_t                      residentTiles = Terrain::grassRegionBudget().residentTiles;
    std::vector<Terrain::GrassTileDraw> grassTiles(residentTiles);
    const uint32_t                      grassDraws = m_sceneWorld.grassField.visibleTiles(frustum, grassTiles.data(), residentTiles);
    if (m_grassPipeline.draw(cmd, renderer(), grassLods, m_sceneWorld.grassField.tileWind(), m_sceneWorld.grassField.tileWindCount(), grassFrame, grassTiles.data(), grassDraws))
    {
        // The pipeline owns the dirty ranges once draw accepts them.
        for (int lod = 0; lod < Terrain::kGrassLodCount; ++lod)
            m_sceneWorld.grassField.clearDirty(lod);
    }
}
