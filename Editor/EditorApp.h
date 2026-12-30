#pragma once

#include "Core/Application.h"
#include "EditorCore/EditorPlayHooks.h"
#include "ECS/FrameEntitySet.h"
#include "Render/DrawList.h"
#include "Render/SkinnedInstanceBuffer.h"
#include "Render/Mesh.h"
#include "Render/LineMesh.h"
#include "Assets/Model.h"
#include "Render/ModelDraw.h"
#include "Terrain/FoliagePipeline.h"
#include "Terrain/FoliagePrototypes.h"
#include "Terrain/GrassPipeline.h"
#include "Terrain/TerrainPipeline.h"
#include "Water/WaterRendering.h"
#include "Render/LinePipeline.h"
#include "AI/WalkabilityDebug.h"
#include "Render/SceneRenderer.h"
#include "Render/FrameComposer.h"
#include "Render/ShadowFeature.h"
#include "Sky/SkyFeatures.h"
#include "Render/Camera3D.h"
#include "Assets/Material.h"
#include "Render/MeshConstants.h"
#include "Render/Texture2D.h"
#include "ContentDb/ContentDb.h"
#include "Scene/SceneTypes.h"
#include "Scene/SceneWorld.h"
#include "Media/MoviePlayer.h"
#include "Play/DialogueController.h"
#include "Play/PlaySession.h"
#include "SandboxPlay/SandboxFrameFeatures.h"
#include "SandboxPlay/SandboxPlay.h"
#include "Editor/EditorObject.h"
#include "EditorUi/EditorImGui.h"
#include "Ui/RmlUiHost.h"
#include "Editor/TranslateGizmo.h"
#include "EditorCore/PropertyGesture.h"
#include "EditorCore/UndoStack.h"
#include "EditorCore/EditorRegistry.h"
#include "EditorUi/ParticleEditorPanel.h"
#include "EditorUi/AnimEditorPanel.h"
#include "EditorUi/HsmEditorPanel.h"
#include "EditorUi/DialogueEditorPanel.h"
#include "EditorUi/AudioPreviewPanel.h"
#include "EditorUi/EditorAssetBrowser.h"

#include <string>
#include <vector>
#include "Animation/AnimGraphComponent.h"
#include "Particles/ParticleComponents.h"
#include "Particles/ParticleEmitter.h"
#include "Particles/ParticleRenderer.h"
#include "Play/QuestBanner.h"
#include "Particles/GpuParticleSystem.h"
#include "Particles/LeafRenderer.h"

#include "AI/AiSystem.h"
#include "Audio/SoundClip.h"
#include "Character/ArmorView.h"
#include "Character/ItemView.h"
#include "Combat/CombatSystem.h"
#include "Animation/Locomotion.h"
#include "Combat/HoldCharge.h"
#include "Combat/Shield.h"
#include "Play/ImpactFx.h"
#include "Play/WeaponTargets.h"
#include "Weapons/ThrowableFlight.h"
#include "Combat/DamageEvent.h"
#include "Math/AABox3f.h"
#include "Terrain/FoliageCover.h"
#include "Terrain/FoliageFile.h"
#include "Terrain/TerrainGround.h"
#include "Terrain/TerrainMaterial.h"
#include "Water/WaterBody.h"
#include "Weapons/Weapon.h"
#include "Weapons/WeaponLoadout.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsSurface.h"
#include "Save/SaveSystem.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace Dark
{
    enum class NpcKind : uint8_t;
}

namespace Dark::Terrain
{
    struct FoliageSpawnIn;
}

using namespace Dark;

class EditorApp : public Application
{
public:
    explicit EditorApp(const AppConfig& cfg);
    ~EditorApp() override;

    void onInit() override;
    void onUpdate(float dt) override;
    void onRender() override;
    void onShutdown() override;
    void onDeviceLost(bool deviceRemoved) override;
    bool captureSceneReady() const override;
    void applyCapturePreset(const Dark::CapturePreset& preset, bool firstFrame) override;
    uint32_t capturePassSequenceFailures() const override;

private:
    void registerActions();
    void updateCamera(float dt);
    void frameCameraOnTerrain();
    void handleEditorCommands(float dt);
    void drawEditorUi();
    static void drawEngineParticlePanel(EditorContext& ctx, void* user);
    static void drawEngineAnimPanel(EditorContext& ctx, void* user);
    static void drawEngineHsmPanel(EditorContext& ctx, void* user);
    static void drawEngineDialoguePanel(EditorContext& ctx, void* user);
    static void drawEngineAudioPanel(EditorContext& ctx, void* user);
    void drawStatusBar();
    void applySceneMode();
    void newScene3D();
    void ensureGlobalLights();
    void applySkyToLights();
    void gatherEditorLighting(Math::Vector3f& lightDir, Math::Vector3f& lightColor, Math::Vector3f& ambientColor);
    void drawSkyPanel();
    void renderScene3D();
    bool camouflageHides(Entity e) const;
    static bool skipShadowModel(void* user, Entity e);

    bool groundHitFromMouse(Math::Vector3f& outPoint);
    bool groundHitFromRay(const Math::Ray3f& ray, Math::Vector3f& outPoint) const;
    Entity pickObject(const Math::Ray3f& ray);
    Entity pickSelectedGizmo(const Math::Vector2f& mouse, Dark::EditorDetail::TranslateGizmoAxis& outAxis);
    void   drawTranslateGizmos();
    void   applyGizmoDrag(const Math::Ray3f& ray);

    Entity spawnObject(std::string_view archetypeId,
                             const Math::Vector3f& pos,
                             const Math::Vector3f& scale,
                             const Math::Quaternion& rot,
                             const float color[4],
                             const ParticleEmitterDesc* particleDesc = nullptr,
                             const SceneObjectData* authored = nullptr,
                             bool registerNet = true,
                             bool editorObject = true);

    Entity placeAtCursor();
    Entity placeAtWorld(std::string_view archetypeId, Math::Vector3f hit, const SceneObjectData* authored = nullptr);
    Entity placeArchetypeAtCursor();
    Entity placeArchetypeAtWorld(const std::string& archetypeId, Math::Vector3f hit, const SceneObjectData* authored = nullptr);
    Entity spawnAuthoredArchetype(const SceneObjectData& authored, bool select);
    Entity spawnPlaceholder(const SceneObjectData& authored);
    ArchetypeSpawnHost archetypeHost();
    static bool ensureArchetypeMesh(void* user, Dark::Entity entity);
    static bool ensureArchetypePrimitive(void* user, Dark::Entity entity, const char* primitive);
    static bool bindArchetypeParticles(void* user, Dark::Entity entity, bool ribbon);
    void   drawContentReport();
    Entity placeGlowProp();
    void   loadTypeIcons();
    uint64_t archetypeIconId(std::string_view archetypeId) const;
    void   drawAssetBrowser();
    void   drawAssetDropTarget();
    static void queueAssetPlace(void* user, const char* archetypeId, const char* modelPath, bool useMouse);
    static void collectAssetPlaceable(void* user, const char* modeName, std::vector<AssetPlaceRow>& out);
    void   flushQueuedAssetPlace();
    static std::string archetypeForModelPath(std::string_view virt);
    bool   attachEditorModel(Dark::Entity e, const char* gltfPath);
    bool   attachEditorPlayer(Dark::Entity e);
    bool   attachEditorHunter(Dark::Entity e);
    bool   attachEditorWolf(Dark::Entity e);
    bool   attachEditorNpc(Dark::Entity e, Dark::NpcKind kind, const char* proxyWarn);
    Dark::Entity findPlayPlayer();
    void   setPlayMode(bool play);
    void   installSaveHost();
    void   ensurePlaySession();
    void   pullPhysicsVelocities();
    void   pushPhysicsProgress();
    static bool saveCanSave(void* user, Dark::Save::SaveResult& why);
    static void saveBeginLoad(void* user, Dark::World& world);
    static void saveEndLoad(void* user, Dark::World& world);
    static Dark::Entity saveRespawn(void* user, Dark::World& world, std::string_view archetype, const Dark::Save::SavePose& pose);
    static void saveDestroy(void* user, Dark::World& world, Dark::Entity e);
    static bool saveSkip(void* user, Dark::World& world, Dark::Entity e);
    static int saveNetRole(void* user);
    static uint32_t savePeerCount(void* user);
    static void saveBeforeCapture(void* user, Dark::World& world);
    static void saveAfterApply(void* user, Dark::World& world);
    void   togglePlayMode();
    void   bakePlayWalkability();
    // Gathers the walk obstacles into m_playCubes / m_playSpheres and picks the height map to bake.
    const Dark::Terrain::HeightMap* gatherPlayWalkInputs(float& waterLevel);
    uint64_t                        walkInputsKey(const Dark::Terrain::HeightMap* height, float waterLevel) const;
    // Edit mode with the walk overlay on: rebakes once the terrain, water or solids have changed and settled.
    void                                refreshWalkOverlay(float dt);
    void   resetPlayCombat();
    void   captureAuthoredPoses();
    void   restoreAuthoredPoses();
    void   destroySpawnedUnits(Entity onlySpawner);
    Entity spawnSpawnerUnit(Entity spawner, const SpawnerRequest& req);
    static bool bindListedPhysics(void* user, Entity e, bool wolf);
    static void proxyListedNpc(void* user, Entity e);
    Dark::Terrain::GroundContact groundContactAt(float x, float z) const;
    void   bindPlayDialogue();
    void   bindPlayFeedback();
    void   drawPlayDialogue();
    void   drawPlayHud();
    void   drawLoot();
    void   drawUpgrades();
    void   ensureUpgradeCatalog();
    void   destroyBuildingFixtures();
    void   resetBuildingFixtures();
    void   ensurePlayReticle();
    WeaponLoadout* playWeapons();
    void   submitPlayProjectiles(std::vector<int>& rejected);
    void   drawPlayProjectiles(ID3D12GraphicsCommandList* cmd, MeshPipeline& mesh, const Math::Matrix4f& viewProj, const Math::Matrix4f& prevViewProj, bool instanced,
                               const std::vector<int>* rejectedShots);
    void   spawnPlayPickups();
    void   releasePlayPickups();
    static void onPlayWeaponHitThunk(void* user, const Dark::WeaponHit& hit);
    void   onPlayWeaponHit(const Dark::WeaponHit& hit);
    ImpactFxHost impactHost();
    static void fillPlayHost(void* user, Dark::PlayHost& host);
    static void tickPlayExtras(void* user, float dt);
    static void fillDialogueHost(void* user, Dark::DialogueHost& host);
    static void fillMovieHost(void* user, Dark::MovieHost& host);
    static void onPlayQuestNote(void* user, const Dark::QuestNoteEvent& note);
    static void onPlayDefenseText(void* user, bool parried);
    static void onPlayLoot(void* user, Dark::Entity loot);
    static void onPlayPawnVital(void* user, Dark::Entity pawn, float hp);
    static bool onPlayRemoteAttack(void* user, Dark::Entity target, const Dark::NetAttackRequest& request);
    static void onPlayActorHit(void* user, Dark::Entity target, Dark::Entity source, const Dark::NetHitEvent& hit);
    static void onPlayPrepare(void* user);
    static void onPlayStepPhysics(void* user, float dt);
    static Dark::Entity onPlaySpawnUnit(void* user, Dark::Entity spawner, const Dark::SpawnerRequest& req);
    static float onPlayHeight(void* user, float x, float z);
    static Dark::Terrain::GroundContact onPlayGroundContact(void* user, float x, float z);
    static void onPlayRespawn(void* user);
    bool   deferredDecals();
    bool   isStepCue(Entity e, const char* cue);
    void   spawnFootmark(const Math::Vector3f& bodyPos, const Math::Vector3f& facing);
    void   spawnHunterFootmark(Entity hunter);
    void   spawnWeaponImpact(const WeaponHit& hit);
    void   spawnLivingBloodDecal(Entity victim, const Math::Vector3f& point, const Math::Vector3f& normal);
    void   spawnDeathBloodDecal(const Math::Vector3f& point, const Math::Vector3f& normal);
    void   ensurePlayGear();
    void   destroyPlayGear();
    void   equipPlayArmor();
    void   clearPlayArmor();
    void   drawInspector3D();
    // Edit menu and Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z. False when nothing was applied.
    bool   undoEdit();
    bool   redoEdit();
    void   syncEditedEntity(EditorCommand* applied);
    void   drawPhysicsInspector(Entity e);
    void   ensurePhysicsWorld();
    void   rebuildPhysicsGround();
    float  playGroundHeight(float x, float z) const;
    void   ensurePlayPhysicsVolumes();
    void   releasePhysicsBody(Entity e);
    const Model* modelForPhysics(Entity e, AssetRef<Model>& held);
    void   rebuildPhysicsBody(Entity e);
    void   tryLoadModelPhysics(Entity e);
    bool   savePhysicsForEntity(Entity e);
    std::filesystem::path physicsFileSuggestion(Entity e);
    PhysicsComponent defaultPhysicsFor(Entity e);
    void   syncEditPhysics();
    void   simulatePhysics(float dt);
    void         deleteSelected();
    void         selectNext(int delta);
    void         cyclePlaceType(int delta);
    void         cycleSelectedColor();

    bool netClientLocked();
    bool netSceneLocked();
    bool canHostSession();
    bool canJoinSession();
    void registerReplicatedProps();
    void bindNetworkPlayCallbacks();
    void hostNetworkSession();
    void joinNetworkSession();
    void discardLocalSceneForJoin();
    void drawNetworkMenu();
    void drawDebugMenu();

    static bool onNetSpawn(World& world, Entity e, NetPrefab prefab, uint16_t archetypeIndex, const TransformComponent& xf, uint32_t colorRgba8, void* user);
    static void onNetDespawn(World& world, Entity e, NetId id, void* user);
    static void onNetPeer(const NetPeerInfo& info, NetPeerEvent event, void* user);
    static void onNetAttackRequest(World& world, ClientId from, Entity attacker, Entity target, const NetAttackRequest& request, uint32_t hostTick, void* user);
    static void onNetHitEvent(World& world, Entity target, Entity source, const NetHitEvent& hit, void* user);
    static void onNetAttackReject(World& world, uint8_t seq, uint8_t verdict, void* user);
    static void onNetHostTick(World& world, uint32_t hostTick, void* user);

    void clearScene();
    void buildSceneData(SceneFileData& data);
    bool saveScene();

    // Unsaved-changes tracking. The scene counts as changed when the text saveScene would write differs from the
    // text at the last load, new, or save, or when a trail edit or trail splat ran since. Play mode reports the
    // state from when it started, because Stop restores the authored poses.
    enum class DiscardAction : uint8_t { None, NewScene, LoadScene, Quit };
    uint64_t sceneSnapshotHash();
    void     markSceneClean();
    bool     sceneDirty();
    // Runs `action` now when nothing is unsaved; otherwise opens the Save / Discard / Cancel prompt first.
    // Returns true when the action ran immediately.
    bool requestDiscardGuard(DiscardAction action, const std::filesystem::path& loadStart = {});
    void runDiscardAction(DiscardAction action, const std::filesystem::path& loadStart);
    void drawUnsavedChangesPrompt();
    static bool onWindowCloseRequested(void* user);
    bool loadScene();
    bool applyLoadedScene(SceneFileData& data);
    bool applyLoadedSceneInner(SceneFileData& data);
    void pollSceneOpen();
    void invalidatePendingSceneLoad();
    static float sceneGroundY(void* user, float x, float z);
    bool saveSceneWithDialog();
    bool loadSceneWithDialog(const std::filesystem::path& suggested);
    bool savePhysicsWithDialog(Entity e);
    bool loadPhysicsWithDialog(Entity e);
    void applyIbl();

    bool loadGltfModel();
    bool saveGltfModel();
    bool saveGltfModelAs();
    bool spawnLoadedModel(const AssetRef<Model>& model);
    void frameCameraOnModel(const Model& model, const TransformComponent& xf);
    void drawModelPartsPanel();
    void drawMaterialPanel();
    void drawTerrainPanel();
    void drawWaterTools();
    void drawWindPanel();
    void syncTerrainLod();
    void applyAuthoredGrass();
    void applyAuthoredStealth();
    void ensurePlayerStealth(Dark::Entity e);
    void updateEditorGrass(float dt);
    void tickLeaves(float dt);
    void drawEditorGrass(ID3D12GraphicsCommandList* cmd, const Math::Matrix4f& viewProj, const Math::Matrix4f& prevViewProj, const Frustum3f& frustum);
    void removeEditorTerrain();
    bool loadWorldEngineTerrain(const std::filesystem::path& directory, float worldSizeMeters, float heightRangeMeters);
    bool rebuildTerrainGpuFromSurface();
    bool uploadTerrainSplatGpu();
    bool loadTerrainFromScene(const SceneFileData& data, const std::filesystem::path& scenePath);
    void fillTerrainSceneDesc(SceneFileData& data) const;
    bool saveTerrainSidecars(const std::filesystem::path& scenePath) const;
    bool applyEditorGridGpu();
    bool rebuildEditorWater();
    bool createEditorWaterSheet();
    void syncPlacedWater(bool terrainChanged);
    void drawPlacedWater(
        ID3D12GraphicsCommandList* cmd,
        const Frustum3f& frustum,
        const WaterTables* tables,
        const SsrSettings* ssr);
    void bindTerrainHeightSrv();
    void startFoliageSpawn();
    void cancelFoliageSpawn();
    void pollFoliageSpawn();
    static bool onFoliageProgress(float t, const char* phase, void* user);
    void setFoliagePhase(const char* phase);
    void copyFoliagePhase(char* dst, size_t cap);
    void clearFoliageInstances(const char* reason);
    void resetFoliageAuthoring();
    bool acquireFoliageThread();
    bool fillFoliageSpawnIn(Terrain::FoliageSpawnIn& in);
    void startCoverRestamp();
    void startTrailGenerate();
    void clearGeneratedTrails();
    void startTrailSplat();
    void drawTrailHeader();
    bool handleTrailKeys();
    void handleTrailPointer(bool uiMouse);
    void finishTrailDraw();
    void deleteTrailPoint();
    void clearTrailAuthoring();
    void noteTrailEdit();
    void rebuildTrailMesh();
    void drawTrailOverlay(ID3D12GraphicsCommandList* cmd, const Math::Matrix4f& viewProj);
    bool terrainBrushesLocked() const;
    AssetRef<Model> selectedModel();
    const Model::Part* selectedModelPart();
    AssetRef<Material> meshMaterialOf(Entity e);
    bool               meshMaterialShared(AssetID id);
    AssetRef<Material> ensureUniqueMeshMaterial(Entity e);
    AssetRef<Material> ensureUniqueParticleMaterial(Entity e);

    ParticleEmitterDesc makeDefaultParticleDesc() const;

    const Mesh* meshForObject(const SceneObjectData& object, bool netStandIn = false) const;
    static void drawPrimitiveShadowCasters(void* user, ID3D12GraphicsCommandList* cmd, const Math::Matrix4f& lightViewProj, const Frustum3f& frustum, bool recordThisView);
    EditorObjectComponent* findObject(Entity e);
    uint32_t editorObjectCount();
    void collectEditorEntities(std::vector<Entity>& out);
    ParticleEmitter* selectedEmitter();
    AnimGraphComponent* selectedAnimGraph();
    bool attachAnimGraph(Entity e, const AssetRef<Model>& model);
    bool ensureAnimGraphOnSelected();

    static float snap(float v, float grid);

    SceneRenderer   m_scene;
    SkyFeatures     m_sky;
    ShadowFeature   m_shadowFeature;
    FrameComposer        m_frameComposer; // the frame graph (render-graph plan Phase 4)
    SandboxFrameFeatures m_features;
    LinePipeline      m_linePipeline;
    LinePipeline      m_linePipeline3D;
    WalkabilityDebug  m_walkDebug;

    Mesh m_cubeMesh;
    DrawList m_drawList;
    FrameEntitySet m_acceptedProp;
    FrameEntitySet m_acceptedModel;
    FrameEntitySet m_acceptedSkinned;
    std::vector<int> m_rejectedShots;
    SkinnedInstanceBuffer m_skinnedInstances;
    Mesh m_sphereMesh;
    Mesh m_groundMesh;
    LineMesh m_gridMesh;
    LineMesh m_pointLightGizmo;
    LineMesh m_spotLightGizmo;
    LineMesh m_dirLightGizmo;
    LineMesh m_cloudBoxGizmo;

    AssetRef<Material> m_propMaterial;
    AssetRef<Material> m_groundMaterial;

    Camera3D m_camera;
    SceneMode m_sceneMode = SceneMode::Scene3D;
    SceneWorld        m_sceneWorld;
    WaterSceneDesc    m_authoredWater{};
    ExposureSceneDesc m_authoredExposure{};
    GrassSceneDesc    m_authoredGrass{};

    ParticleRenderer                           m_particleRenderer;
    GpuParticleSystem                          m_gpuParticles;
    LeafRenderer                               m_leafRenderer;
    Entity                                     m_selected{};

    EditorImGui          m_imgui;
    RmlUiHost            m_rml;
    EditorRegistry       m_registry;
    ParticleEditorPanel  m_particlePanel;
    AnimEditorPanel      m_animPanel;
    HsmEditorPanel       m_hsmPanel;
    DialogueEditorPanel  m_dialoguePanel;
    AudioPreviewPanel    m_audioPanel;
    bool                 m_showParticlePanel = true;
    bool                 m_showAnimPanel     = true;
    bool                 m_showHsmPanel      = true;
    bool                 m_showDialoguePanel = false;
    bool                 m_showAudioPanel    = false;
    bool                 m_showAssetBrowser  = true;

    std::string     m_placeArchetype = "core:cube";
    bool            m_showContentReport = false;
    float           m_contentPoll       = 0.0f;
    bool            m_contentReloadBlockedLogged = false;
    bool                  m_queuePlaceAtCursor = false;
    bool                  m_queueGlowProp      = false;
    bool                  m_queueAssetPlace    = false;
    std::string           m_queueAssetArchetype = "core:cube";
    char                  m_queueAssetModel[192]{};
    bool                  m_queueAssetUseMouse = false;
    int                   m_queueAssetMouseX   = 0;
    int                   m_queueAssetMouseY   = 0;

    AssetBrowserListing   m_assetListing{};
    int                   m_colorIndex = 0;

    std::filesystem::path m_scenePath;
    std::string           m_sceneName = "level";
    // Chosen in the dialog. Published onto m_scenePath only when the load is applied.
    std::filesystem::path m_pendingScenePath;
    bool                  m_sceneLoadPending     = false;
    uint64_t              m_sceneGeneration      = 0;
    uint64_t              m_sceneLoadGeneration  = 0;
    // Bumped on New. A load records the value from when it started and applies only if it still matches.
    uint64_t              m_documentGeneration   = 1;
    uint64_t              m_sceneLoadDocument    = 0;

    bool  m_showGrid    = true;
    bool  m_showSolid   = true;
    bool  m_showGBuffer  = false;
    bool  m_showVelocity = false;
    bool  m_showModelParts     = true;
    bool  m_showMaterialEditor = false;
    bool  m_showTerrainPanel   = true;
    bool  m_showWaterTools     = false;
    bool  m_showWindPanel      = false;

    // Editor UI icons, one per archetype id (content/ui/icons/<bare id>.png).
    struct ArchetypeIcon
    {
        std::string     key;
        Dark::Texture2D texture;
        uint64_t        id = 0;
    };
    std::vector<ArchetypeIcon> m_archetypeIcons;
    Dark::Texture2D m_fileIcon;
    Dark::Texture2D m_folderIcon;
    uint64_t        m_fileIconId   = 0;
    uint64_t        m_folderIconId = 0;

    struct EditorWaterSlot
    {
        EntityID entityId = 0;
        WaterBody body;
    };
    std::vector<EditorWaterSlot>  m_placedWater;
    // What each stream ribbon was built from. The mesh itself lives in m_sceneWorld.water.ribbons(), keyed by entity id.
    struct EditorStreamSlot
    {
        EntityID                    entityId   = 0;
        float                       builtWidth = 0.0f;
        std::vector<Math::Vector2f> builtPoints;
    };
    std::vector<EditorStreamSlot> m_editorStreams;
    // Placed bodies, streams, and the valley sheet when a live frame still
    // holds its VB/IB. syncPlacedWater ticks this; the sheet's own list does not
    // survive WaterWorld{} and is ticked too early by the panel rebuild.
    GpuMeshRetire                 m_placedWaterRetire;
    bool                          m_placedWaterForce = false;
    TerrainMaterial               m_terrainMaterial;
    Terrain::SplatMap             m_splat;
    Terrain::TerrainSurfaceDesc   m_terrainSurface;
    bool                          m_haveTerrain         = false;
    uint64_t                      m_savedSceneHash      = 0;
    uint32_t                      m_savedTrailGeneration = 0;
    uint32_t                      m_terrainEditRevision = 0; // bumped by edits the scene text cannot show (trail splat)
    uint32_t                      m_savedTerrainRevision = 0;
    bool                          m_dirtyAtPlayStart    = false;
    DiscardAction                 m_discardAction       = DiscardAction::None;
    std::filesystem::path         m_discardLoadStart;
    bool                          m_discardPromptOpen   = false;
    bool                          m_terrainHeightDirty  = false;
    bool                          m_terrainSplatDirty   = false;
    char                          m_worldEnginePath[512]{};
    float                         m_worldEngineSize   = 1024.0f;
    float                         m_worldEngineHeight = 480.0f;
    std::string                   m_terrainSource;
    std::string                   m_terrainHeightFile;
    std::string                   m_terrainSplatFile;
    std::string                   m_terrainCoarseFile;
    std::string                   m_terrainTileDir;
    uint32_t                      m_terrainSeed     = 1337u;
    std::vector<Terrain::FoliageRecord> m_foliagePending;
    Terrain::FoliageCover               m_foliagePendingCover;
    std::vector<Terrain::TrailPath>     m_foliagePendingTrails;
    Terrain::SplatMap                   m_foliagePendingSplat;
    bool                                m_foliageAuthored = false;
    bool                                m_foliageStale    = false;
    std::atomic<bool>                   m_foliageRunning{ false };
    std::atomic<bool>                   m_foliageCancel{ false };
    std::atomic<bool>                   m_foliageDone{ false };
    std::atomic<float>                  m_foliageProgress{ 0.0f };
    std::mutex                          m_foliagePhaseMutex;
    char                                m_foliagePhase[64]{};
    bool                                m_foliageOk = false;
    bool                                m_foliageCoverOnly = false;
    bool                                m_foliageApplyTrails = false;
    bool                                m_foliageSplat = false;
    std::thread                         m_foliageThread;
    uint32_t                            m_trailGeneration = 0;
    uint32_t                            m_foliageTrailGeneration = 0;
    Terrain::TrailSet                   m_trails{};
    bool                                m_showTrails = true;
    bool                                m_trailDraw = false;
    int                                 m_trailSelected = -1;
    int                                 m_trailPoint = -1;
    bool                                m_trailDragging = false;
    bool                                m_trailMoved = false;
    bool                                m_trailMeshDirty = true;
    LineMesh                            m_trailCenter;
    LineMesh                            m_trailRibbon;
    LineMesh                            m_trailPick;
    FoliagePrototypes                   m_foliagePrototypes;
    FoliagePipeline                     m_foliagePipeline;
    GrassPipeline                       m_grassPipeline;
    TerrainPipeline                     m_terrainPipeline;
    WaterRendering                      m_waterRendering;
    std::string                   m_terrainAlbedoPath[Terrain::kMaxTerrainLayers];
    std::string                   m_terrainNormalPath[Terrain::kMaxTerrainLayers];
    std::string                   m_terrainOrmPath[Terrain::kMaxTerrainLayers];
    int   m_selectedPart       = 0;
    float m_gridSnap  = 1.0f;

    float m_moveSpeed = 8.0f;
    float m_lookSpeed = 0.005f;

    std::shared_ptr<Audio::SoundClip> m_sfxPlace;
    std::shared_ptr<Audio::SoundClip> m_sfxDelete;
    std::shared_ptr<Audio::SoundClip> m_sfxSave;

    bool m_dragging = false;
    int  m_lmbDownX = 0;
    int  m_lmbDownY = 0;
    Entity                                 m_gizmoHoverEntity{};
    Dark::EditorDetail::TranslateGizmoAxis m_gizmoHover    = Dark::EditorDetail::TranslateGizmoAxis::None;
    Dark::EditorDetail::TranslateGizmoAxis m_gizmoDragAxis = Dark::EditorDetail::TranslateGizmoAxis::None;
    Math::Vector3f                         m_gizmoDragStart{ 0.0f, 0.0f, 0.0f };
    Math::Vector3f                         m_gizmoGrabPoint{ 0.0f, 0.0f, 0.0f };
    UndoStack                              m_undo;
    PropertyGesture                        m_propGesture{ m_undo };

    char m_joinAddress[64]{"127.0.0.1"};

    bool          m_cliJoin     = false;
    NetRole m_lastNetRole = NetRole::Idle;

    Dark::AiSystem            m_ai;
    Dark::PlaySession         m_play;
    Dark::EditorPlayHooks     m_playHooks;
    Dark::DialogueController  m_dialogue;
    Dark::MoviePlayer         m_movie;
    std::vector<Dark::SceneBuildingDesc> m_sceneBuildings;
    bool                      m_showUpgrades = false;
    std::vector<Dark::QuestBanner> m_questBanners;
    Physics::PhysicsSurfaceCatalog m_surfaces;
    bool                      m_playMode = false;
    bool                      m_steadyAim = false;
    SandboxPlayState          m_vision;
    // Gold tracer sphere for a live rifle shot.
    AssetID                   m_tracerModelId = NULL_ASSET;

    bool                      m_suspendLiveStamp = false;
    int                       m_liveStamp = 0;
    Dark::Save::SaveSystem    m_save;
    Dark::Entity              m_playPlayer{};
    Dark::Entity              m_lootTarget{};
    // Target the loot card already drew. The pickup key takes all only after that first draw.
    Dark::Entity              m_lootShown{};
    std::string               m_defenseText;
    float                     m_defenseTextLeft = 0.0f;
    bool                      m_defenseParry    = false;
    Dark::Terrain::HeightMap           m_playGrid{};
    uint64_t                           m_walkBakedKey     = 0; // inputs of the last walk bake
    uint64_t                           m_walkPendingKey   = 0; // changed inputs waiting to settle
    float                              m_walkPendingAge   = 0.0f;
    float                              m_walkPollLeft     = 0.0f;
    uint32_t                           m_walkTerrainEpoch = 0; // bumps when terrain heights change in place
    std::vector<Dark::Math::AABox3f> m_playCubes;
    std::vector<Dark::Math::Sphere3f> m_playSpheres;
    float                  m_playGroundProbeY = 0.0f;
    std::vector<Dark::Entity>        m_playCubeEntities;
    std::vector<Dark::Entity>        m_playSphereEntities;
};
