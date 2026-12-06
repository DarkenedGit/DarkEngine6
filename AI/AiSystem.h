#pragma once

#include "AI/AiComponents.h"
#include "AI/Motive.h"
#include "Audio/SoundStimulus.h"
#include "AI/AttackPattern.h"
#include "AI/HunterTarget.h"
#include "AI/Pathfinder.h"
#include "AI/Walkability.h"
#include "Assets/AssetHandle.h"
#include "Character/HealthComponent.h"
#include "Character/PlayerStealth.h"
#include "Character/HitReaction.h"
#include "Combat/DamageEvent.h"
#include "Combat/HitVolumes.h"
#include "ECS/Components.h"
#include "ECS/Entity.h"
#include "Math/AABox3f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector3f.h"
#include "Terrain/TerrainGround.h"
#include "Weapons/ThrowableFlight.h"

#include <cmath>
#include <vector>

namespace Dark
{

    class AssetManager;
    class AssetPinTable;
    class World;

    namespace Terrain
    {
        class TerrainGrid;
    }

    struct SkillComponent;
    struct EntityCombat;

    namespace Combat
    {
        class JumpAttack;
    }

    class AiSystem
    {
    public:
        AiSystem() = default;

        bool bake(const AI::WalkabilityDesc& desc);
        // Level teardown: drops the walk bake and the path binding, queued noises and radio calls,
        // the pack duel and jump-attack tokens, and the per-level ground, hide-spot and conceal inputs.
        // Settings (pack, prey, awareness, attack patterns) stay.
        void clearLevel();

        AI::Walkability&       walkability() { return m_walk; }
        const AI::Walkability& walkability() const { return m_walk; }
        AI::Pathfinder&        pathfinder() { return m_finder; }

        void                       setPackSettings(const AI::PackSettings& settings) { m_pack = settings; }
        const AI::PackSettings&    packSettings() const { return m_pack; }
        void                       setHunterHitReaction(World& world, const HitReactionSettings& settings);
        const HitReactionSettings& hunterHitReaction() const { return m_hunterHit; }
        void                       setHunterHitReactionSettings(const HitReactionSettings& settings) { m_hunterHit = settings; }

        Entity spawnHunter(World& world, AssetPinTable& pins, AssetManager& assets, const TransformComponent& xf);
        bool   attachHunter(World& world, Entity e, AssetPinTable& pins, AssetManager& assets);
        void   attachMotive(World& world, Entity e);

        void setPreySense(const PreySense& sense) { m_prey = sense; }
        void setAwarenessEnabled(bool on) { m_awarenessOn = on; }
        bool awarenessEnabled() const { return m_awarenessOn; }
        void setAwarenessSettings(const AI::AwarenessSettings& settings);
        const AI::AwarenessSettings& awarenessSettings() const { return m_aware; }
        void ensureAwarenessSettings();
        void setPlayerExposure(float exposure) { m_playerExposure = exposure; }
        void setConcealVolumes(std::vector<Math::AABox3f> volumes) { m_conceal = std::move(volumes); }
        const std::vector<Math::AABox3f>& concealVolumes() const { return m_conceal; }
        void setPlayerMotion(float motion) { m_playerMotion = motion; }
        // Level water surface, and how far below it the player is. Guards at a canal stop look into the water.
        void setWaterLevel(float y) { m_waterLevel = y; }
        void setPlayerDepth(float depth) { m_playerDepth = depth; }
        // A swimming player is not leapt at. The hunter would land in the water.
        void setPlayerSwimming(bool swimming) { m_playerSwimming = swimming; }
        // range or loudness at or below 0 is ignored. The cap is 32. A louder event replaces the quietest.
        // aim is the shot direction. Zero is not a directed shot. A guard near that ray asks to bark.
        void addNoise(const Math::Vector3f& pos, float range, float loudness = 1.0f, EntityID source = 0, Audio::StimulusKind kind = Audio::StimulusKind::Footstep, const Math::Vector3f& aim = {});
        int noiseCount() const { return static_cast<int>(m_noises.size()); }
        // Impact call. Expired landings return without posting. Does not call addNoise.
        void postThrowableLanding(World& world, const ThrowableLanding& landing, float callDistance, const Math::AABox3f* cubes = nullptr, int cubeCount = 0);
        void forceAlert(World& world, Entity e, const Math::Vector3f& attackerPos);
        // Where a searching guard stands to look into each hiding spot (locker fronts).
        void setHideSpots(std::vector<Math::Vector3f> spots) { m_hideSpots = std::move(spots); }
        const PreySense& preySense() const { return m_prey; }

        // One player: the local one, using the exposure, motion, depth and swimming set above.
        void tickHunters(World& world, Terrain::TerrainGrid& terrain, bool playerInWater, float dt, Entity player, const Math::AABox3f* cubes = nullptr, int cubeCount = 0, const Math::Sphere3f* spheres = nullptr, int sphereCount = 0);
        // Any number of players. Each guard picks its own target (AI::pickHunterTarget) every tick.
        void tickHunters(World& world, Terrain::TerrainGrid& terrain, float dt, const AiPlayerTarget* targets, int targetCount, const Math::AABox3f* cubes = nullptr, int cubeCount = 0, const Math::Sphere3f* spheres = nullptr, int sphereCount = 0);

        // Non-owning. Used for the next tickHunters calls. Null splat leaves NPCs at full speed.
        void setGroundSurface(const Terrain::TerrainGround* ground, const Terrain::HeightMap* height, const Terrain::SplatMap* splat);

        Entity jumpAttackToken() const { return m_jumpAttackToken; }
        void   setJumpAttackToken(Entity e) { m_jumpAttackToken = e; }
        double simTime() const { return m_time; }
        // A negative or non-finite clock would poison every deadline compare, so it becomes zero.
        void   setSimTime(double seconds) { m_time = std::isfinite(seconds) && seconds > 0.0 ? seconds : 0.0; }
        float  packAttackGap() const { return m_packAttackGap; }
        void   setPackAttackGap(float seconds) { m_packAttackGap = seconds; }
        void   setJumpAttackHits(void (*fn)(void* user, const Combat::DamageEvent* events, int count), void* user);
        void   setHunterCue(void (*fn)(void* user, Entity hunter, const char* cue), void* user);

        bool applyHunterDamage(World& world, Entity e, float amount);
        // Death bookkeeping after hit points are already gone. Does not apply damage.
        void noteHunterDown(World& world, Entity e);
        void applyHunterHitReaction(World& world, Entity e, const Math::Vector3f& hitDirection);
        enum class MeleeResponse : uint8_t
        {
            Stagger,
            Poise,
            Blocked
        };
        // How a hunter takes a sword swing from `attackerPos`: blocks it, shrugs it off, or staggers.
        MeleeResponse respondToMelee(World& world, Entity e, const Math::Vector3f& attackerPos);
        // Cancels a melee wind-up and holds the next attack back for `recover` seconds.
        void interruptAttack(World& world, Entity e, float recover);
        void onHunterAttacked(World& world, Entity victim, const Math::Vector3f& playerPos);
        void onHunterKilled(World& world, Entity victim);
        bool entityIsWolf(World& world, Entity e) const;

    private:
        struct View
        {
            Entity                 e{};
            TransformComponent*    xf     = nullptr;
            AiAgentComponent*      ai     = nullptr;
            PathAgentComponent*    path   = nullptr;
            HealthComponent*       health = nullptr;
            HitReactionComponent*  hit    = nullptr;
            BrainComponent*        brain  = nullptr;
            SightComponent*        sight  = nullptr;
            SkillComponent*        skill  = nullptr;
        };

        bool bind(World& world, Entity e, View& v);
        // soundKind None ages and scores only. A heard cue is noted after the drift and before the one score.
        void tickMotive(World& world, View& v, float dt, AI::AppraisalKind soundKind, float soundIntensity, EntityID soundSource);
        void collectHunters(World& world);
        void tickHealthAndRespawn(World& world, float dt);
        void integrateHitReaction(World& world, View& v, float dt, Terrain::TerrainGrid& terrain);
        void follow(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed);
        void repath(World& world, View& v, float destX, float destZ);
        bool pickWanderDest(World& world, View& v);
        bool pickFleeDest(World& world, View& v, const Math::Vector3f& playerPos);
        bool hunterSeesPoint(World& world, const View& v, const Math::Vector3f& worldPos) const;
        void beginAssist(View& v, const Math::Vector3f& helpPos);
        void beginFlee(World& world, View& v);
        void seekToward(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed, float destX, float destZ);
        void moveLureSearch(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed);
        void clearLureSearch(View& v, bool leaveAssist);
        void cancelJumpAndToken(World& world, Entity e, bool forceIdle);
        void fallDeadAgent(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, const Math::AABox3f* cubes, int cubeCount, const Math::Sphere3f* spheres, int sphereCount);
        void ensureAttackPatterns();
        const AI::AttackPattern* attackPatternFor(World& world, Entity e) const;
        void releaseMelee(World& world, View& v, const AI::AttackPattern& pattern, Entity player, const Math::Vector3f& playerPos, const Math::AABox3f* cubes, int cubeCount, const Math::Sphere3f* spheres, int sphereCount);
        void commitAttack(AiAgentComponent& ai, const AI::AttackPattern& pattern, int attackIndex, const Math::Vector3f& selfPos, const Math::Vector3f& playerPos);
        void collectJumpTargets(World& world);
        void resolveJumpHits(World& world, const Combat::DamageEvent* events, int count);
        void walkableBackStep(Math::Vector3f& position, const Math::Vector3f& incomingXZ) const;
        bool packTokenBusy(World& world, Entity self) const;
        void guardMove(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed, const char* stepCue);
        int  wolfPackNear(World& world, Entity self) const;
        Math::Vector3f nudgeWolfPoint(const Math::Vector3f& islandAt, const Math::Vector3f& origin, const Math::Vector3f& ideal) const;
        void updateWolfApproach(World& world, View& v, AI::Leaf leaf, bool sees, bool playerAlive, bool standoff, const Math::Vector3f& playerPos, const Math::Vector3f& playerForward, float horiz, float dt);
        bool wolfApproachDest(const View& v, const Math::Vector3f& playerPos, const Math::Vector3f& playerForward, float& destX, float& destZ) const;

        // tickHunters runs these in order for each hunter. A bool phase returns false when the hunter's step ends there.
        struct HunterTick;
        struct HunterStep;
        void  releaseDeadJumpToken(World& world);
        void  tickStatusEffects(World& world, float dt);
        void  prepareHunterTick(HunterTick& t);
        void  finishHunterTick(HunterTick& t);
        void  tickHunter(HunterTick& t, Entity e);
        void  bindHunterTarget(HunterTick& t, const AiPlayerTarget* target);
        bool  beginJumpTelegraph(HunterTick& t, View& v, Combat::JumpAttack& jumpAttack);
        float duelPauseSeconds(World& world, Entity e, const EntityCombat& agentCombat) const;
        bool  beginHunterStep(HunterTick& t, HunterStep& s);
        bool  tickJumpAttack(HunterTick& t, HunterStep& s);
        void  tickHitReaction(HunterTick& t, HunterStep& s);
        void  senseTarget(HunterTick& t, HunterStep& s);
        void  tickGuardAwareness(HunterTick& t, HunterStep& s);
        void  applySenses(HunterTick& t, HunterStep& s);
        void  tickSearchTimers(HunterTick& t, HunterStep& s);
        void  tickBrain(HunterTick& t, HunterStep& s);
        bool  tickStun(HunterTick& t, HunterStep& s);
        bool  tickMeleeWindup(HunterTick& t, HunterStep& s);
        void  tickDuel(HunterTick& t, HunterStep& s);
        bool  tickAttackChoice(HunterTick& t, HunterStep& s);
        void  computeMoveSpeeds(HunterTick& t, HunterStep& s);
        bool  tickRush(HunterTick& t, HunterStep& s);
        bool  tickSpecialMoves(HunterTick& t, HunterStep& s);
        bool  chooseDestination(HunterTick& t, HunterStep& s);
        void  moveAndFace(HunterTick& t, HunterStep& s);

        struct JumpTargetScratch
        {
            Entity         e{};
            Math::Vector3f center{};
            bool           alive       = false;
            bool           hasCapsules = false;
            Combat::HitSegment segments[Combat::HitVolumesComponent::kSlotCount]{};
        };

        AI::Walkability     m_walk;
        AI::Pathfinder      m_finder;
        AI::PackSettings    m_pack{};
        PreySense           m_prey{};
        HitReactionSettings m_hunterHit{};
        // Seconds as double: a float stops resolving a 1/60 s step near 1e6 s.
        double              m_time   = 0.0;
        float               m_agentR = 0.8f;
        float               m_waterY = -1.0e9f;
        Entity              m_jumpAttackToken{};
        Entity              m_duelToken{};
        bool                m_awarenessOn = false;
        float               m_playerExposure = 1.0f;
        float               m_waterLevel     = -1.0e9f;
        float               m_playerDepth    = 0.0f;
        bool                m_playerSwimming = false;
        float               m_playerMotion   = 0.0f;
        struct Noise
        {
            Math::Vector3f      pos{};
            float               range    = 0.0f;
            float               loudness = 1.0f;
            EntityID            source   = 0;
            Audio::StimulusKind kind     = Audio::StimulusKind::Footstep;
            Math::Vector3f      aim{};
        };
        std::vector<Noise>  m_noises;
        struct RadioCall
        {
            Entity         caller{};
            Math::Vector3f callerPos{};
            Math::Vector3f where{};
            float          left = 0.0f;
        };
        std::vector<RadioCall> m_radios;
        bool teammates(uint32_t squadA, const Math::Vector3f& a, uint32_t squadB, const Math::Vector3f& b) const;
        void queueSpotRadio(Entity caller, const Math::Vector3f& callerPos, const Math::Vector3f& where);
        void dispatchSpotRadios(World& world, float dt);
        void shoutAlert(World& world, Entity caller, const Math::Vector3f& callerPos, const Math::Vector3f& playerPos);
        // range 0 shares the whole squad. range > 0 shares calm living non-wolf squad mates within that distance of where.
        void shareSuspicion(World& world, Entity caller, const Math::Vector3f& where, float range);
        void noticeMissing(World& world);
        std::vector<Math::Vector3f> m_hideSpots;
        std::vector<Math::AABox3f> m_conceal;
        AI::AwarenessSettings m_aware{};
        bool                  m_awareFromData = false;
        void (*m_jumpHitsFn)(void* user, const Combat::DamageEvent* events, int count) = nullptr;
        void* m_jumpHitsUser                                                           = nullptr;
        void (*m_hunterCueFn)(void* user, Entity hunter, const char* cue)              = nullptr;
        const Terrain::TerrainGround* m_ground       = nullptr;
        const Terrain::HeightMap*     m_groundHeight = nullptr;
        const Terrain::SplatMap*      m_groundSplat  = nullptr;
        AI::AttackPattern              m_hunterAttacks{};
        AI::AttackPattern              m_wolfAttacks{};
        bool                           m_attacksLoaded = false;
        float                          m_packAttackGap = 0.0f;
        void*               m_hunterCueUser                                            = nullptr;
        std::vector<Entity> m_scratch;
        std::vector<JumpTargetScratch> m_jumpTargets;
    };

} // namespace Dark
