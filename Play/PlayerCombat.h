#pragma once

#include "Collision/HitResult.h"
#include "ECS/Entity.h"
#include "Math/Ray3f.h"
#include "Math/Vector3f.h"
#include "Network/Replication.h"
#include "Weapons/Weapon.h"

namespace Dark
{

    struct PlayHost;
    struct PlayRuntime;

    namespace Combat
    {
        class CombatSystem;
        class JumpAttack;
        struct PoiseComponent;
        struct DamageEvent;
    }

    // Terrain rays and the shoulder-camera refresh stay with the session.
    struct PlayerCombatHooks
    {
        Collision::RayHit3D (*raycastTerrain)(void* user, const Math::Ray3f& ray, float maxDistance) = nullptr;
        float (*terrainHeight)(void* user, float x, float z)                                         = nullptr;
        void* terrainUser                                                                            = nullptr;
        void (*refreshCamera)(void* user)                                                            = nullptr;
        void* cameraUser                                                                             = nullptr;
    };

    bool             playerOwnsWeapon(const PlayHost& host, WeaponKind kind);
    WeaponWorldQuery makePlayerWeaponQuery(PlayHost& host, PlayRuntime& runtime, const PlayerCombatHooks& hooks);

    void tickPlayerThrows(PlayHost& host, PlayRuntime& runtime, float dt, const PlayerCombatHooks& hooks);
    bool releasePlayerThrow(PlayHost& host, PlayRuntime& runtime, bool charged);
    void tickPlayerLoadout(PlayHost& host, PlayRuntime& runtime, float dt, const PlayerCombatHooks& hooks);
    bool firePlayerLoadout(PlayHost& host, PlayRuntime& runtime, bool charged, const PlayerCombatHooks& hooks);
    void switchPlayerWeapons(PlayHost& host);

    void onPlayerWeaponHit(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, const WeaponHit& hit);

    struct WeaponHitOutcome
    {
        bool  damaged   = false;
        bool  killed    = false;
        bool  blocked   = false;
        bool  staggered = false;
        float amount    = 0.0f; // health removed
        float health    = 0.0f; // victim health after the hit
    };

    // Host: hands a hit on an actor to PlayHost::onActorHit so peers play its feedback. Nothing when
    // the hit did nothing or this peer does not simulate.
    void reportActorHit(PlayHost& host, Entity target, Entity source, NetAttackKind kind, const WeaponHit& hit, const WeaponHitOutcome& out, uint8_t seq = 0);

    // Plays the HitCue parts in `cues` for `hit`; attacker parts only when `source` is the local player.
    void playHitCues(PlayHost& host, PlayRuntime& runtime, Entity target, Entity source, const NetHitEvent& hit, uint8_t cues);
    // Client: feedback for a hit the host applied to `target`, less the HitCue parts a prediction already played.
    void playRemoteHitFeedback(PlayHost& host, PlayRuntime& runtime, Entity target, Entity source, const NetHitEvent& hit, uint8_t alreadyPlayed = 0);

    // A parry by `parrier` interrupts the AI `attacker`'s swing and staggers it for `recover` seconds.
    void punishParriedAttacker(PlayHost& host, Entity attacker, Entity parrier, float recover);

    // Applies a weapon hit by `attacker` on `victim`: damage, AI reaction and victim feedback. Facing,
    // hit stop, shake and recoil apply only when `attacker` is the local player.
    WeaponHitOutcome applyWeaponHitFrom(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, Entity attacker, Entity victim, const WeaponHit& hit, bool charged);
    void resolvePlayerJumpHits(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, const Combat::DamageEvent* events, int count);

    // Pound, pounce connect, and poise hyper-armor. True when the pound cue replaces the land cue.
    bool tickPlayerJumpAttack(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, Combat::JumpAttack& jump, Combat::PoiseComponent* poise, Entity body,
                              const Math::Vector3f& position, const Math::Vector3f& lookFlat, bool splashed, bool landed, bool alive, float dt, const PlayerCombatHooks& hooks);

    // Jump-attack buffer, throws, and sword or rifle fire. Sense XP stays here because every return passes through it.
    void tickPlayerAttack(PlayHost& host, PlayRuntime& runtime, float dt, const PlayerCombatHooks& hooks);

} // namespace Dark
