#pragma once

#include "Animation/Locomotion.h"
#include "Core/TimerQueue.h"
#include "Collision/HitResult.h"
#include "Combat/CombatSystem.h"
#include "Combat/HoldCharge.h"
#include "Combat/Shield.h"
#include "ECS/Entity.h"
#include "Gameplay/Inventory.h"
#include "Gameplay/Item.h"
#include "Gameplay/QuestRuntime.h"
#include "Play/AimHold.h"
#include "Play/AimHudState.h"
#include "Play/AimOffset.h"
#include "Play/AimStance.h"
#include "Play/AimSway.h"
#include "Play/HitPrediction.h"
#include "Play/HostAttack.h"
#include "Play/Facility.h"
#include "Play/ImpactFx.h"
#include "Play/PlayFeedback.h"
#include "Play/Interaction.h"
#include "Play/PlayerCombat.h"
#include "Math/AABox3f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector3f.h"
#include "Physics/PhysicsIds.h"
#include "Play/WeaponTargets.h"
#include "Terrain/TerrainGround.h"
#include "Weapons/ThrowableFlight.h"
#include "Weapons/Weapon.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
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

    namespace Audio
    {
        class AudioSystem;
    }
    namespace Physics
    {
        class PhysicsWorld;
        struct FoliageCollisionSet;
    }
    namespace Terrain
    {
        class TerrainGrid;
        struct FoliageRecord;
    }

    struct CrowModels;
    struct SpawnerRequest;

    // Sword and rifle when those items are missing, then two medkits when the bag had neither weapon.
    // A bag that already has a weapon keeps its medkit count. The flashlight is equipped when it is not already carried.
    void stockPlayerKit(World& world, Entity player);

    inline constexpr float kPlayDeathSeconds      = 2.5f;
    inline constexpr float kPlaySpawnFocusSeconds = 1.75f;
    inline constexpr float kPlayJumpAttackBuffer  = 0.12f;

    // Dev sim-time slider. 1 is real time. Pause is a separate hold. Scaled time per frame is capped at
    // kSimFrameMaxSeconds (Play/SimTicks.h), so 8x runs at full speed down to about 32 fps.
    inline constexpr float kSimTimeScaleMin = 0.05f;
    inline constexpr float kSimTimeScaleMax = 8.0f;

    // Pawn, combat, and quest state for one play session.
    // Both apps read and write it through PlaySession::runtime(). resetPawn writes these fields in place.
    struct PlayRuntime
    {
        float lookYaw      = 0.0f;
        float lookPitch    = 0.18f;
        float lowerBodyYaw = 0.0f;
        bool  crouchLatch  = false;
        float lean             = 0.0f; // smoothed intent, -1 left, +1 right
        float leanApplied      = 0.0f; // after the eye clamp
        bool  leanRightBlocked = false;
        bool  leanClipBlock    = false;
        bool  leanSawShoot     = false;
        bool  sprintApplied    = false;

        float footstepAcc      = 0.0f;
        int   swingSide        = 1; // arm arc direction, flips on each footstep
        float jumpAttackBuffer = 0.0f;
        float swingLock        = 0.0f;
        float comboWindow      = 0.0f;
        float blockRecoil      = 0.0f;
        float faceYaw          = 0.0f;
        float faceLeft         = 0.0f;
        float shieldBump       = 0.0f;
        int   comboStep        = 0;
        int   comboCount       = 0;
        bool  swingCharged     = false;
        bool  fireQuick        = false;
        bool  fireCharged      = false;

        bool  wet           = false;
        bool  submerged     = false;
        bool  swimDiveEdge  = false;
        bool  swimStandEdge = false;
        float deadTimer     = 0.0f;
        float spawnAge      = 0.0f;
        float hurtTimer     = 0.0f;
        float shake         = 0.0f;
        float shakeTime     = 0.0f;
        float    hitStop      = 0.0f;
        uint32_t hitStopStamp = 0; // increments each time startHitStop runs; a refusal clears hitStop only if this still matches
        void     startHitStop(float seconds)
        {
            hitStop = seconds;
            ++hitStopStamp;
        }
        float underAmount   = 0.0f;
        float groundProbeY  = 0.0f;

        // Set while a wall face is in reach and nothing else owns the pickup button.
        bool           climbOffer = false;
        bool           climbDown  = false;
        Math::Vector3f climbAt{ 0.0f, 0.0f, 0.0f };

        bool           haveSpawn = false;
        Math::Vector3f spawn{ 0.0f, 0.5f, 0.0f };

        Combat::OffhandState         offhand{};
        AimStance                    aim{};
        AimOffset                    aimOffset{};
        SwayState                    sway{};
        float                        swayYaw     = 0.0f; // last rifle sample, radians
        float                        swayPitch   = 0.0f;
        HoldState                    aimHold{};
        bool                         steadyAim   = false; // debug want; resetPawn does not clear it
        float                        steadyMeter = 1.0f;
        bool                         showSteady  = false;
        Combat::HoldCharge           attackCharge{};
        Combat::HoldCharge           blockCharge{};
        Combat::PlayerChargeSettings chargeSettings{};
        ChargeWindup                 chargeWindup{};
        ThrowableFlights             throws{};
        WeaponTargetList             targets{};
        HitPredictor                 predictor{}; // client: own attacks on host actors awaiting the host's answer
        QuestRuntime                 quest{};
        const ItemDef*               wornArmor[static_cast<int>(EquipSlot::Count)]{};

        uint32_t planarSubsteps     = 0;
        uint32_t planarHardStops    = 0;
        uint32_t planarShapeRejects = 0;

        // Facility cubes plus a shut door. Refreshed before a weapon query. Locomotion keeps host.cubes.
        const Math::AABox3f* weaponBlocks     = nullptr;
        int                  weaponBlockCount = 0;
    };

    // Filled by the app at the start of each session call. Pointers are not owned.
    struct PlayHost
    {
        World*                         world     = nullptr;
        Renderer*                      renderer  = nullptr;
        SceneRenderer*                 scene     = nullptr;
        AssetManager*                  assets    = nullptr;
        AssetPinTable*                 pins      = nullptr;
        Audio::AudioSystem*            audio     = nullptr;
        Physics::PhysicsWorld*         physics   = nullptr;
        AiSystem*                      ai        = nullptr;
        Camera3D*                      camera    = nullptr;
        Input*                         input     = nullptr;
        Terrain::TerrainGrid*          terrain   = nullptr;
        const Terrain::TerrainGround*  ground    = nullptr;
        Physics::PhysicsBodyId         groundBody{};
        GuardVoice*                    guardVoice = nullptr;
        CrowModels*                    crows     = nullptr;
        Physics::FoliageCollisionSet*  foliageCollision = nullptr;
        const std::vector<Terrain::FoliageRecord>* foliage = nullptr;

        Entity player{};
        Entity shield{};
        Entity cameraEntity{};
        Entity muzzle{};
        Entity session{};

        float          waterLevel    = -1.0e9f;
        float          sunElevation  = 0.0f;
        Math::Vector3f sunDir{ 0.0f, 1.0f, 0.0f };
        float          cloudTime     = 0.0f;

        float*                    groundProbeY = nullptr;
        Physics::PhysicsBodyId*  groundIgnore  = nullptr;
        bool                      camouflage   = false;
        bool                      frozen       = false; // hidden in a locker: no movement input

        // applyMouseLook gates the mouse. allowMouseButtons gates attack clicks.
        // uiMouse gates the shield mouse button the way Sandbox does (ImGui capture, not every open panel).
        bool uiKeys            = false;
        bool applyMouseLook    = false;
        bool uiMouse           = false;
        bool allowMouseButtons = false;
        bool chaseReady        = false;
        // False on a network client. The host alone runs AI, spawners and NPC health; the client
        // mirrors them from ActorState and its own damage to replicas is dropped.
        bool simAuthority      = true;
        // Other players' pawns the AI may target besides `player`. Non-owning; filled by a network host.
        const Entity*         otherPlayers     = nullptr;
        int                   otherPlayerCount = 0;

        const Math::AABox3f*  cubes            = nullptr;
        int                   cubeCount        = 0;
        const Math::Sphere3f* spheres          = nullptr;
        int                   sphereCount      = 0;
        const Entity*         cubeEntities     = nullptr;
        int                   cubeEntityCount  = 0;
        const Entity*         sphereEntities   = nullptr;
        int                   sphereEntityCount = 0;

        void (*preparePlayer)(void* user)                                  = nullptr;
        void (*stepPhysics)(void* user, float dt)                          = nullptr;
        void (*onMuzzle)(void* user)                                       = nullptr;
        void (*onBloodBurst)(void* user, const Math::Vector3f& pos)        = nullptr;
        void (*onBloodSplat)(void* user, float x, float z)                 = nullptr;
        void (*onRespawn)(void* user)                                      = nullptr;
        void (*onQuestNote)(void* user, const QuestNoteEvent& note)        = nullptr;
        void (*onDefenseText)(void* user, bool parried)                    = nullptr;
        void (*onLoot)(void* user, Entity loot)                            = nullptr;
        // Runs after facility use (doors and hiding). Returning true consumes the press.
        bool (*onUse)(void* user, const PlayInteractPick& pick)            = nullptr;
        // Client: a melee, ranged, takedown or parry against a host-simulated actor. The host checks it
        // and answers with a HitEvent. False when it could not be sent.
        bool (*onRemoteAttack)(void* user, Entity target, const NetAttackRequest& request) = nullptr;
        // Host: a hit on an actor happened here. Peers play its feedback.
        void (*onActorHit)(void* user, Entity target, Entity source, const NetHitEvent& hit) = nullptr;
        // Client: the local pawn's current hp, so the host can target from it. Called after health
        // changes and on respawn. Receives host.user, not playHookUser. The receiver should send a PawnVital.
        void (*onPawnVital)(void* user, Entity pawn, float hp) = nullptr;
        Entity (*spawnUnit)(void* user, Entity spawner, const SpawnerRequest& req) = nullptr;
        float (*heightAt)(void* user, float x, float z)                    = nullptr;
        Terrain::GroundContact (*groundContact)(void* user, float x, float z) = nullptr;
        void* user     = nullptr;
        // Set by installPlayFeedback. Muzzle, blood, and respawn callbacks receive this, not user.
        void* feedback = nullptr;
    };

    inline void* playHookUser(const PlayHost& host)
    {
        return host.feedback ? host.feedback : host.user;
    }

    // Shared Sandbox / Editor play tick. Does not own the world, and is never relocated.
    class PlaySession
    {
    public:
        PlaySession();
        ~PlaySession();
        PlaySession(const PlaySession&) = delete;
        PlaySession& operator=(const PlaySession&) = delete;
        PlaySession(PlaySession&&) = delete;
        PlaySession& operator=(PlaySession&&) = delete;

        void bind(void (*fill)(void* user, PlayHost& host), void* user);

        void resetPawn();
        void startQuest(std::string_view id);

        PlayRuntime&        runtime() { return m_rt; }
        const PlayRuntime&  runtime() const { return m_rt; }
        // Debug steady-aim. The tick reads the flag. There is no input binding.
        void setSteadyAim(bool want) { m_rt.steadyAim = want; }
        // Viewport-local reticle. Width and height are the pixels WorldToScreen uses, not ImGui Pos.
        AimHudState aimHud(const Camera3D& camera, float viewportW, float viewportH) const;
        QuestRuntime&       quest() { return m_rt.quest; }
        Combat::CombatSystem& combat() { return m_combat; }
        ThrowableFlights&   throws() { return m_rt.throws; }
        WeaponTargetList&   targets() { return m_rt.targets; }

        // Pause holds every world clock. requestSimStep runs one frame, then holds again.
        // setSimPaused clears a pending step. The scale is kept across pause.
        void setSimPaused(bool paused);
        bool simPaused() const { return m_simPaused; }
        void requestSimStep();
        bool simStepPending() const { return m_simStep; }
        void consumeSimStep();
        void setSimTimeScale(float scale);
        float simTimeScale() const { return m_simTimeScale; }
        // True when the sim is running, or a step is waiting. Callers still close the gate
        // for a menu, a conversation, or a movie before they consume the step.
        bool simAdvances() const { return !m_simPaused || m_simStep; }

        TimerQueue&       simTimers() { return m_simTimers; }
        const TimerQueue& simTimers() const { return m_simTimers; }

        // Sim time scale, clamped to kSimFrameMaxSeconds after scaling, then shake and hit-stop in sim
        // seconds. Hit-stop returns 5% of that step. A scale below 1 stretches the authored hit-stop
        // across more wall time. Pass the result to tickSimulation, which cuts it into bounded ticks.
        float scaleDt(float dt);

        // Pawn then world, once per tick of planSimTicks(dt): ticks of at most kSimTickMaxSeconds, so the
        // possessed body's physics steps keep up with AI and timers at any time scale. Key and button
        // edges and the mouse delta count on the first tick only; held input is live on every tick.
        void tickSimulation(float dt);
        void tickPawn(float dt);
        void tickCamera();
        void tickWorld(float dt);
        void tickHeldItems();

        void onWeaponHit(const WeaponHit& hit);
        void switchWeapons();
        // Sword, rifle, two medkits, the flashlight, and the sword mesh. Same kit for Sandbox and Editor Play.
        void stockPlayer(Entity player);
        void stockHunter(Entity hunter);

        FacilityState&       facility() { return m_facility; }
        const FacilityState& facility() const { return m_facility; }
        void clearFacility();
        void refreshUpgrades();

        // Owned here so Sandbox and the Editor do not each keep a copy.
        GuardVoice& guardVoice()
        {
            return *m_guardVoice;
        }
        CrowModels& crows()
        {
            return *m_crowModels;
        }
        PlayFeedback&  feedback() { return m_feedback; }
        Entity&        shield() { return m_shield; }
        Entity&        muzzle() { return m_muzzle; }
        Entity&        cameraEntity() { return m_camera; }
        Entity&        session() { return m_session; }
        std::string&   sceneQuest() { return m_sceneQuest; }
        std::vector<BuildingContainer>& buildingContainers() { return m_buildingContainers; }
        std::vector<BuildingHideSpot>&  buildingHides() { return m_buildingHides; }
        std::vector<BuildingDoor>&      buildingDoors() { return m_buildingDoors; }
        std::vector<BuildingCamera>&    buildingCameras() { return m_buildingCameras; }
        std::deque<std::string>&        buildingLabels() { return m_buildingLabels; }

        // Save hooks. FacilityProgress lives on the session entity.
        void forgetFacilitySave(World& world, Entity session);
        void captureFacilitySave(World& world, Entity session);
        void applyFacilitySave(World& world, Entity session, Entity body);

        PlayInteractPick pickInteract();
        Entity           takedownTarget();
        WeaponWorldQuery weaponQuery();
        // Client: a hit the host landed on the local player. Resolved here against block, parry and
        // armor, with the same feedback as a hit from a local AI.
        void applyHostHit(const Combat::DamageEvent& ev);
        // The host's own weapon numbers, from its player's loadout and charge settings.
        HostWeaponStats hostWeaponStats() const;
        // Host: a client's attack on a host actor. Applied, and reported through onActorHit, only when
        // HostAttackGate accepts it. `attacker` is that client's pawn here. The damage applied is the
        // host's own for the weapon; the request's amount is only checked against it.
        AttackVerdict applyRemoteAttack(Entity attacker, Entity target, const NetAttackRequest& request, uint32_t hostTick);
        // Host: a hit from `source` landed on the client pawn `pawn`; its owner may parry it.
        void noteHitOnRemotePawn(Entity pawn, Entity source, uint32_t hostTick);
        // Host: a player left; its pawn's cooldowns and parry windows go with it.
        void forgetRemoteAttacker(Entity pawn);
        // Host: records every AI actor's pose for host tick `hostTick` (lag compensation).
        void recordActorPoses(uint32_t hostTick);
        // Client: the host refused numbered request `seq`; false when no prediction was pending.
        bool rejectPrediction(uint8_t seq);
        const HitPredictor& predictor() const { return m_rt.predictor; }
        // Client: the host reported a hit on `target`. Plays victim feedback, and attacker feedback when
        // `source` is the local player.
        void playActorHitFeedback(Entity target, Entity source, const NetHitEvent& hit);

    private:
        void pull();
        ImpactFxHost impact();
        bool boneWorld(Entity e, const char* bone, Math::Vector3f& out) const;
        void respawn();
        void tickCombat(float dt);
        bool tryPickup();
        bool tryTakedown();
        void tickCarry();
        void applyArmor();
        void lootHunters();
        void lightAndExposure(float dt, const Math::AABox3f* cubes, int cubeCount);
        void characterAnims(float dt);
        void presentQuestNotes();
        float terrainHeight(float x, float z) const;
        PlayerCombatHooks combatHooks();

        static void onJumpHits(void* user, const Combat::DamageEvent* events, int count);
        static float audioOcclusion(void* user, const Math::Vector3f& listener, const Math::Vector3f& source);
        static void onRefreshCamera(void* user);
        static void onHunterCue(void* user, Entity hunter, const char* cue);
        static void onPowerClick(void* user);
        static float onCarryHeight(void* user, float x, float z);
        static void onCarryHidden(void* user);
        static Collision::RayHit3D onTerrainRay(void* user, const Math::Ray3f& ray, float maxDistance);
        static float onTerrainHeight(void* user, float x, float z);

        void (*m_fill)(void* user, PlayHost& host) = nullptr;
        void*        m_user = nullptr;
        bool         m_simPaused     = false;
        bool         m_simStep       = false;
        float        m_simTimeScale  = 1.0f;
        TimerQueue   m_simTimers;
        PlayHost     m_host{};
        PlayRuntime  m_rt{};
        FacilityState m_facility{};
        Combat::CombatSystem m_combat{};
        HostAttackGate       m_attackGate{};
        // Game.Core types, held by pointer so this engine header does not include them.
        std::unique_ptr<GuardVoice>    m_guardVoice;
        std::unique_ptr<CrowModels>    m_crowModels;
        PlayFeedback m_feedback{};
        Entity       m_shield{};
        Entity       m_muzzle{};
        Entity       m_camera{};
        Entity       m_session{};
        std::string  m_sceneQuest;
        std::vector<BuildingContainer> m_buildingContainers;
        std::vector<BuildingHideSpot>  m_buildingHides;
        std::vector<BuildingDoor>      m_buildingDoors;
        std::vector<BuildingCamera>    m_buildingCameras;
        std::deque<std::string>        m_buildingLabels;
    };

    int grantInventoryItem(World& world, Audio::AudioSystem& audio, AssetManager& assets, Entity listener, InventoryComponent& inv, const ItemStack& item);

} // namespace Dark
