#pragma once

#include "ECS/Entity.h"
#include "Math/Matrix4f.h"
#include "Math/Vector3f.h"
#include "Network/Replication.h"
#include "Physics/PhysicsIds.h"
#include "Terrain/FoliageFile.h"
#include "Terrain/TerrainGround.h"

#include <vector>

namespace Dark
{

    class AiSystem;
    class AssetManager;
    class AssetPinTable;
    class Camera3D;
    class GuardVoice;
    class Input;
    class Renderer;
    class SceneRenderer;
    class World;

    struct CrowModels;
    struct EchoChirpSettings;
    struct PlayFeedback;
    struct PlayHost;
    struct PlayInteractPick;
    struct QuestNoteEvent;
    struct SpawnerRequest;

    namespace Audio
    {
        class AudioSystem;
    }

    namespace Math
    {
        class AABox3f;
        class Sphere3f;
    }

    namespace Physics
    {
        class PhysicsWorld;
        struct FoliageCollisionSet;
    }

    namespace Terrain
    {
        class TerrainGrid;
    }

    struct SandboxPlayState
    {
        bool           camouflage    = false;
        bool           nightSightOn  = false;
        float          nightSight    = 0.0f;
        bool           infraredOn    = false;
        float          infrared      = 0.0f;
        bool           ultravioletOn = false;
        float          ultraviolet   = 0.0f;
        bool           echoOn        = false;
        float          echo          = 0.0f;
        float          echoChirpAge  = 0.0f;
        bool           echoCapture   = false;
        bool           echoHaveChirp = false;
        Math::Matrix4f echoChirpViewProj{};
        Math::Vector3f echoChirpPos{ 0.0f, 0.0f, 0.0f };
    };

    // dt is scaled sim time. Zero holds the blends. A null chirp does not fire a capture.
    void sandboxTickVision(SandboxPlayState& state, Input& input, bool uiKeys, bool playerAlive, float dt, const EchoChirpSettings* chirp);

    // Picture flags only. Does not clear camouflage.
    void sandboxClearVisionOnRespawn(SandboxPlayState& state);

    // Pointers are not owned.
    struct SandboxPlayServices
    {
        World*                                  world     = nullptr;
        Renderer*                               renderer  = nullptr;
        SceneRenderer*                          scene     = nullptr;
        AssetManager*                           assets    = nullptr;
        AssetPinTable*                          pins      = nullptr;
        Audio::AudioSystem*                     audio     = nullptr;
        Physics::PhysicsWorld*                  physics   = nullptr;
        AiSystem*                               ai        = nullptr;
        Camera3D*                               camera    = nullptr;
        Input*                                  input     = nullptr;
        Terrain::TerrainGrid*                   terrain   = nullptr;
        const Terrain::TerrainGround*           ground    = nullptr;
        Physics::PhysicsBodyId                  groundBody{};
        GuardVoice*                             guardVoice        = nullptr;
        CrowModels*                             crows             = nullptr;
        Physics::FoliageCollisionSet*           foliageCollision  = nullptr;
        const std::vector<Terrain::FoliageRecord>* foliage        = nullptr;

        Entity player{};
        Entity shield{};
        Entity cameraEntity{};
        Entity muzzle{};
        Entity session{};

        float          waterLevel   = -1.0e9f;
        float          sunElevation = 0.0f;
        Math::Vector3f sunDir{ 0.0f, 1.0f, 0.0f };
        float          cloudTime = 0.0f;
        float*                   groundProbeY = nullptr;
        Physics::PhysicsBodyId*  groundIgnore = nullptr;
        bool                     camouflage   = false;
        bool                     uiKeys            = false;
        bool                     applyMouseLook    = false;
        bool                     uiMouse           = false;
        bool                     allowMouseButtons = false;
        bool                     chaseReady        = false;
        bool                     simAuthority      = true;
        const Entity*            otherPlayers      = nullptr;
        int                      otherPlayerCount  = 0;

        const Math::AABox3f*  cubes       = nullptr;
        int                   cubeCount   = 0;
        const Math::Sphere3f* spheres     = nullptr;
        int                   sphereCount = 0;
        const Entity* cubeEntities      = nullptr;
        int           cubeEntityCount   = 0;
        const Entity* sphereEntities    = nullptr;
        int           sphereEntityCount = 0;

        void (*preparePlayer)(void* user)                                          = nullptr;
        void (*stepPhysics)(void* user, float dt)                                  = nullptr;
        void (*onQuestNote)(void* user, const QuestNoteEvent& note)                = nullptr;
        void (*onDefenseText)(void* user, bool parried)                            = nullptr;
        bool (*onRemoteAttack)(void* user, Entity target, const NetAttackRequest& request) = nullptr;
        void (*onActorHit)(void* user, Entity target, Entity source, const NetHitEvent& hit) = nullptr;
        void (*onPawnVital)(void* user, Entity pawn, float hp) = nullptr;
        void (*onLoot)(void* user, Entity loot)                                    = nullptr;
        bool (*onUse)(void* user, const PlayInteractPick& pick)                    = nullptr; // Not copied onto PlayHost.
        Entity (*spawnUnit)(void* user, Entity spawner, const SpawnerRequest& req) = nullptr;
        float (*heightAt)(void* user, float x, float z)                            = nullptr;
        Terrain::GroundContact (*groundContact)(void* user, float x, float z)      = nullptr;
        void*         user     = nullptr;
        PlayFeedback* feedback = nullptr;
    };

    // False, and host unchanged, when services.world is null.
    bool sandboxFillPlayHost(const SandboxPlayServices& services, PlayHost& host);

} // namespace Dark
