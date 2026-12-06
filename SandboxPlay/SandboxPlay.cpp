#include "SandboxPlay/SandboxPlay.h"

#include "Play/PlayFeedback.h"
#include "Play/PlaySession.h"

#include "Core/Log.h"
#include "Game/EchoChirpFile.h"
#include "Input/Input.h"
#include "Math/MathHelper.h"

namespace Dark
{

    namespace
    {
        constexpr float kNightSightBlendSeconds  = 0.5f;
        constexpr float kInfraredBlendSeconds    = 0.5f;
        constexpr float kUltravioletBlendSeconds = 0.5f;
        constexpr float kEchoBlendSeconds        = 0.5f;
    } // namespace

    void sandboxTickVision(SandboxPlayState& state, Input& input, bool uiKeys, bool playerAlive, float dt, const EchoChirpSettings* chirp)
    {
        if (!uiKeys && playerAlive && input.actionPressed("night_sight"))
        {
            state.nightSightOn = !state.nightSightOn;
            DE_LOG_INFO("Sandbox: night sight = {}", state.nightSightOn);
        }
        if (!uiKeys && playerAlive && input.actionPressed("infrared"))
        {
            state.infraredOn = !state.infraredOn;
            DE_LOG_INFO("Sandbox: infrared = {}", state.infraredOn);
            if (state.infraredOn)
            {
                state.ultravioletOn = false;
                state.ultraviolet   = 0.0f;
                state.echoOn        = false;
                state.echo          = 0.0f;
                state.echoHaveChirp = false;
                state.echoCapture   = false;
            }
        }
        if (!uiKeys && playerAlive && input.actionPressed("ultraviolet"))
        {
            state.ultravioletOn = !state.ultravioletOn;
            DE_LOG_INFO("Sandbox: ultraviolet = {}", state.ultravioletOn);
            if (state.ultravioletOn)
            {
                state.infraredOn    = false;
                state.infrared      = 0.0f;
                state.echoOn        = false;
                state.echo          = 0.0f;
                state.echoHaveChirp = false;
                state.echoCapture   = false;
            }
        }
        if (!uiKeys && playerAlive && input.actionPressed("echolocation"))
        {
            state.echoOn = !state.echoOn;
            DE_LOG_INFO("Sandbox: echolocation = {}", state.echoOn);
            if (state.echoOn)
            {
                state.infraredOn    = false;
                state.infrared      = 0.0f;
                state.ultravioletOn = false;
                state.ultraviolet   = 0.0f;
                state.echoHaveChirp = false;
                state.echoCapture   = true;
                state.echoChirpAge  = 0.0f;
            }
        }
        if (!playerAlive)
        {
            state.nightSightOn  = false;
            state.nightSight    = 0.0f;
            state.infraredOn    = false;
            state.infrared      = 0.0f;
            state.ultravioletOn = false;
            state.ultraviolet   = 0.0f;
            state.echoOn        = false;
            state.echo          = 0.0f;
            state.echoHaveChirp = false;
            state.echoCapture   = false;
        }
        else
        {
            const float target = state.nightSightOn ? 1.0f : 0.0f;
            const float step   = dt > 0.0f ? dt / kNightSightBlendSeconds : 0.0f;
            if (state.nightSight < target)
                state.nightSight = Math::Min(target, state.nightSight + step);
            else
                state.nightSight = Math::Max(target, state.nightSight - step);

            const float heatTarget = state.infraredOn ? 1.0f : 0.0f;
            const float heatStep   = dt > 0.0f ? dt / kInfraredBlendSeconds : 0.0f;
            if (state.infrared < heatTarget)
                state.infrared = Math::Min(heatTarget, state.infrared + heatStep);
            else
                state.infrared = Math::Max(heatTarget, state.infrared - heatStep);

            const float uvTarget = state.ultravioletOn ? 1.0f : 0.0f;
            const float uvStep   = dt > 0.0f ? dt / kUltravioletBlendSeconds : 0.0f;
            if (state.ultraviolet < uvTarget)
                state.ultraviolet = Math::Min(uvTarget, state.ultraviolet + uvStep);
            else
                state.ultraviolet = Math::Max(uvTarget, state.ultraviolet - uvStep);

            const float echoTarget = state.echoOn ? 1.0f : 0.0f;
            const float echoStep   = dt > 0.0f ? dt / kEchoBlendSeconds : 0.0f;
            if (state.echo < echoTarget)
                state.echo = Math::Min(echoTarget, state.echo + echoStep);
            else
                state.echo = Math::Max(echoTarget, state.echo - echoStep);

            if (state.echoOn || state.echo > 0.0f)
            {
                state.echoChirpAge += dt;
                if (chirp != nullptr && (!state.echoHaveChirp || state.echoChirpAge >= chirp->periodSeconds))
                {
                    state.echoCapture  = true;
                    state.echoChirpAge = 0.0f;
                }
            }
        }
    }

    void sandboxClearVisionOnRespawn(SandboxPlayState& state)
    {
        state.nightSightOn  = false;
        state.nightSight    = 0.0f;
        state.infraredOn    = false;
        state.infrared      = 0.0f;
        state.ultravioletOn = false;
        state.ultraviolet   = 0.0f;
        state.echoOn        = false;
        state.echo          = 0.0f;
        state.echoHaveChirp = false;
        state.echoCapture   = false;
    }

    bool sandboxFillPlayHost(const SandboxPlayServices& services, PlayHost& host)
    {
        if (!services.world)
            return false;

        host.world             = services.world;
        host.renderer          = services.renderer;
        host.scene             = services.scene;
        host.assets            = services.assets;
        host.pins              = services.pins;
        host.audio             = services.audio;
        host.physics           = services.physics;
        host.ai                = services.ai;
        host.camera            = services.camera;
        host.input             = services.input;
        host.terrain           = services.terrain;
        host.ground            = services.ground;
        host.groundBody        = services.groundBody;
        host.guardVoice        = services.guardVoice;
        host.crows             = services.crows;
        host.foliageCollision  = services.foliageCollision;
        host.foliage           = services.foliage;

        host.player       = services.player;
        host.shield       = services.shield;
        host.cameraEntity = services.cameraEntity;
        host.muzzle       = services.muzzle;
        host.session      = services.session;

        host.waterLevel   = services.waterLevel;
        host.sunElevation = services.sunElevation;
        host.sunDir       = services.sunDir;
        host.cloudTime    = services.cloudTime;

        host.groundProbeY = services.groundProbeY;
        host.groundIgnore = services.groundIgnore;
        host.camouflage   = services.camouflage;
        host.uiKeys            = services.uiKeys;
        host.applyMouseLook    = services.applyMouseLook;
        host.uiMouse           = services.uiMouse;
        host.allowMouseButtons = services.allowMouseButtons;
        host.chaseReady        = services.chaseReady;
        host.simAuthority      = services.simAuthority;
        host.otherPlayers      = services.otherPlayers;
        host.otherPlayerCount  = services.otherPlayerCount;

        host.cubes             = services.cubes;
        host.cubeCount         = services.cubeCount;
        host.spheres           = services.spheres;
        host.sphereCount       = services.sphereCount;
        host.cubeEntities      = services.cubeEntities;
        host.cubeEntityCount   = services.cubeEntityCount;
        host.sphereEntities    = services.sphereEntities;
        host.sphereEntityCount = services.sphereEntityCount;

        host.preparePlayer = services.preparePlayer;
        host.stepPhysics   = services.stepPhysics;
        host.onQuestNote   = services.onQuestNote;
        host.onDefenseText = services.onDefenseText;
        host.onRemoteAttack = services.onRemoteAttack;
        host.onActorHit     = services.onActorHit;
        host.onPawnVital    = services.onPawnVital;
        host.onLoot        = services.onLoot;
        host.spawnUnit     = services.spawnUnit;
        host.heightAt      = services.heightAt;
        host.groundContact = services.groundContact;
        host.user          = services.user;

        if (services.feedback)
            installPlayFeedback(host, services.feedback);
        return true;
    }

} // namespace Dark
