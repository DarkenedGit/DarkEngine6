#pragma once

#include "Audio/SoundClip.h"
#include "ECS/Entity.h"
#include "Gameplay/Platform.h"
#include "Math/AABox2f.h"
#include "Math/MathDefines.h"
#include "Math/Quaternion.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Scene/Scene2DScroll.h"

#include <box2d/box2d.h>

#include <cstdint>
#include <vector>

namespace Dark
{

    class AssetPinTable;
    class NetworkSystem;
    class World;
    struct SceneFileData;

    namespace Audio
    {
        class AudioSystem;
    }

    struct Sandbox2DPlayer
    {
        Math::Vector2f pos;
        Math::Vector2f vel;
        Math::Vector2f half{ 0.38f, 0.68f };
        bool           grounded    = false;
        float          facing      = 1.0f;
        float          coyote      = 0.0f;
        float          jumpBuffer  = 0.0f;
        bool           wasGrounded = false;
    };

    // The gameplay platform component must not carry a Box2D id.
    struct Sandbox2DPlatform : Platform
    {
        b2BodyId body = b2_nullBodyId;
    };

    // Owns the Box2D world. Copy would alias that world and destroy it twice.
    struct Sandbox2DSim
    {
        Sandbox2DPlayer                player;
        std::vector<Sandbox2DPlatform> platforms;
        Math::Vector2f                 spawn{ 3.0f, 3.5f };
        Math::Vector2f                 worldMin{ 0.0f, 0.0f };
        Math::Vector2f                 worldMax{ 96.0f, 22.0f };
        Scene2DScrollDesc              scroll;
        uint32_t                       score      = 0;
        b2WorldId                      physWorld  = b2_nullWorldId;
        b2BodyId                       playerBody = b2_nullBodyId;
        b2ShapeId                      playerShape = b2_nullShapeId;
        float                          physAccum  = 0.0f;

        Sandbox2DSim() = default;
        ~Sandbox2DSim();
        Sandbox2DSim(const Sandbox2DSim&)            = delete;
        Sandbox2DSim& operator=(const Sandbox2DSim&) = delete;
        Sandbox2DSim(Sandbox2DSim&&)                 = delete;
        Sandbox2DSim& operator=(Sandbox2DSim&&)      = delete;
    };

    // One channel for what the host sampled this frame. A null network skips replication.
    struct Sandbox2DTickIn
    {
        float                      move  = 0.0f;
        float                      moveY = 0.0f;
        bool                       jump  = false;
        Audio::AudioSystem*        audio = nullptr;
        AssetRef<Audio::SoundClip> jumpClip;
        AssetRef<Audio::SoundClip> coinClip;
        AssetRef<Audio::SoundClip> resetClip;
        NetworkSystem*             network   = nullptr;
        Entity                     localPawn{};
        std::vector<Entity>        remotePawns;
    };

    // False when the mode is not Scene2D or the scene has no platforms. Does not build bodies.
    bool sandbox2dApplyLevel(Sandbox2DSim& sim, World& world, NetworkSystem& network, AssetPinTable& pins, const SceneFileData& data);
    bool sandbox2dCreatePhysics(Sandbox2DSim& sim);
    void sandbox2dClearLevel(Sandbox2DSim& sim, World& world, NetworkSystem& network, AssetPinTable& pins);
    // True when the pawn fell and was teleported to the spawn, so the host can restart idle before the jump clip.
    bool sandbox2dTick(Sandbox2DSim& sim, World& world, float dt, const Sandbox2DTickIn& in);
    void sandbox2dBuildLevel(Sandbox2DSim& sim, World& world, NetworkSystem& network, AssetPinTable& pins);
    // Null network skips the pawn transform write.
    void sandbox2dResetPlayer(Sandbox2DSim& sim, World& world, NetworkSystem* network, Entity localPawn);
    // Keeps the pawn inside the camera. Used after the forward-scroll camera advances.
    void sandbox2dKeepPlayerInView(Sandbox2DSim& sim, World& world, NetworkSystem* network, Entity localPawn, const Math::Vector2f& cam, float halfW, float halfH);
    void sandbox2dDestroyPhysics(Sandbox2DSim& sim);
    void sandbox2dAddPlatformBody(Sandbox2DSim& sim, Sandbox2DPlatform& platform);
    void sandbox2dDestroyPlatformBody(Sandbox2DSim& sim, Sandbox2DPlatform& platform);

    inline Math::AABox2f playerBounds(const Math::Vector2f& pos, const Math::Vector2f& half)
    {
        return Math::AABox2f::FromCenterExtents(pos, half);
    }

    inline Math::Quaternion rotationFromFacing(float facing)
    {
        return Math::Quaternion::FromAxisAngle(Math::Vector3f::Y_AXIS, facing < 0.0f ? Math::Pi : 0.0f);
    }

} // namespace Dark
