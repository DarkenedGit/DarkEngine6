#pragma once

#include "ECS/Entity.h"
#include "Math/Vector3f.h"
#include "Network/Replication.h"
#include "Weapons/WeaponTuning.h"

#include <cstdint>
#include <unordered_map>

namespace Dark
{
    namespace Math
    {
        class AABox3f;
        class Sphere3f;
    }

    // The host's own weapon numbers. Damage and reach come from here, never from a request.
    // The defaults are the WeaponTuning defaults; PlaySession fills them from the host's weapon
    // descs before each check, which carry the weapons JSON values.
    struct HostWeaponStats
    {
        float meleeDamage  = WeaponTuning{}.swordDamage;
        float meleeRange   = WeaponTuning{}.swordRange;
        float rangedDamage = WeaponTuning{}.rifleDamage;
        float rangedRange  = WeaponTuning{}.rifleRange;
        float chargedScale = WeaponTuning{}.chargedScale;
    };

    // Host-side limits for client attack requests. Distances are metres between body centres;
    // ticks are host net ticks (kNetTickHz 20). Target poses are rewound to the client's view tick
    // (at most rewindTicks back), so the slack covers only body radius, the sub-tick interpolation
    // offset (under one tick of NPC motion, about 0.3 m at a run) and pose quantisation.
    struct HostAttackRules
    {
        float    meleeReachSlack  = WeaponTuning{}.swordReachSlack;  // added to the weapon's range: body radius and pose quantisation
        float    rangedReachSlack = WeaponTuning{}.rifleReachSlack;
        float    meleeReach      = WeaponTuning{}.swordRange + WeaponTuning{}.swordReachSlack; // set by setWeapons
        float    rangedReach     = WeaponTuning{}.rifleRange + WeaponTuning{}.rifleReachSlack; // set by setWeapons
        float    takedownReach   = 3.25f; // pick range 2.5 + remote slack 0.75; measured in the XZ plane
        float    takedownHeight  = 1.2f;  // |dy| cap, same as EntityCombat::takedownHeight
        float    parryReach      = 4.0f;
        float    aimOriginSlack  = 2.5f;  // aim origin from the attacker's body; the attacker is not rewound
        float    hitPointSlack   = 1.75f; // claimed hit point from the target's rewound chest (feet to head)
        float    eyeHeight       = 1.4f;  // line-of-sight endpoints above body origins
        uint32_t rewindTicks     = 5;     // 250 ms: older view ticks are clamped to this
        // One clock for melee and ranged: a client alternating weapons gets no faster than one that
        // keeps one. Both are below the weapon cooldowns (0.45 s sword, 0.40 s rifle) to absorb jitter.
        uint32_t meleeCooldownTicks    = WeaponTuning{}.sharedCooldownTicks;
        uint32_t rangedCooldownTicks   = WeaponTuning{}.sharedCooldownTicks;
        // A charged attack follows a hold of PlayerChargeSettings::attackWindowSeconds (0.40 s), so
        // it cannot follow the previous attack sooner than that, less jitter.
        uint32_t chargedCooldownTicks  = WeaponTuning{}.chargedSpacingTicks;
        uint32_t takedownCooldownTicks = 20;
        uint32_t parryWindowTicks      = 20; // a parry must follow a host hit from that attacker
        // A claimed amount above the host's own value by more than this fraction refuses the request.
        // An honest client sends the host's value; the margin covers float rounding and a tuning
        // difference of a few percent. The host applies its own value either way.
        float    damageTolerance = WeaponTuning{}.damageTolerance;
        // A request whose weapon is not in the owner's reported hand is refused, unless the report
        // changed this recently: the hit of a swing that started before a switch, or a shot
        // sent before the switch report arrives.
        uint32_t weaponSwitchGraceTicks = WeaponTuning{}.weaponSwitchGraceTicks;
        // Ranged only: a request is sent when the round lands, and a rifle round lives up to
        // ProjectileWeaponDesc::maxLife (2.5 s, 50 ticks). A round fired before a switch away from the
        // rifle is allowed for that long after the switch report, plus the rewind window (5 ticks).
        uint32_t rangedFlightTicks = WeaponTuning{}.rifleFlightTicks;
    };

    enum class AttackVerdict : uint8_t
    {
        Accepted = 0,
        BadKind,
        TargetDead,
        TooFar,
        AimTooFar,  // aim origin is not at the attacker
        HitTooFar,  // claimed hit point is not on the target
        Blocked,    // no line of sight
        Cooldown,
        NoParryableHit,
        NotFromBehind, // takedown: the guard is alert, facing the attacker or out of reach on the host
        WrongWeapon,    // melee or ranged request while the owner's reported hand holds another weapon
        DamageMismatch, // claimed amount is above the host's value for that weapon
    };

    const char* attackVerdictName(AttackVerdict verdict);

    // What the host knows when a request arrives. Positions are the host's, at arrival; the gate
    // replaces targetPos with the target's recorded pose at the client's view tick when it has one.
    struct AttackCheck
    {
        EntityID         attacker = 0;
        EntityID         target   = 0;
        Math::Vector3f   attackerPos{ 0.0f, 0.0f, 0.0f };
        Math::Vector3f   targetPos{ 0.0f, 0.0f, 0.0f };
        bool             targetAlive = false;
        NetAttackRequest request;
        uint32_t         hostTick = 0;
        uint8_t          weaponSlot     = NetWeaponSlot::Melee; // the attacker's reported hand (NetworkedComponent)
        uint32_t         weaponSlotTick = 0;                    // host tick that report last changed; 0 = never
        bool             riflePutAway     = false;              // the reported hand left the rifle at least once
        uint32_t         riflePutAwayTick = 0;                  // host tick of the latest such change
        const Math::AABox3f*  solids      = nullptr;
        int                   solidCount  = 0;
        const Math::Sphere3f* spheres     = nullptr;
        int                   sphereCount = 0;
    };

    // Host: checks client attack requests against range, line of sight, cooldown and a living
    // target, and keeps the per-attacker state those checks need. Not saved.
    class HostAttackGate
    {
    public:
        explicit HostAttackGate(const HostAttackRules& rules = {}) : m_rules(rules) {}

        const HostAttackRules& rules() const { return m_rules; }
        // The host's weapon numbers: damage and reach for melee and ranged. Non-finite or non-positive
        // values keep the previous ones.
        void                    setWeapons(const HostWeaponStats& stats);
        // Host-attack tuning from the weapons JSON: reach slack, cooldowns, damage tolerance and the
        // switch and flight windows. Damage, range and charged scale are set by setWeapons, which the
        // caller runs after this so the reach follows the slack.
        void                    setTuning(const WeaponTuning& tuning);
        const HostWeaponStats&  weapons() const { return m_weapons; }

        // Accepted melee and ranged requests start the shared weapon cooldown; an accepted parry uses
        // up the hit it answers. A takedown does not: call noteAccepted after the facing check.
        AttackVerdict check(const AttackCheck& c);
        // Records the takedown cooldown once the facing and alert checks have also passed.
        void noteAccepted(EntityID attacker, NetAttackKind kind, uint32_t viewTick, uint32_t hostTick);
        // Damage the host applies for an accepted melee or ranged request: its own weapon's value,
        // times the charged scale when `charged`. 0 for every other kind.
        float damageFor(NetAttackKind kind, bool charged) const;
        // The host landed a hit from `source` on the client pawn `pawn`: the owner may parry it.
        void noteHitOnPawn(EntityID pawn, EntityID source, uint32_t hostTick);
        void forget(EntityID attacker);
        void clear();

        // Lag compensation. History is per actor, at most kPoseHistoryCap host ticks.
        static constexpr uint32_t kPoseHistoryCap = 8;
        void recordPose(EntityID actor, uint32_t hostTick, const Math::Vector3f& pos);
        // Drops actors with no pose inside the rewind window (dead, despawned).
        void prunePoses(uint32_t hostTick);
        // The tick a request is checked at: its view tick, clamped to [hostTick - rewindTicks, hostTick].
        uint32_t rewindTick(uint32_t viewTick, uint32_t hostTick) const;
        // The recorded pose nearest `tick`; false when the actor has none.
        bool poseAt(EntityID actor, uint32_t tick, Math::Vector3f& out) const;
        size_t trackedActors() const { return m_poses.size(); }

    private:
        struct PoseRing
        {
            uint32_t       ticks[kPoseHistoryCap]{};
            Math::Vector3f pos[kPoseHistoryCap]{};
            uint32_t       count = 0;
            uint32_t       next  = 0;
        };

        static uint64_t key(EntityID a, EntityID b) { return (static_cast<uint64_t>(a) << 32) | b; }

        struct LastAttack
        {
            uint32_t viewTick = 0;
            uint32_t hostTick = 0;
        };

        HostAttackRules                        m_rules;
        HostWeaponStats                        m_weapons;
        std::unordered_map<uint64_t, LastAttack> m_last;      // (attacker, slot kind) -> last accepted ticks; melee and ranged share one
        std::unordered_map<uint64_t, uint32_t>   m_pawnHits;  // (pawn, source) -> host tick
        std::unordered_map<EntityID, PoseRing>   m_poses;
    };

} // namespace Dark
