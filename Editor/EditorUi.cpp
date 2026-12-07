#include "EditorApp.h"

#include "ContentDb/ContentDb.h"

#include "Play/DialogueFacts.h"
#include "Play/EnvironmentTick.h"

#include "Editor/EditorInternals.h"
#include "Editor/EditorObject.h"
#include "Scene/SceneFile.h"
#include "Water/WaterStream.h"
#include "ECS/Components.h"
#include "Network/Replication.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Core/PathText.h"
#include "Core/UiPalette.h"
#include "Editor/EditorTypeIcon.h"
#include "Ui/Icons.h"
#include "Ui/ImGuiTheme.h"
#include "Ui/ImGuiWidgets.h"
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
#include "Render/LineMesh.h"
#include "Render/MeshGen.h"
#include "Render/TaaJitter.h"
#include "Render/ModelDraw.h"
#include "Render/DebugRenderState.h"
#include "Math/MathDefines.h"
#include "Assets/Model.h"
#include "Assets/Material.h"
#include "Particles/ParticleMaterials.h"
#include "Core/EntityPins.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"
#include "Character/HealthComponent.h"
#include "Character/HealthDecalLife.h"
#include "Character/ThrowableView.h"
#include "Character/SkillXp.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/StatusDot.h"
#include "Particles/ParticleTick.h"
#include "Particles/StatusFxDriver.h"
#include "Sky/CloudVolume.h"
#include "Sky/Environment.h"

#include "Media/MovieCue.h"
#include "Media/MovieHud.h"

#include <imgui.h>

#include <algorithm>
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
    // The gesture recorder only needs to know whether some widget is still being held.
    uint32_t uiActiveId()
    {
        return ImGui::IsAnyItemActive() ? 1u : 0u;
    }
} // namespace

void EditorApp::drawEngineParticlePanel(EditorContext&, void* user)
{
    EditorApp& self = *static_cast<EditorApp*>(user);
    if (!self.m_showParticlePanel)
        return;
    if (ParticleEmitter* em = self.selectedEmitter())
    {
        self.m_particlePanel.draw(*em, &self.m_showParticlePanel);
        uint32_t burst = 0;
        if (self.m_particlePanel.consumeBurstRequest(burst))
            em->emitBurst(burst);
        if (const auto* xf = self.world().get<TransformComponent>(self.m_selected))
            em->setTransform(xf->position, xf->rotation);
        if (ParticleEmitterComponent* pe = self.world().get<ParticleEmitterComponent>(self.m_selected))
        {
            const bool         ribbon = em->desc().renderMode == ParticleEmitterDesc::RenderMode::Ribbon;
            AssetRef<Material> want   = internParticleSpriteMaterial(self.assets(), ribbon);
            AssetRef<Material> other  = internParticleSpriteMaterial(self.assets(), !ribbon);
            if (want && (pe->matAssetID == NULL_ASSET || (other && pe->matAssetID == other->id)))
                setParticleMaterial(self.world(), self.pins(), self.assets(), self.m_selected, want->id);
        }
    }
    else
    {
        if (ImGui::Begin("Particle System", &self.m_showParticlePanel))
        {
            ImGui::TextWrapped("Select a particle emitter in the scene (place with Create menu or key 3 then P), "
                               "drag the RGB arrows to move it, or create one below.");
            if (ImGui::Button(ICON_FA_BOLT "  Create Emitter at Cursor") && !self.netClientLocked())
            {
                self.m_placeArchetype     = "core:particle_emitter";
                self.m_queuePlaceAtCursor = true;
            }
            ImGui::Separator();
            ImGui::Text("Place type: %s", self.m_placeArchetype.c_str());
        }
        ImGui::End();
    }
}

void EditorApp::drawEngineAnimPanel(EditorContext&, void* user)
{
    EditorApp& self = *static_cast<EditorApp*>(user);
    if (!self.m_showAnimPanel)
        return;
    if (AnimGraphComponent* ag = self.selectedAnimGraph())
        self.m_animPanel.draw(*ag, self.assets(), &self.m_showAnimPanel);
    else
    {
        if (ImGui::Begin("Animation", &self.m_showAnimPanel))
        {
            ImGui::TextWrapped("Select a skinned glTF (File → Load Model) to preview clips and edit *.anim.json.");
            const ModelComponent* mc    = self.m_selected.valid() ? self.world().get<ModelComponent>(self.m_selected) : nullptr;
            const AssetRef<Model> model = mc ? self.assets().getAs<Model>(mc->modelAssetID) : AssetRef<Model>{};
            if (model && model->skeleton())
            {
                if (ImGui::Button(ICON_FA_PLAY "  Attach animation graph"))
                    self.ensureAnimGraphOnSelected();
            }
            else if (model)
                ImGui::TextDisabled("Selected model has no skeleton.");
        }
        ImGui::End();
    }
}

void EditorApp::drawEngineHsmPanel(EditorContext&, void* user)
{
    EditorApp& self = *static_cast<EditorApp*>(user);
    if (self.m_showHsmPanel)
        self.m_hsmPanel.draw(self.assets(), &self.m_showHsmPanel);
}

void EditorApp::drawEngineDialoguePanel(EditorContext&, void* user)
{
    EditorApp& self = *static_cast<EditorApp*>(user);
    if (ImGui::IsKeyPressed(ImGuiKey_F9, false) && !ImGui::GetIO().WantTextInput)
        self.m_showDialoguePanel = !self.m_showDialoguePanel;
    if (self.m_showDialoguePanel)
        self.m_dialoguePanel.draw(&self.m_showDialoguePanel);
}

void EditorApp::drawEngineAudioPanel(EditorContext&, void* user)
{
    EditorApp& self = *static_cast<EditorApp*>(user);
    self.m_audioPanel.draw(self.audio(), self.assets(), &self.m_showAudioPanel);
}

void EditorApp::drawEditorUi()
{
    if (!m_imgui.isReady())
        return;

    if (ImGui::BeginMainMenuBar())
    {
        if (ImGui::BeginMenu("File"))
        {
            const bool sceneOk = !netSceneLocked();
            if (ImGui::MenuItem(ICON_FA_CUBE "  New 3D Scene", nullptr, false, sceneOk))
                requestDiscardGuard(DiscardAction::NewScene);
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK "  Save Scene...", "Ctrl+S", false, !m_playMode))
                saveSceneWithDialog();
            if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN "  Load Scene...", "Ctrl+O", false, sceneOk))
                requestDiscardGuard(DiscardAction::LoadScene, m_scenePath);
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_CUBE "  Load Model...", nullptr, false, sceneOk))
                loadGltfModel();
            if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK "  Save Model", nullptr, selectedModel() != nullptr))
                saveGltfModel();
            if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK "  Save Model As...", nullptr, selectedModel() != nullptr))
                saveGltfModelAs();
            if (ImGui::MenuItem(ICON_FA_FILE "  Open 3D Level...", nullptr, false, sceneOk))
                requestDiscardGuard(DiscardAction::LoadScene, defaultScenePath("level.json"));
            if (!sceneOk && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("Disconnect before changing the scene");
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_RIGHT_FROM_BRACKET "  Quit", "Esc"))
                requestDiscardGuard(DiscardAction::Quit);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit"))
        {
            const bool editOk = !m_playMode && !netClientLocked();
            char       undoText[64];
            char       redoText[64];
            if (const EditorCommand* top = m_undo.undoTop())
                std::snprintf(undoText, sizeof(undoText), "Undo %s", top->label());
            else
                std::snprintf(undoText, sizeof(undoText), "Undo");
            if (const EditorCommand* top = m_undo.redoTop())
                std::snprintf(redoText, sizeof(redoText), "Redo %s", top->label());
            else
                std::snprintf(redoText, sizeof(redoText), "Redo");
            if (ImGui::MenuItem(undoText, "Ctrl+Z", false, editOk && m_undo.canUndo()))
                undoEdit();
            if (ImGui::MenuItem(redoText, "Ctrl+Y", false, editOk && m_undo.canRedo()))
                redoEdit();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Panels"))
        {
            ImGui::MenuItem(ICON_FA_BOLT "  Particle Panel", "F2", &m_showParticlePanel);
            ImGui::MenuItem(ICON_FA_PLAY "  Animation Panel", "F4", &m_showAnimPanel);
            ImGui::MenuItem(ICON_FA_LIST "  HSM Panel", "F8", &m_showHsmPanel);
            ImGui::MenuItem(ICON_FA_FILE "  Dialogue", "F9", &m_showDialoguePanel);
            ImGui::MenuItem(ICON_FA_VOLUME_HIGH "  Audio", nullptr, &m_showAudioPanel);
            ImGui::MenuItem(ICON_FA_FOLDER_OPEN "  Assets", "F10", &m_showAssetBrowser);
            ImGui::MenuItem("Content", nullptr, &m_showContentReport);
            ImGui::MenuItem(ICON_FA_CUBE "  Model Parts", nullptr, &m_showModelParts);
            ImGui::MenuItem(ICON_FA_CUBE "  Material", nullptr, &m_showMaterialEditor);
            ImGui::MenuItem(ICON_FA_LAYER_GROUP "  Terrain", nullptr, &m_showTerrainPanel);
            ImGui::MenuItem("Water", nullptr, &m_showWaterTools);
            ImGui::MenuItem("Wind", nullptr, &m_showWindPanel);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Viewport"))
        {
            ImGui::MenuItem(ICON_FA_EYE "  Grid", nullptr, &m_showGrid);
            ImGui::MenuItem(ICON_FA_CUBE "  Solid Ground", nullptr, &m_showSolid);
            ImGui::SliderFloat(ICON_FA_GAUGE_HIGH "  Fly speed (m/s)", &m_moveSpeed, 1.0f, 400.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("WASD / climb. Shift still multiplies by 2.5. Default 8 for models.");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Rendering"))
        {
            if (ImGui::MenuItem("Instanced static meshes", nullptr, &renderer().debugState().instancedStatic))
                DE_LOG_INFO("Editor: instanced static = {}", renderer().debugState().instancedStatic);
            if (ImGui::MenuItem("Indirect static draws", nullptr, &renderer().debugState().instancedIndirect))
                DE_LOG_INFO("Editor: indirect static draws = {}", renderer().debugState().instancedIndirect);
            if (ImGui::MenuItem("GPU particles", nullptr, &renderer().debugState().gpuParticles))
                DE_LOG_INFO("Editor: GPU particles = {}", renderer().debugState().gpuParticles);
            {
                bool aces = renderer().debugState().aces;
                if (ImGui::MenuItem("ACES Tonemap", nullptr, aces))
                    renderer().debugState().aces = !aces;
            }
            bool legacyAlbedo = renderer().debugState().legacyUnormAlbedo;
            if (ImGui::MenuItem("Legacy UNORM albedo", nullptr, legacyAlbedo))
            {
                renderer().debugState().legacyUnormAlbedo = !legacyAlbedo;
                renderer().gpuResources().setAlbedoSamplingRaw(renderer().debugState().legacyUnormAlbedo);
                if (m_haveTerrain && m_terrainMaterial.isValid())
                    m_terrainMaterial.setLayerSamplingRaw(renderer(), renderer().debugState().legacyUnormAlbedo);
            }
            {
                bool albedoLinear = renderer().debugState().showAlbedoLinear;
                if (ImGui::MenuItem("Show albedo (linear)", nullptr, albedoLinear))
                    renderer().debugState().showAlbedoLinear = !albedoLinear;
                bool albedoRaw = renderer().debugState().showAlbedoRaw;
                if (ImGui::MenuItem("Show albedo (raw UNORM)", nullptr, albedoRaw))
                {
                    renderer().debugState().showAlbedoRaw = !albedoRaw;
                    renderer().setLightingAlbedoRaw(renderer().debugState().showAlbedoRaw);
                }
                ImGui::MenuItem("G-buffer Tiles", "F11", &m_showGBuffer);
                ImGui::MenuItem("Velocity Tile", nullptr, &m_showVelocity);
                ImGui::MenuItem("Bloom", nullptr, &renderer().debugState().bloom);
                ImGui::MenuItem("TAA", nullptr, &renderer().debugState().taa);
                ImGui::MenuItem("Motion Blur", nullptr, &renderer().debugState().motionBlur);
                ImGui::MenuItem("Local Lights", nullptr, &renderer().debugState().localLights);
                ImGui::MenuItem("Shadow map tiles", nullptr, &renderer().debugState().shadowMapTiles);
                {
                    const char* shadowDbg[] = { "Off", "Shadow factor", "Face id" };
                    int mode = renderer().debugState().localShadowDebug;
                    if (mode < 0 || mode > 2)
                        mode = 0;
                    if (ImGui::Combo("Local shadow", &mode, shadowDbg, 3))
                        renderer().debugState().localShadowDebug = mode;
                }
                ImGui::MenuItem("Cloud Volumes", nullptr, &renderer().debugState().clouds);
            }
            if (m_sceneMode == SceneMode::Scene3D)
            {
                if (ImGui::MenuItem("Walkable mesh", nullptr, &renderer().debugState().showWalkability))
                {
                    DE_LOG_INFO("Editor: walkable mesh = {}", renderer().debugState().showWalkability);
                    if (renderer().debugState().showWalkability)
                        bakePlayWalkability();
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip(
                        "Hunter walk bake. Each color is one island. Gaps are water, steep ground, or a solid. Rebakes on its own a moment after terrain, water or solids change (edit mode).");
                DebugRenderState& decalDbg = renderer().debugState();
                if (ImGui::MenuItem("Decals", nullptr, &decalDbg.decalsEnabled))
                    DE_LOG_INFO("Editor: decals = {}", decalDbg.decalsEnabled);
                bool decalVolumes = decalDbg.decalsDebug != 0;
                if (ImGui::MenuItem("Decal volumes", nullptr, &decalVolumes))
                {
                    decalDbg.decalsDebug = decalVolumes ? 1 : 0;
                    DE_LOG_INFO("Editor: decal volumes = {}", decalDbg.decalsDebug);
                }
                const DecalFrameStats decalStats = m_scene.decalStats();
                ImGui::Text("Decals  alive %u  drawn %u  culled %u  inside %u  tris %u  recycle %u",
                    decalStats.alive, decalStats.drawn, decalStats.culled, decalStats.inside, decalStats.triangles, decalStats.recycleCount);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Create"))
        {
            const bool createOk = !netClientLocked();
            const char* modeName = "3d";
            std::vector<const Archetype*> placeable;
            for (const Archetype& archetype : archetypes())
            {
                if (archetypeVisibleInMode(archetype, modeName))
                    placeable.push_back(&archetype);
            }
            std::sort(placeable.begin(), placeable.end(), [](const Archetype* a, const Archetype* b) {
                if (a->editor.hotkey.empty() != b->editor.hotkey.empty())
                    return !a->editor.hotkey.empty();
                if (a->editor.hotkey != b->editor.hotkey)
                    return a->editor.hotkey < b->editor.hotkey;
                return a->name < b->name;
            });
            for (const Archetype* archetype : placeable)
            {
                const std::string shown = archetype->editor.label.empty() ? archetype->name : archetype->editor.label;
                std::string shortcut = archetype->editor.hotkey;
                if (!shortcut.empty())
                    shortcut += "+P";
                const std::string label = std::string(iconForContentName(archetype->editor.icon)) + "  " + shown;
                if (ImGui::MenuItem(label.c_str(), shortcut.empty() ? nullptr : shortcut.c_str(), false, createOk))
                {
                    m_placeArchetype     = archetype->name;
                    m_queuePlaceAtCursor = true;
                }
                if (!archetype->editor.tooltip.empty())
                    ImGui::SetItemTooltip("%s", archetype->editor.tooltip.c_str());
            }
            if (ImGui::MenuItem(ICON_FA_BOLT "  Glow Prop", nullptr, false, createOk))
                m_queueGlowProp = true;
            if (!createOk && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("Spectators cannot place or delete objects");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Play"))
        {
            const bool playOk = !netClientLocked();
            if (ImGui::MenuItem(m_playMode ? ICON_FA_PAUSE "  Stop Play" : ICON_FA_PLAY "  Play Scene", "F12", m_playMode, playOk))
                togglePlayMode();
            ImGui::SetItemTooltip("Possess the Player. WASD move, mouse look, Space jump, LMB attack.");
            ImGui::EndMenu();
        }
        drawNetworkMenu();
        drawDebugMenu();
        ImGui::EndMainMenuBar();
    }
    drawUnsavedChangesPrompt();

    const float toolbarH = ImGui::GetFrameHeight() + 4.0f;
    {
        const ImGuiViewport* barVp = ImGui::GetMainViewport();
        if (barVp)
        {
            ImGui::SetNextWindowPos(barVp->WorkPos);
            ImGui::SetNextWindowSize(ImVec2(barVp->WorkSize.x, toolbarH));
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        const ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize
            | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("##editorToolbar", nullptr, barFlags))
        {
            const bool playOk = !netClientLocked();
            ImGui::BeginDisabled(!playOk);
            if (ImGui::Button(m_playMode ? ICON_FA_PAUSE "  Stop" : ICON_FA_PLAY "  Play"))
                togglePlayMode();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(m_playMode);
            if (ImGui::Button(ICON_FA_FLOPPY_DISK "  Save"))
                saveSceneWithDialog();
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(m_showGrid ? ICON_FA_EYE "  Grid" : "Grid"))
                m_showGrid = !m_showGrid;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(140.0f);
            ImGui::SliderFloat("Fly", &m_moveSpeed, 1.0f, 400.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("WASD / climb. Shift still multiplies by 2.5. Default 8 for models.");
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
    }

    drawAssetBrowser();
    drawContentReport();

    beginPassthruDockSpace("EditorDockHost", ImGui::GetFrameHeight(), toolbarH);

    if (m_sceneMode == SceneMode::Scene3D)
    {
        ImGui::SetNextWindowSize(ImVec2(uiPx(420.0f), uiPx(560.0f)), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Lighting"))
        {
            if (ImGui::BeginTabBar("##lighting"))
            {
                if (ImGui::BeginTabItem("IBL"))
                {
                    DebugRenderState& iblDbg = renderer().debugState();
                    const bool        props  = Dark::BeginPropTable("ibl");
                    if (Dark::PropCheckbox("Enabled", &iblDbg.iblEnabled))
                        DE_LOG_INFO(LogCategory::Render, "Ibl: enabled={} debug={}", iblDbg.iblEnabled, iblDbg.iblDebug);
                    Dark::PropSlider("Intensity", &m_sceneWorld.ibl.intensity, 0.0f, 4.0f, "%.2f");
                    float rotDeg = m_sceneWorld.ibl.rotationRadY * Math::RadToDeg;
                    if (Dark::PropSlider("Rotation", &rotDeg, -180.0f, 180.0f, "%.1f deg"))
                        m_sceneWorld.ibl.rotationRadY = rotDeg * Math::DegToRad;
                    const char* debugViews[] = { "Off", "Irradiance", "Prefilter lod0", "LUT" };
                    if (Dark::PropCombo("Debug view", &iblDbg.iblDebug, debugViews, 4))
                    {
                        if (iblDbg.iblDebug < 0)
                            iblDbg.iblDebug = 0;
                        if (iblDbg.iblDebug > 3)
                            iblDbg.iblDebug = 3;
                        DE_LOG_INFO(LogCategory::Render, "Ibl: enabled={} debug={}", iblDbg.iblEnabled, iblDbg.iblDebug);
                    }
                    if (props)
                        Dark::EndPropTable();
                    ImGui::TextUnformatted(m_sceneWorld.ibl.virtualPath.empty() ? "(off)" : m_sceneWorld.ibl.virtualPath.c_str());
                    ImGui::TextDisabled("Bake %s", m_sceneWorld.ibl.enabled ? "ready" : "off / failed");
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("SSAO"))
                {
                    DebugRenderState& ssaoDbg = renderer().debugState();
                    const bool        props   = Dark::BeginPropTable("ssao");
                    if (Dark::PropCheckbox("Enabled", &ssaoDbg.ssaoEnabled))
                    {
                        m_sceneWorld.ssao.enabled = ssaoDbg.ssaoEnabled;
                        DE_LOG_INFO(LogCategory::Render, "Ssao: enabled={} debug={}", ssaoDbg.ssaoEnabled, ssaoDbg.ssaoDebug);
                    }
                    if (Dark::PropCheckbox("Async compute", &ssaoDbg.asyncCompute))
                        DE_LOG_INFO(LogCategory::Render, "rg.asyncCompute={}", ssaoDbg.asyncCompute);
                    Dark::PropSlider("Intensity", &m_sceneWorld.ssao.intensity, 0.0f, 1.0f, "%.2f");
                    Dark::PropSlider("Radius", &m_sceneWorld.ssao.radius, 0.05f, 2.0f, "%.2f");
                    Dark::PropSlider("Power", &m_sceneWorld.ssao.power, 0.5f, 4.0f, "%.2f");
                    const char* ssaoDebugViews[] = { "Off", "SSAO factor" };
                    if (Dark::PropCombo("Debug view", &ssaoDbg.ssaoDebug, ssaoDebugViews, 2))
                    {
                        if (ssaoDbg.ssaoDebug < 0)
                            ssaoDbg.ssaoDebug = 0;
                        if (ssaoDbg.ssaoDebug > 1)
                            ssaoDbg.ssaoDebug = 1;
                        DE_LOG_INFO(LogCategory::Render, "Ssao: enabled={} debug={}", ssaoDbg.ssaoEnabled, ssaoDbg.ssaoDebug);
                    }
                    if (props)
                        Dark::EndPropTable();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("SSR"))
                {
                    DebugRenderState& ssrDbg = renderer().debugState();
                    const bool        props  = Dark::BeginPropTable("ssr");
                    if (Dark::PropCheckbox("Enabled", &ssrDbg.ssrEnabled))
                    {
                        m_sceneWorld.ssr.enabled = ssrDbg.ssrEnabled;
                        DE_LOG_INFO(LogCategory::Render, "Ssr: enabled={} debug={}", ssrDbg.ssrEnabled, ssrDbg.ssrDebug);
                    }
                    Dark::PropSlider("Max roughness", &m_sceneWorld.ssr.maxRoughness, 0.05f, 1.0f, "%.2f");
                    Dark::PropSlider("Thickness", &m_sceneWorld.ssr.thickness, 0.02f, 2.0f, "%.2f m");
                    Dark::PropSlider("Stride", &m_sceneWorld.ssr.stride, 1.0f, 8.0f, "%.1f px");
                    Dark::PropSlider("Edge fade", &m_sceneWorld.ssr.edgeFade, 0.0f, 0.25f, "%.2f");
                    const char* ssrDebugViews[] = { "Off", "Radiance", "Confidence" };
                    if (Dark::PropCombo("Debug view", &ssrDbg.ssrDebug, ssrDebugViews, 3))
                    {
                        if (ssrDbg.ssrDebug < 0)
                            ssrDbg.ssrDebug = 0;
                        if (ssrDbg.ssrDebug > 2)
                            ssrDbg.ssrDebug = 2;
                        DE_LOG_INFO(LogCategory::Render, "Ssr: enabled={} debug={}", ssrDbg.ssrEnabled, ssrDbg.ssrDebug);
                    }
                    if (props)
                        Dark::EndPropTable();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Sky"))
                {
                    drawSkyPanel();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            const Rg::RenderGraph& graph = m_frameComposer.graph();
            const uint64_t         hits  = graph.planCacheHits();
            const uint64_t         n     = hits + graph.planCacheMisses();
            ImGui::TextDisabled("Plan cache  %.1f%%  (%llu hits / %llu compiles)", static_cast<double>(graph.planCacheHitRate()) * 100.0,
                                static_cast<unsigned long long>(hits), static_cast<unsigned long long>(n));
        }
        ImGui::End();
    }

    // Draw callbacks own their open checks: a closed audio panel must stop preview, and F9 must toggle dialogue.
    EditorContext ctx{};
    ctx.world    = &world();
    ctx.selected = m_selected;
    ctx.playing  = m_playMode;
    for (const EditorPanelDesc& panel : m_registry.panels())
    {
        if (panel.draw)
            panel.draw(ctx, panel.user);
    }

    if (ImGui::Begin("Scene"))
    {
        ImGui::TextUnformatted("Mode: 3D");
        ImGui::TextWrapped("%s", pathUtf8(m_scenePath).c_str());
        ImGui::Separator();
        world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
            const bool selected = m_selected.valid() && m_selected.id() == e.id();
            ImGui::PushID(static_cast<int>(e.id()));
            char label[160];
            const Archetype* arch = so.source.archetype.empty() ? nullptr : findArchetype(so.source.archetype);
            const char* icon = sceneIsPlaceholder(so.source)
                ? ICON_FA_XMARK
                : iconForContentName(arch ? std::string_view(arch->editor.icon) : std::string_view{});
            std::string shown = sceneIsPlaceholder(so.source) ? std::string("Missing") : editorArchetypeLabel(so.source.archetype);
            if (sceneHasBehavior(so.source, "model"))
            {
                if (const ModelComponent* mc = world().get<ModelComponent>(e))
                {
                    if (const auto model = assets().getAs<Model>(mc->modelAssetID); model && !model->sourcePath().empty())
                        shown = pathUtf8(model->sourcePath().filename());
                }
            }
            if (drawTypeIconImage(archetypeIconId(so.source.archetype)))
                std::snprintf(label, sizeof(label), "%s##%u", shown.c_str(), e.id());
            else
                std::snprintf(label, sizeof(label), "%s  %s##%u", icon, shown.c_str(), e.id());
            if (ImGui::Selectable(label, selected))
                m_selected = e;
            ImGui::PopID();
        });
        world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
            if (world().has<EditorObjectComponent>(e))
                return;
            if (const TagComponent* tag = world().get<TagComponent>(e))
            {
                if (tag->name == "Shield")
                    return;
            }
            const bool selected = m_selected.valid() && m_selected.id() == e.id();
            ImGui::PushID(static_cast<int>(e.id()) + 100000);
            const auto model = assets().getAs<Model>(mc.modelAssetID);
            const std::string name = (model && !model->sourcePath().empty())
                ? pathUtf8(model->sourcePath().filename())
                : std::string("glTF");
            char label[160];
            if (drawTypeIconImage(archetypeIconId("core:model")))
                std::snprintf(label, sizeof(label), "%s##%u", name.c_str(), e.id());
            else
                std::snprintf(label, sizeof(label), "%s  %s##%u", iconForContentName("cube"), name.c_str(), e.id());
            if (ImGui::Selectable(label, selected))
            {
                m_selected           = e;
                m_showModelParts     = true;
                m_showMaterialEditor = true;
            }
            ImGui::PopID();
        });
    }
    ImGui::End();

    drawModelPartsPanel();
    drawMaterialPanel();
    drawTerrainPanel();
    drawWaterTools();
    drawWindPanel();

    if (m_sceneMode == SceneMode::Scene3D)
    {
        drawInspector3D();
        // Play does not record inspector edits. endFrame must not commit a gesture left open when Play started.
        if (!m_playMode)
            m_propGesture.endFrame(uiActiveId());
        if (!m_playMode)
            drawTranslateGizmos();
        if (m_playMode)
        {
            drawPlayHud();
            drawLoot();
            drawUpgrades();
        }
        drawMovieHud(m_movie, true);
    }

    drawStatusBar();
    drawAssetDropTarget();
}

void EditorApp::drawSkyPanel()
{
    const Vector3f lc = m_sceneWorld.env.lightColor();
    ImGui::ColorButton("##light", ImVec4(lc.x, lc.y, lc.z, 1.0f), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(18.0f, 18.0f));
    ImGui::SameLine();
    ImGui::Text("Sun  elev %.0f deg", static_cast<double>(RadiansToDegrees(m_sceneWorld.env.sunElevation())));

    float tod = m_sceneWorld.env.timeOfDay;
    if (Dark::PropSlider("Time of day", &tod, 0.0f, 23.99f, "%.2f h"))
    {
        m_sceneWorld.env.timeOfDay = tod;
        m_sceneWorld.env.evaluate();
        applySkyToLights();
    }
    bool animate = m_sceneWorld.env.timeScale > 0.0f;
    if (Dark::PropCheckbox("Animate time", &animate))
    {
        m_sceneWorld.env.timeScale = animate ? 0.35f : 0.0f;
        DE_LOG_INFO("Sky: time scale = {:.2f} h/s", m_sceneWorld.env.timeScale);
    }

    auto weatherBtn = [&](const char* label, const Sky::WeatherState& w, const ImVec4& col) {
        ImGui::PushStyleColor(ImGuiCol_Button, col);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(col.x + 0.12f, col.y + 0.12f, col.z + 0.12f, 1.0f));
        if (ImGui::Button(label, ImVec2(uiPx(72.0f), uiPx(28.0f))))
        {
            m_sceneWorld.env.weather = w;
            m_sceneWorld.env.cloudLayer.windSpeedMps = Sky::cloudWindSpeedMpsFor(w);
            m_sceneWorld.env.evaluate();
            applySkyToLights();
            DE_LOG_INFO("Sky: weather {}", label);
        }
        ImGui::PopStyleColor(2);
    };
    weatherBtn("Clear", Sky::WeatherState::Clear(), ImVec4(0.20f, 0.45f, 0.72f, 1.0f));
    ImGui::SameLine();
    weatherBtn("Partly", Sky::WeatherState::PartlyCloudy(), ImVec4(0.32f, 0.42f, 0.55f, 1.0f));
    ImGui::SameLine();
    weatherBtn("Overcast", Sky::WeatherState::Overcast(), ImVec4(0.38f, 0.40f, 0.42f, 1.0f));
    ImGui::SameLine();
    weatherBtn("Storm", Sky::WeatherState::Storm(), ImVec4(0.28f, 0.22f, 0.40f, 1.0f));
    ImGui::TextDisabled("Time drives the directional light and cloud lighting.");

    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::CollapsingHeader("Clouds", ImGuiTreeNodeFlags_DefaultOpen))
    {
        Sky::CloudLayerDesc& cl = m_sceneWorld.env.cloudLayer;
        if (Dark::PropSlider("Coverage", &m_sceneWorld.env.weather.cloudCoverage, 0.0f, 1.0f, "%.2f"))
        {
            m_sceneWorld.env.evaluate();
            applySkyToLights();
        }
        if (Dark::PropSlider("Altitude (m)", &cl.altitude, 500.0f, 8000.0f, "%.0f"))
            m_sceneWorld.env.evaluate();
        if (Dark::PropSlider("Amount", &cl.amount, 0.0f, 2.0f, "%.2f"))
            m_sceneWorld.env.evaluate();
        Dark::PropSlider("Wind speed (m/s)", &cl.windSpeedMps, 0.0f, 20.0f, "%.1f");
        Dark::PropFloat2("Wind dir", &m_sceneWorld.env.weather.windDir.x, 0.01f);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Sky deck, drawn with the sky. A Cloud Volume is a separate object. It draws only when that volume is enabled and Rendering → Cloud Volumes is on.");
        ImGui::PopStyleColor();
    }
}

void EditorApp::drawContentReport()
{
    if (!m_showContentReport)
        return;
    if (!ImGui::Begin("Content", &m_showContentReport))
    {
        ImGui::End();
        return;
    }
    ImGui::TextUnformatted("Packages");
    for (const ContentPackage& package : contentPackages())
    {
        ImGui::BulletText("%s  %s%s", package.id.c_str(), package.version.c_str(), package.enabled ? "" : "  (disabled)");
    }
    if (contentPackages().empty())
        ImGui::TextDisabled("No packages loaded.");
    if (!contentIssues().empty())
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Issues");
        for (const ContentIssue& issue : contentIssues())
            ImGui::TextWrapped("%s: %s", issue.packageId.c_str(), issue.message.c_str());
    }
    if (!catalogIssues().empty())
    {
        ImGui::Separator();
        ImGui::TextColored(toImVec4(UiPalette::kDanger), "Missing catalogs");
        for (const ContentIssue& issue : catalogIssues())
            ImGui::TextWrapped("%s: %s", issue.packageId.c_str(), issue.message.c_str());
    }
    ImGui::End();
}

namespace
{
    // Records inspector edits as undo entries. Play mode edits are not recorded: Stop restores the authored scene.
    struct InspectorUndo
    {
        PropertyGesture* gesture = nullptr;
        World*           world   = nullptr;
        Entity           entity{};
        bool             record = false;

        template <typename Comp, typename T>
        void note(T Comp::* member, const T& before, const T& after, const char* label, typename PropertyChange<Comp, T>::Hook hook = nullptr) const
        {
            if (record)
                gesture->edited(*world, entity, member, before, after, uiActiveId(), label, hook);
        }

        template <typename Comp, typename T>
        void note(T Comp::* first, T Comp::* second, const T& beforeFirst, const T& afterFirst, const T& beforeSecond, const T& afterSecond,
                  const char* label, typename PropertyChangePair<Comp, T>::Hook hook = nullptr) const
        {
            if (record)
                gesture->edited(*world, entity, first, second, beforeFirst, afterFirst, beforeSecond, afterSecond, uiActiveId(), label, hook);
        }

        // Runs `draw(T&)` on the field and records the edit when it reports one.
        template <typename Comp, typename T, typename Draw>
        bool field(Comp& comp, T Comp::* member, const char* label, Draw&& draw, typename PropertyChange<Comp, T>::Hook hook = nullptr) const
        {
            const T before = comp.*member;
            const bool changed = draw(comp.*member);
            if (changed)
                note(member, before, comp.*member, label, hook);
            return changed;
        }
    };

    // The scene record keeps the light color for the marker tint, so it follows the component.
    void mirrorLightColor(World& world, Entity e)
    {
        EditorObjectComponent* so = world.get<EditorObjectComponent>(e);
        if (!so)
            return;
        Vector3f color{};
        if (const LocalLightComponent* local = world.get<LocalLightComponent>(e))
            color = local->color;
        else if (const AmbientLightComponent* ambient = world.get<AmbientLightComponent>(e))
            color = ambient->color;
        else
            return;
        so->color[0] = color.x;
        so->color[1] = color.y;
        so->color[2] = color.z;
    }
} // namespace

void EditorApp::drawInspector3D()
{
    if (!ImGui::Begin("Inspector"))
    {
        ImGui::End();
        return;
    }
    const InspectorUndo undo{ &m_propGesture, &world(), m_selected, !m_playMode && !netClientLocked() };

    if (const ModelComponent* mc = m_selected.valid() ? world().get<ModelComponent>(m_selected) : nullptr)
    {
        auto* xf = world().get<TransformComponent>(m_selected);
        const auto model = assets().getAs<Model>(mc->modelAssetID);
        ImGui::TextUnformatted("Selected: glTF Model");
        if (model)
            ImGui::TextWrapped("%s", pathUtf8(model->sourcePath()).c_str());
        if (xf)
        {
            ImGui::BeginDisabled(netClientLocked());
            const Vector3f posBefore = xf->position;
            float pos[3] = { xf->position.x, xf->position.y, xf->position.z };
            if (Dark::PropFloat3("Position", pos, 0.05f))
            {
                xf->position.x = pos[0];
                xf->position.y = pos[1];
                xf->position.z = pos[2];
                undo.note(&TransformComponent::position, posBefore, xf->position, "Move");
            }
            const Vector3f scaleBefore = xf->scale;
            float scale[3] = { xf->scale.x, xf->scale.y, xf->scale.z };
            if (Dark::PropFloat3("Scale", scale, 0.01f, 0.01f, 100.0f))
            {
                xf->scale.x = Max(0.01f, scale[0]);
                xf->scale.y = Max(0.01f, scale[1]);
                xf->scale.z = Max(0.01f, scale[2]);
                undo.note(&TransformComponent::scale, scaleBefore, xf->scale, "Scale");
            }
            ImGui::EndDisabled();
        }
        if (ImGui::Button("Open Parts / Material"))
        {
            m_showModelParts     = true;
            m_showMaterialEditor = true;
        }
        drawPhysicsInspector(m_selected);
        ImGui::End();
        return;
    }

    EditorObjectComponent* so = findObject(m_selected);
    if (!so)
    {
        ImGui::TextUnformatted("No selection. Click an object or press 4+P / 5+P to place a light.");
        ImGui::End();
        return;
    }

    auto* xf = world().get<TransformComponent>(m_selected);
    if (!xf)
    {
        ImGui::TextUnformatted("Selected entity has no transform.");
        ImGui::End();
        return;
    }

    const bool locked   = netClientLocked();
    const bool envLight = editorGlobalLight(so->source);
    ImGui::Text("Selected: %s", editorArchetypeLabel(so->source.archetype).c_str());
    if (sceneIsPlaceholder(so->source))
        ImGui::TextWrapped("This object is kept and written back unchanged.");
    else if (sceneIsDataDriven(so->source))
    {
        ImGui::Text("Archetype: %s", so->source.archetype.c_str());
        if (const Archetype* archetype = findArchetype(so->source.archetype))
        {
            for (const ArchetypeBehavior& behavior : archetype->behaviors)
                ImGui::BulletText("%s", behavior.name.c_str());
        }
        if (HealthComponent* hp = world().get<HealthComponent>(m_selected))
            ImGui::Text("HP  %.0f / %.0f", static_cast<double>(hp->health.hp()), static_cast<double>(hp->health.maxHp()));
    }
    if (editorPawn(so->source))
    {
        if (HealthComponent* hp = world().get<HealthComponent>(m_selected))
            ImGui::Text("HP  %.0f / %.0f", static_cast<double>(hp->health.hp()), static_cast<double>(hp->health.maxHp()));
        if (JumpAttackComponent* jac = world().get<JumpAttackComponent>(m_selected))
            ImGui::Text("Jump cooldown  %.2fs", static_cast<double>(jac->jump.cooldownLeft()));
        if (sceneHasBehavior(so->source, "player.controller") && ImGui::Button(ICON_FA_PLAY "  Play from here") && !m_playMode)
            togglePlayMode();
        if (sceneHasBehavior(so->source, "ai.hunter"))
        {
            EditorContext ctx{};
            ctx.world    = &world();
            ctx.selected = m_selected;
            ctx.playing  = m_playMode;
            for (const EditorInspectorDesc& inspector : m_registry.inspectors())
            {
                if (inspector.draw && inspector.typeName && std::strcmp(inspector.typeName, "ai.hunter") == 0)
                    inspector.draw(ctx, m_selected, inspector.user);
            }
        }
        ImGui::TextDisabled("F12 plays the scene. Place hunters or wolves, then Play to fight.");
    }
    else if (sceneHasBehavior(so->source, "model"))
    {
        if (const ModelComponent* mc = world().get<ModelComponent>(m_selected))
        {
            if (const auto model = assets().getAs<Model>(mc->modelAssetID))
                ImGui::TextWrapped("%s", pathUtf8(model->sourcePath()).c_str());
        }
        if (ImGui::Button("Open Model Parts"))
        {
            m_showModelParts     = true;
            m_showMaterialEditor = true;
        }
    }
    ImGui::BeginDisabled(locked);
    const Vector3f posBefore = xf->position;
    float pos[3] = { xf->position.x, xf->position.y, xf->position.z };
    if (Dark::PropFloat3("Position", pos, 0.05f))
    {
        xf->position.x = pos[0];
        xf->position.y = pos[1];
        xf->position.z = pos[2];
        syncGlowPairPosition(world(), m_selected);
        undo.note(&TransformComponent::position, posBefore, xf->position, "Move", &syncGlowPairPosition);
    }

    if (auto* amb = world().get<AmbientLightComponent>(m_selected))
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Ambient Light");
        undo.field(*amb, &AmbientLightComponent::enabled, "Ambient Enabled", [](bool& v) { return Dark::PropCheckbox("Enabled", &v); });
        // Color is not authored: applySkyToLights overwrites it from the sky every tick, as with the sun.
        ImGui::BeginDisabled();
        Dark::PropColor3("Color", &amb->color.x);
        ImGui::EndDisabled();
        undo.field(*amb, &AmbientLightComponent::intensity, "Ambient Intensity", [](float& v) { return Dark::PropFloat("Intensity", &v, 0.01f, 0.0f, 8.0f); });
        ImGui::TextDisabled("Fills the whole scene. Color follows Sky / time of day. Position is only a handle.");
    }
    else if (auto* sun = world().get<DirectionalLightComponent>(m_selected))
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Directional Light");
        undo.field(*sun, &DirectionalLightComponent::enabled, "Sun Enabled", [](bool& v) { return Dark::PropCheckbox("Enabled", &v); });
        ImGui::BeginDisabled();
        Dark::PropColor3("Color", &sun->color.x);
        ImGui::EndDisabled();
        undo.field(*sun, &DirectionalLightComponent::intensity, "Sun Intensity", [](float& v) { return Dark::PropFloat("Intensity", &v, 0.01f, 0.0f, 8.0f); });
        float pitch = 0.0f, yaw = 0.0f, roll = 0.0f;
        eulerXYZFromQuat(xf->rotation, pitch, yaw, roll);
        float eulerDeg[3] = {
            RadiansToDegrees(pitch),
            RadiansToDegrees(yaw),
            RadiansToDegrees(roll)
        };
        ImGui::BeginDisabled();
        Dark::PropFloat3("Euler (deg)", eulerDeg, 0.5f);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Direction and color follow Sky / time of day.");
    }
    else if (world().get<ParticleEmitterComponent>(m_selected))
    {
        if (ImGui::Button("Open Material"))
            m_showMaterialEditor = true;
        ImGui::TextDisabled("Sprite albedo is on the Material panel. Emitter colors stay in Particle System.");
        if (auto* light = world().get<LocalLightComponent>(m_selected))
        {
            ImGui::Separator();
            ImGui::TextUnformatted("Nearby illumination");
            undo.field(*light, &LocalLightComponent::enabled, "Light Enabled", [](bool& v) { return Dark::PropCheckbox("Enabled", &v); });
            undo.field(*light, &LocalLightComponent::color, "Light Color", [&](Vector3f& v) {
                const bool changed = Dark::PropColor3("Light color", &v.x);
                if (changed)
                    mirrorLightColor(world(), m_selected);
                return changed;
            }, &mirrorLightColor);
            undo.field(*light, &LocalLightComponent::intensity, "Light Intensity", [](float& v) { return Dark::PropFloat("Intensity (cd)", &v, 10.0f, 0.0f, 50000.0f); });
            undo.field(*light, &LocalLightComponent::range, "Light Range", [](float& v) { return Dark::PropSlider("Range (m)", &v, 0.25f, 80.0f); });
            undo.field(*light, &LocalLightComponent::castShadow, "Light Shadow", [](bool& v) { return Dark::PropCheckbox("Cast shadow", &v); });
            ImGui::TextDisabled("Point light on this emitter. Lights the ground and nearby meshes.");
        }
    }
    else if (auto* light = world().get<LocalLightComponent>(m_selected))
    {
        ImGui::Separator();
        undo.field(*light, &LocalLightComponent::enabled, "Light Enabled", [](bool& v) { return Dark::PropCheckbox("Enabled", &v); });
        undo.field(*light, &LocalLightComponent::color, "Light Color", [&](Vector3f& v) {
            const bool changed = Dark::PropColor3("Color", &v.x);
            if (changed)
                mirrorLightColor(world(), m_selected);
            return changed;
        }, &mirrorLightColor);
        undo.field(*light, &LocalLightComponent::intensity, "Light Intensity", [](float& v) { return Dark::PropFloat("Intensity (cd)", &v, 10.0f, 0.0f, 50000.0f); });
        undo.field(*light, &LocalLightComponent::range, "Light Range", [](float& v) { return Dark::PropSlider("Range (m)", &v, 0.25f, 80.0f); });
        undo.field(*light, &LocalLightComponent::castShadow, "Light Shadow", [](bool& v) { return Dark::PropCheckbox("Cast shadow", &v); });
        if (light->type == LocalLightType::Spot)
        {
            // The sliders clamp each other. Both angles go in one command so undo restores the pre-drag cone.
            const float innerBefore = light->innerConeDeg;
            const float outerBefore = light->outerConeDeg;
            bool        coneEdited  = false;
            if (Dark::PropSlider("Inner (deg)", &light->innerConeDeg, 0.0f, 80.0f))
            {
                if (light->innerConeDeg > light->outerConeDeg)
                    light->outerConeDeg = light->innerConeDeg;
                coneEdited = true;
            }
            if (Dark::PropSlider("Outer (deg)", &light->outerConeDeg, 0.0f, 80.0f))
            {
                if (light->innerConeDeg > light->outerConeDeg)
                    light->innerConeDeg = light->outerConeDeg;
                coneEdited = true;
            }
            if (coneEdited)
            {
                undo.note(&LocalLightComponent::innerConeDeg, &LocalLightComponent::outerConeDeg, innerBefore, light->innerConeDeg,
                          outerBefore, light->outerConeDeg, "Spot Cone");
            }
            float pitch = 0.0f, yaw = 0.0f, roll = 0.0f;
            eulerXYZFromQuat(xf->rotation, pitch, yaw, roll);
            float eulerDeg[3] = {
                RadiansToDegrees(pitch),
                RadiansToDegrees(yaw),
                RadiansToDegrees(roll)
            };
            const Quaternion rotationBefore = xf->rotation;
            if (Dark::PropFloat3("Euler (deg)", eulerDeg, 0.5f))
            {
                xf->rotation = Quaternion::FromEulerXYZ(
                    DegreesToRadians(eulerDeg[0]),
                    DegreesToRadians(eulerDeg[1]),
                    DegreesToRadians(eulerDeg[2]));
                undo.note(&TransformComponent::rotation, rotationBefore, xf->rotation, "Rotate");
            }
            bool searchlight = sceneSearchlight(so->source);
            if (Dark::PropCheckbox("Searchlight", &searchlight))
                sceneSetLocalLightBool(so->source, "searchlight", searchlight);
            if (sceneSearchlight(so->source))
            {
                float sweep = sceneSweepDeg(so->source);
                if (Dark::PropSlider("Sweep (deg)", &sweep, 0.0f, 180.0f))
                    sceneSetLocalLightFloat(so->source, "sweep", sweep);
                ImGui::TextDisabled("Swings around this aim in Play and sounds the alarm when it lights the player.");
            }
            if (ImGui::Button("Aim down"))
            {
                const Quaternion aimBefore = xf->rotation;
                xf->rotation               = defaultSpotRotation();
                undo.note(&TransformComponent::rotation, aimBefore, xf->rotation, "Aim");
            }
            ImGui::SameLine();
            if (ImGui::Button("Aim at camera"))
            {
                Vector3f dir = m_camera.GetPosition() - xf->position;
                if (dir.MagnitudeSqrd() <= 1.0e-8f)
                    dir = m_camera.GetLook();
                else
                    dir.Normalize();
                const Vector3f up = (fabsf(dir.y) > 0.9f) ? Vector3f(Vector3f::X_AXIS) : Vector3f(Vector3f::Y_AXIS);
                const Quaternion aimBefore = xf->rotation;
                xf->rotation      = Quaternion::FromLookRotation(dir, up);
                undo.note(&TransformComponent::rotation, aimBefore, xf->rotation, "Aim");
            }
        }
        undo.field(*light, &LocalLightComponent::sourceRadius, "Light Source Radius", [](float& v) { return Dark::PropFloat("Source radius", &v, 0.005f, 0.0f, 2.0f); });
    }
    else if (sceneHasComponent(so->source, "Spawner"))
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Spawner");
        if (SpawnerComponent* spawner = world().get<SpawnerComponent>(m_selected))
        {
            SpawnerDesc& d = spawner->desc;
            Dark::PropCheckbox("Enabled", &d.enabled);
            int mode = static_cast<int>(d.mode);
            const char* modes[] = { "Maintain", "Waves" };
            if (Dark::PropCombo("Mode", &mode, modes, 2))
                d.mode = static_cast<SpawnerMode>(mode);
            struct UnitRow
            {
                std::string id;
                std::string label;
                bool        crow = false;
            };
            std::vector<UnitRow> units;
            for (const Archetype& archetype : archetypes())
            {
                if (!archetype.enabled)
                    continue;
                bool ai = false;
                bool crow = false;
                for (const ArchetypeBehavior& behavior : archetype.behaviors)
                {
                    if (behavior.name == "ai.crow")
                        crow = true;
                    if (behavior.name.rfind("ai.", 0) == 0)
                        ai = true;
                }
                if (!ai)
                    continue;
                UnitRow row;
                row.id    = archetype.name;
                row.label = archetype.editor.label.empty() ? archetype.name : archetype.editor.label;
                row.crow  = crow;
                units.push_back(std::move(row));
            }
            auto sameUnit = [](std::string_view stored, std::string_view name) {
                if (stored == name)
                    return true;
                const auto colon = name.rfind(':');
                const std::string_view bare = colon == std::string_view::npos ? name : name.substr(colon + 1);
                return stored == bare;
            };
            int unit = 0;
            bool found = false;
            for (int i = 0; i < static_cast<int>(units.size()); ++i)
            {
                if (sameUnit(d.unitArchetype, units[static_cast<size_t>(i)].id))
                {
                    unit = i;
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                UnitRow extra;
                extra.id    = d.unitArchetype.empty() ? std::string("hunter") : d.unitArchetype;
                extra.label = extra.id;
                extra.crow  = false;
                units.insert(units.begin(), std::move(extra));
                unit = 0;
            }
            std::vector<const char*> unitLabels;
            unitLabels.reserve(units.size());
            for (const UnitRow& row : units)
                unitLabels.push_back(row.label.c_str());
            if (!unitLabels.empty() && Dark::PropCombo("Unit", &unit, unitLabels.data(), static_cast<int>(unitLabels.size())))
            {
                if (unit >= 0 && unit < static_cast<int>(units.size()))
                    d.unitArchetype = units[static_cast<size_t>(unit)].id;
            }
            const bool crowUnit = unit >= 0 && unit < static_cast<int>(units.size()) && units[static_cast<size_t>(unit)].crow;
            if (crowUnit)
                ImGui::TextDisabled("Crows flock, perch in trees, or hop for food. A nearby hunter or the player makes them call and fly off.");
            int count = d.count;
            if (ImGui::SliderInt("Count", &count, 1, kSpawnerSlotCount))
                d.count = count;
            Dark::PropFloat("Radius (m)", &d.radius, 0.1f, 0.0f, 64.0f, "%.1f");
            if (d.mode == SpawnerMode::Maintain)
            {
                Dark::PropFloat("Respawn delay", &d.respawnDelay, 0.05f, 0.0f, 60.0f, "%.2f s");
                ImGui::TextDisabled("Keeps Count units alive. Each death waits, then a new unit appears inside the radius.");
            }
            else
            {
                int gate = static_cast<int>(d.gate);
                const char* gates[] = { "After time", "When cleared" };
                if (Dark::PropCombo("Next wave", &gate, gates, 2))
                    d.gate = static_cast<SpawnerWaveGate>(gate);
                if (d.gate == SpawnerWaveGate::Time)
                {
                    Dark::PropFloat("Wave interval", &d.waveInterval, 0.1f, 0.25f, 120.0f, "%.2f s");
                    ImGui::TextDisabled("Spawns Count units on the interval. Earlier units stay in the level.");
                }
                else
                {
                    ImGui::TextDisabled("Spawns Count units. The next wave starts when that wave is dead.");
                }
                ImGui::SliderInt("Max waves", &d.maxWaves, 0, 32);
                ImGui::TextDisabled("0 keeps spawning.");
            }
            int seed = static_cast<int>(d.seed > 1000000000u ? 1000000000u : d.seed);
            if (ImGui::DragInt("Seed", &seed, 1.0f, 1, 1000000000))
                d.seed = static_cast<uint32_t>(seed < 1 ? 1 : seed);
            clampSpawnerDesc(d);
            if (m_playMode)
            {
                int live = 0;
                for (int i = 0; i < d.count && i < kSpawnerSlotCount; ++i)
                {
                    if (spawner->runtime.slots[i].tracked)
                        ++live;
                }
                if (d.mode == SpawnerMode::Waves)
                    ImGui::Text("Live %d    waves %d", live, spawner->runtime.wavesSpawned);
                else
                    ImGui::Text("Live %d / %d", live, d.count);
            }
        }
        if (Dark::PropColor3("Tint", so->color))
        {
            if (AssetRef<Material> mat = ensureUniqueMeshMaterial(m_selected))
                mat->setBaseColor(so->color[0], so->color[1], so->color[2], mat->baseColor()[3]);
        }
        ImGui::TextDisabled("The cube is a marker. Radius is the spawn area, not the cube size.");
    }
    else if (sceneHasComponent(so->source, "Movie"))
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Movie");
        if (MovieCueComponent* cue = world().get<MovieCueComponent>(m_selected))
        {
            ImGui::BeginDisabled(m_playMode);
            if (cue->path.size() >= 260)
                ImGui::TextWrapped("%s", cue->path.c_str());
            else
            {
                char moviePath[260];
                std::snprintf(moviePath, sizeof(moviePath), "%s", cue->path.c_str());
                if (ImGui::InputText("Movie", moviePath, sizeof(moviePath)))
                    cue->path = moviePath;
            }
            Dark::PropFloat("Radius (m)", &cue->radius, 0.1f, 0.0f, 64.0f);
            Dark::PropCheckbox("Loop", &cue->loop);
            ImGui::EndDisabled();
            ImGui::TextDisabled("Fires once when the possessed pawn's XZ enters the radius during play. Fullscreen cutscene. The marker is not the screen.");
        }
    }
    else if (sceneHasComponent(so->source, "Water"))
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Water body");
        const Vector3f waterScaleBefore = xf->scale;
        float width = xf->scale.x;
        float depth = xf->scale.z;
        if (Dark::PropFloat("Width (m)", &width, 0.5f, 4.0f, 1024.0f, "%.1f"))
        {
            xf->scale.x = Max(4.0f, width);
            undo.note(&TransformComponent::scale, waterScaleBefore, xf->scale, "Scale");
        }
        if (Dark::PropFloat("Depth (m)", &depth, 0.5f, 4.0f, 1024.0f, "%.1f"))
        {
            xf->scale.z = Max(4.0f, depth);
            undo.note(&TransformComponent::scale, waterScaleBefore, xf->scale, "Scale");
        }
        ImGui::TextDisabled("Y is this lake's surface. Each water object is its own body.");
    }
    else if (sceneHasComponent(so->source, "Stream"))
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Stream");
        if (StreamComponent* stream = world().get<StreamComponent>(m_selected))
        {
            float width = stream->width;
            if (Dark::PropFloat("Width (m)", &width, 0.1f, 1.5f, 12.0f, "%.1f"))
                stream->width = Clamp(width, 1.5f, 12.0f);
            Dark::PropSlider("Flow", &stream->flowSpeed, 0.0f, 6.0f, "%.2f m/s");
            if (ImGui::Button("Follow downhill") && !stream->points.empty() && m_haveTerrain && m_sceneWorld.terrain.coarse().valid())
            {
                const float lake = m_sceneWorld.water.chunksX() > 0 ? m_sceneWorld.water.params().waterLevel : m_sceneWorld.terrainSeaLevel;
                std::vector<Vector2f> walked;
                std::string reason;
                if (followDownhill(m_sceneWorld.terrain.coarse(), stream->points.front(), lake, walked, &reason))
                {
                    stream->points = std::move(walked);
                    stream->snapToPoints = true;
                }
                stream->stopReason = reason;
            }
            if (!stream->stopReason.empty())
                ImGui::TextDisabled("%s", stream->stopReason.c_str());
            ImGui::TextDisabled("%d points", static_cast<int>(stream->points.size()));
        }
    }
    else if (sceneHasComponent(so->source, "CloudVolume"))
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Cloud volume");
        if (CloudVolumeComponent* cloud = world().get<CloudVolumeComponent>(m_selected))
        {
            CloudVolumeDesc& d = cloud->desc;
            Dark::PropCheckbox("Enabled", &d.enabled);
            int shape = (d.shape == CloudShape::Box) ? 0 : 1;
            const char* shapes[] = { "Box", "Ellipsoid" };
            if (Dark::PropCombo("Shape", &shape, shapes, 2))
                d.shape = (shape == 0) ? CloudShape::Box : CloudShape::Ellipsoid;
            const Vector3f sizeBefore = xf->scale;
            float size[3] = { xf->scale.x, xf->scale.y, xf->scale.z };
            if (Dark::PropFloat3("Size (m)", size, 0.5f, 4.0f, 2048.0f, "%.1f"))
            {
                xf->scale.x = Max(4.0f, size[0]);
                xf->scale.y = Max(4.0f, size[1]);
                xf->scale.z = Max(4.0f, size[2]);
                undo.note(&TransformComponent::scale, sizeBefore, xf->scale, "Scale");
            }
            ImGui::TextDisabled("Width, height, depth of the volume. Position is the center.");
            Dark::PropSlider("Density", &d.density, 0.0f, 4.0f, "%.2f");
            Dark::PropSlider("Coverage", &d.coverage, 0.0f, 1.0f, "%.2f");
            Dark::PropSlider("Softness", &d.softness, 0.02f, 1.0f, "%.2f");
            Dark::PropColor3("Albedo", &d.albedo.x);
            Dark::PropSlider("Absorption", &d.absorption, 0.0f, 4.0f, "%.2f");
            Dark::PropSlider("Scattering", &d.scattering, 0.0f, 4.0f, "%.2f");
            Dark::PropSlider("Anisotropy", &d.anisotropy, -0.85f, 0.85f, "%.2f");
            Dark::PropSlider("Silver lining", &d.silverLining, 0.0f, 3.0f, "%.2f");
            Dark::PropSlider("Noise scale", &d.noiseScale, 0.01f, 0.25f, "%.3f");
            Dark::PropSlider("Detail scale", &d.detailScale, 1.0f, 8.0f, "%.2f");
            Dark::PropSlider("Detail strength", &d.detailStrength, 0.0f, 1.0f, "%.2f");
            Dark::PropSlider("Height falloff", &d.heightFalloff, 0.0f, 1.0f, "%.2f");
            Dark::PropSlider("Wind speed", &d.windSpeed, 0.0f, 8.0f, "%.2f");
            Dark::PropFloat3("Wind dir", &d.windDir.x, 0.01f);
        }
    }
    else if (!editorPawn(so->source) && !sceneHasBehavior(so->source, "model"))
    {
        if (Dark::PropColor3("Tint", so->color))
        {
            if (AssetRef<Material> mat = ensureUniqueMeshMaterial(m_selected))
                mat->setBaseColor(so->color[0], so->color[1], so->color[2], mat->baseColor()[3]);
        }
        if (auto* mc = world().get<MeshComponent>(m_selected))
            undo.field(*mc, &MeshComponent::emissive, "Emissive", [](float& v) { return Dark::PropSlider("Emissive", &v, 0.0f, 1.0f); });
        if (world().get<MeshComponent>(m_selected) && ImGui::Button("Open Material"))
            m_showMaterialEditor = true;
    }

    drawPhysicsInspector(m_selected);

    if (envLight)
    {
        ImGui::BeginDisabled();
        ImGui::Button(ICON_FA_TRASH "  Delete");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("Ambient and directional lights are part of the scene");
        ImGui::EndDisabled();
    }
    else if (ImGui::Button(ICON_FA_TRASH "  Delete"))
        deleteSelected();
    ImGui::EndDisabled();

    ImGui::End();
}

void EditorApp::onUpdate(float dt)
{
    m_rml.update(renderer(), input(), m_imgui.isReady() && m_imgui.wantCaptureMouse(),
        m_imgui.isReady() && m_imgui.wantCaptureKeyboard(), dt);
    pollSceneOpen();
    m_movie.tick(dt);
    if (m_playMode)
        tickMovieCues(world(), m_movie, m_playPlayer);
    if (m_movie.takeBeganBlocking())
    {
        audio().stopMusic();
        audio().stopClipVoices();
    }

    const float wallDt = dt;
    const NetRole role = network().role();
    if (role == NetRole::Joining && m_lastNetRole != NetRole::Joining)
        discardLocalSceneForJoin();
    m_lastNetRole = role;

    handleEditorCommands(wallDt);
    const bool talkHold = m_playMode && (m_dialogue.locksWorld() || m_movie.blocksWorld());
    const bool stepThrough = m_play.simStepPending() && !talkHold;
    const bool pauseHeld = m_playMode && m_play.simPaused() && !stepThrough;
    const float simDt = (m_playMode && !pauseHeld) ? m_play.scaleDt(wallDt) : 0.0f;
    const float clockDt = m_playMode ? simDt : wallDt;

    if (!pauseHeld)
    {
        m_sceneWorld.cloudTime += clockDt;
        m_sceneWorld.env.tick(clockDt);
        applySkyToLights();
    }
    if (m_playMode)
    {
        if (!m_playPlayer.valid() || !world().alive(m_playPlayer))
            setPlayMode(false);
        else
        {
            const bool uiKeys = (m_imgui.isReady() && m_imgui.wantCaptureKeyboard()) || m_rml.capturesInput() || m_rml.ateCancel();
            if (!uiKeys && input().actionPressed("camouflage"))
            {
                m_vision.camouflage = !m_vision.camouflage;
                DE_LOG_INFO("Editor: camouflage = {}", m_vision.camouflage);
            }
            if (m_playHooks.tickExtras)
                m_playHooks.tickExtras(m_playHooks.user, simDt);
            if (!talkHold && !pauseHeld)
            {
                bindPlayFeedback();
                tickPlayMuzzle(m_play.feedback(), simDt);
                m_play.tickSimulation(simDt);
                m_play.feedback().blood.update(simDt);
                m_play.consumeSimStep();
            }
            if (!m_movie.blocksWorld() && !pauseHeld)
                m_dialogue.tick(simDt);
            m_save.service(world());
            if (!pauseHeld && m_defenseTextLeft > 0.0f)
            {
                m_defenseTextLeft -= simDt;
                if (m_defenseTextLeft < 0.0f)
                    m_defenseTextLeft = 0.0f;
            }
            if (!pauseHeld && !m_questBanners.empty())
            {
                m_questBanners.front().timeLeft -= simDt;
                if (m_questBanners.front().timeLeft <= 0.0f)
                    m_questBanners.erase(m_questBanners.begin());
            }
        }
    }
    else
    {
        updateCamera(wallDt);
        syncEditPhysics();
    }
    const bool movieHolds = m_playMode && m_movie.blocksWorld();
    const bool worldHeld = pauseHeld && m_playMode;
    window().setCursorCaptured(m_playMode && window().isFocused() && !m_lootTarget.valid() && !m_showUpgrades && !movieHolds && !worldHeld);
    if (!movieHolds && !worldHeld)
        m_sceneWorld.water.tick(clockDt);
    const bool terrainChanged = m_terrainHeightDirty;
    syncTerrainLod();
    syncPlacedWater(terrainChanged);
    refreshWalkOverlay(wallDt);
    if (!movieHolds && !worldHeld)
        updateEditorGrass(clockDt);
    else if (worldHeld)
        m_sceneWorld.leafRustle.stopAll(audio());

    if (!movieHolds && !worldHeld)
    {
        const Entity selected = m_selected;
        world().each<AnimGraphComponent>([&](Entity e, AnimGraphComponent& ag) {
            const EditorObjectComponent* so = world().get<EditorObjectComponent>(e);
            const bool pawn = so && editorPawn(so->source);
            if (pawn && !m_playMode)
            {
                ag.graph.setPreviewPaused(true);
                return;
            }
            if (!pawn && selected.valid() && e.id() == selected.id())
                m_animPanel.applyPlayback(ag.graph);
            else
            {
                ag.graph.setPreviewPaused(false);
                ag.graph.setPreviewSpeedScale(1.0f);
            }
        });
        if (!(m_playMode && m_dialogue.locksWorld()))
            tickAnimGraphs(world(), assets(), clockDt);
        if (m_playMode)
            m_play.tickHeldItems();
    }

    if (!movieHolds && !worldHeld)
    {
        m_gpuParticles.applyIntegratorFallback(world(), renderer().debugState().gpuParticles);
        tickParticleEmitters(world(), clockDt);
        m_gpuParticles.prepare(world(), clockDt);
    }

    setViewAudioListener(audio(), m_camera, &world(), m_playPlayer, m_playMode && skillCatalog().enabled());
    if (!worldHeld)
        m_scene.tickDecals(world(), clockDt, &healthDecalLife());
    audio().setWorldHeld(m_playMode && m_play.simPaused());
}
