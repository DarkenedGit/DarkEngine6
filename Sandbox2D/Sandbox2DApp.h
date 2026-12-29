#pragma once

#include "Core/Application.h"
#include "Render/Mesh.h"
#include "Render/LineMesh.h"
#include "Network/Replication.h"
#include "Sprite/Camera2D.h"
#include "Sprite/SpritePipeline.h"
#include "Render/LinePipeline.h"
#include "Render/Texture2D.h"
#include "Sprite/SpriteAnimator.h"
#include "Sprite/SpriteSheet.h"
#include "Math/Vector2f.h"
#include "Audio/SoundClip.h"
#include "Ui/MainMenu.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace Dark
{
    struct Sandbox2DSim;
}

using namespace Dark;

class Sandbox2DApp : public Application
{
public:
    explicit Sandbox2DApp(const AppConfig& config);
    ~Sandbox2DApp() override;

    void onInit() override;
    void onUpdate(float dt) override;
    void onRender() override;
    void onShutdown() override;

private:
    struct RemotePawn
    {
        Entity entity{};
        uint32_t     colorRgba8 = 0xFFFFFFFFu;
    };

    void registerActions();
    void populateMainMenu();
    bool tryLoadLevel(const std::filesystem::path& path);
    void clearLevel();
    void enterScene(const Dark::MainMenuEntry& entry);
    void finishEnteredLevel(const Dark::MainMenuEntry& entry, bool loaded);
    void pollPendingLevel();
    void startDefaultScene();
    void resetPlayer();
    void updatePlayer(float dt);
    void updateCamera(float dt);

    void handleNetHotkeys();
    void applyNetRole();
    void registerLevelEntities();
    void createLocalPlayerEntity();
    void unregisterIdleReplicas();
    void restoreLocalLevel();
    void spawnOwnedPawn(ClientId owner, float offsetX);
    Entity findPawn(ClientId owner);
    bool ensureClientPhysics();
    uint32_t coinCount();

    void drawSprite(
        ID3D12GraphicsCommandList* cmd,
        const Texture2D& texture,
        const Math::Vector2f& pos,
        const Math::Vector2f& size,
        float z,
        float tintR,
        float tintG,
        float tintB,
        float tintA,
        float uvScaleX,
        float uvScaleY,
        float flipX = 1.0f,
        float uvOffX = 0.0f,
        float uvOffY = 0.0f);

    void drawPawnSprite(
        ID3D12GraphicsCommandList* cmd,
        const Math::Vector2f& pos,
        float facing,
        float tintR,
        float tintG,
        float tintB);

    void updatePlayerAnim(float dt);

    static bool onNetSpawn(World& world, Entity e, NetPrefab prefab, uint16_t archetypeIndex, const TransformComponent& xf, uint32_t colorRgba8, void* user);
    static void onNetDespawn(World& world, Entity e, NetId id, void* user);
    static void onNetPeer(const NetPeerInfo& info, NetPeerEvent event, void* user);

    Camera2D        m_camera;
    SpritePipeline  m_spritePipe;
    LinePipeline    m_linePipe;
    Mesh            m_quad;
    LineMesh        m_boxOutline;

    std::vector<SpriteSheet> m_playerSheets;
    SpriteSheet              m_playerSheet;
    SpriteAnimator           m_playerAnim;

    Texture2D m_texPlatform;
    Texture2D m_texCoin;
    Texture2D m_texHillFar;
    Texture2D m_texHillMid;
    Texture2D m_texWhite;

    std::unique_ptr<Sandbox2DSim> m_sim;
    Entity          m_playerEntity{};
    std::vector<RemotePawn> m_remotePawns;
    bool                  m_showCollision = false;
    bool                  m_levelReady    = false;
    bool                  m_levelLoadPending = false;
    uint64_t              m_levelGeneration = 0;
    uint64_t              m_levelLoadGeneration = 0;
    Dark::MainMenuEntry   m_pendingEntry{};
    NetRole         m_netRole       = NetRole::Idle;
    Dark::MainMenu        m_menu;
    std::filesystem::path m_loadedScenePath;

    Math::Vector2f m_worldMin{ 0.0f, 0.0f };
    Math::Vector2f m_worldMax{ 96.0f, 22.0f };
    float          m_scrollAxisPos = 0.0f;

    std::shared_ptr<Audio::SoundClip> m_sfxJump;
    std::shared_ptr<Audio::SoundClip> m_sfxCoin;
    std::shared_ptr<Audio::SoundClip> m_sfxReset;
};
