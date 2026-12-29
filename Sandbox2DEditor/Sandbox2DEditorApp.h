#pragma once

#include "Assets/AssetHandle.h"
#include "Audio/SoundClip.h"
#include "Core/Application.h"
#include "Render/LineMesh.h"
#include "Render/LinePipeline.h"
#include "Render/Mesh.h"
#include "Render/Texture2D.h"
#include "EditorCore/Drag2D.h"
#include "EditorCore/Grid2D.h"
#include "EditorCore/UndoStack.h"
#include "Sandbox2DEditor/Sandbox2DInspectors.h"
#include "Scene/SceneTypes.h"
#include "Sprite/Camera2D.h"
#include "Sprite/SpriteAnimator.h"
#include "Sprite/SpritePipeline.h"
#include "Sprite/SpriteSheet.h"
#include "Ui/ImGuiHost.h"

#include <filesystem>
#include <memory>
#include <vector>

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
    void rebuildGridIfNeeded();
    void drawWorld(ID3D12GraphicsCommandList* cmd);
    void drawUi();
    void updatePlacePreview();
    void drawPlaceDropTarget();
    bool placeArchetype(const char* archetype, const Dark::Math::Vector2f& worldPos);
    Dark::Math::Vector2f cursorWorld();
    Dark::Math::Vector2f snapWorld(const Dark::Math::Vector2f& pos) const;
    bool viewportDropAllowed() const;
    void beginGesture();
    void commitGesture(const char* label);
    void cancelGesture();
    bool undoEdit();
    bool redoEdit();
    void clearHistory();
    void clampSelection();

    void drawSprite(
        ID3D12GraphicsCommandList* cmd,
        const Dark::Texture2D& texture,
        const Dark::Math::Vector2f& pos,
        const Dark::Math::Vector2f& size,
        float z,
        float tintR,
        float tintG,
        float tintB,
        float tintA,
        float uvScaleX = 1.0f,
        float uvScaleY = 1.0f,
        float flipX    = 1.0f,
        float uvOffX   = 0.0f,
        float uvOffY   = 0.0f);
    void drawPawnSprite(ID3D12GraphicsCommandList* cmd, const Dark::Math::Vector2f& pos, float facing, float alpha = 1.0f);
    void drawSceneObject(ID3D12GraphicsCommandList* cmd, const Dark::SceneObjectData& object, float alpha = 1.0f);
    void updatePlayerAnim(float dt);
    bool loadEditorSprites();

    Dark::Camera2D       m_camera;
    Dark::Math::Vector2f m_editCamPos{};
    float                m_scrollAxisPos = 0.0f;
    float                m_editCamZoom        = 1.0f;
    float                m_editCamOrthoHeight = 12.0f;
    bool                 m_editCamSaved       = false;
    Dark::SpritePipeline m_spritePipe;
    Dark::LinePipeline   m_linePipe;
    Dark::Mesh           m_quad;
    Dark::LineMesh       m_boxOutline;
    Dark::LineMesh       m_gridMinor;
    Dark::LineMesh       m_gridMajor;
    Dark::Texture2D      m_texWhite;
    Dark::Texture2D      m_texPlatform;
    Dark::Texture2D      m_texCoin;
    Dark::Texture2D      m_texHillFar;
    Dark::Texture2D      m_texHillMid;
    std::vector<Dark::SpriteSheet> m_playerSheets;
    Dark::SpriteSheet              m_playerSheet;
    Dark::SpriteAnimator           m_playerAnim;

    std::unique_ptr<Dark::Sandbox2DSim>   m_sim;
    std::unique_ptr<Dark::EditorRegistry> m_registry;
    Dark::Sandbox2DInspectTarget          m_inspectTarget;
    Dark::SceneFileData                   m_doc;
    std::filesystem::path                 m_path;
    ImGuiHost                             m_imgui;
    Dark::UndoStack                       m_undo;
    Dark::SceneFileData                   m_gestureBefore;
    int                                   m_gestureSelected = -1;
    bool                                  m_gestureOpen     = false;

    Dark::AssetRef<Dark::Audio::SoundClip> m_sfxJump;
    Dark::AssetRef<Dark::Audio::SoundClip> m_sfxCoin;
    Dark::AssetRef<Dark::Audio::SoundClip> m_sfxReset;

    int  m_selected  = -1;
    bool m_playing   = false;
    bool m_dragging  = false;
    bool m_showCollision = false;
    bool m_showGrid      = true;
    bool m_snapToGrid    = true;
    float m_gridSize     = 1.0f;
    Dark::Drag2D     m_drag;
    Dark::Grid2DCache m_gridCache;
    char m_placePreview[32]{};
};
