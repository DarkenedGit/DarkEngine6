#pragma once

#include "Assets/AssetHandle.h"
#include "Audio/SoundClip.h"
#include "Core/Application.h"
#include "Render/LineMesh.h"
#include "Render/LinePipeline.h"
#include "Render/Mesh.h"
#include "Render/Texture2D.h"
#include "Sandbox2DEditor/Sandbox2DInspectors.h"
#include "Sprite/Camera2D.h"
#include "Sprite/SpritePipeline.h"
#include "Ui/ImGuiHost.h"

#include <filesystem>
#include <memory>

namespace Dark
{
    class EditorRegistry;
    struct Sandbox2DSim;
}

using namespace Dark;

class Sandbox2DEditorApp : public Application
{
public:
    explicit Sandbox2DEditorApp(const Dark::AppConfig& config);
    ~Sandbox2DEditorApp() override;

    void onInit() override;
    void onUpdate(float dt) override;
    void onRender() override;
    void onShutdown() override;

private:
    void registerActions();
    void newDocument();
    bool loadDocument(const std::filesystem::path& path);
    bool saveDocument(const std::filesystem::path& path);
    void startPlay();
    void stopPlay();
    void updateCamera(float dt);
    void editViewport();
    void drawWorld(ID3D12GraphicsCommandList* cmd);
    void drawUi();

    void drawSprite(
        ID3D12GraphicsCommandList* cmd,
        const Dark::Math::Vector2f& pos,
        const Dark::Math::Vector2f& size,
        float z,
        float tintR,
        float tintG,
        float tintB,
        float tintA);

    Dark::Camera2D       m_camera;
    Dark::SpritePipeline m_spritePipe;
    Dark::LinePipeline   m_linePipe;
    Dark::Mesh           m_quad;
    Dark::LineMesh       m_boxOutline;
    Dark::Texture2D      m_texWhite;

    std::unique_ptr<Dark::Sandbox2DSim>   m_sim;
    std::unique_ptr<Dark::EditorRegistry> m_registry;
    Dark::Sandbox2DInspectTarget          m_inspectTarget;
    Dark::SceneFileData                   m_doc;
    std::filesystem::path                 m_path;
    ImGuiHost                             m_imgui;

    Dark::AssetRef<Dark::Audio::SoundClip> m_sfxJump;
    Dark::AssetRef<Dark::Audio::SoundClip> m_sfxCoin;
    Dark::AssetRef<Dark::Audio::SoundClip> m_sfxReset;

    int  m_selected  = -1;
    bool m_playing   = false;
    bool m_dragging  = false;
    bool m_showCollision = false;
};
