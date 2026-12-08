#pragma once

#include "Collision/HitResult.h"
#include "Combat/HitPart.h"
#include "ECS/Entity.h"
#include "Math/AABox3f.h"
#include "Math/Ray3f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector3f.h"

#include <cstdint>

namespace Dark
{
    namespace Combat
    {
        struct HitSegment;
    }

    enum class WeaponKind : uint8_t
    {
        Melee = 0,
        Projectile = 1,
        Throwable = 2,
    };

    struct WeaponHit
    {
        Math::Vector3f point{};
        Math::Vector3f normal{ 0.0f, 1.0f, 0.0f };
        Math::Vector3f direction{ 0.0f, 0.0f, 1.0f }; // incoming attack, attacker -> victim
        float          damage        = 0.0f;
        int            targetIndex   = -1;
        Entity         targetEntity{};
        bool            hitTarget   = false;
        WeaponKind      weapon      = WeaponKind::Melee;
        Combat::HitPart part        = Combat::HitPart::None;
        bool            charged     = false; // the fire that made this hit was a charged release
    };

    // Part-order tie window for rays, sweeps, and closest-capsule picks. Meters along the query.
    inline constexpr float kWeaponPartTieMeters = 0.001f;

    struct WeaponCapsuleSample
    {
        Combat::HitPart part       = Combat::HitPart::None;
        Math::Vector3f  point{};
        float           horizontal = 0.0f;
        float           vertical   = 0.0f;
    };

    struct WeaponPartContact
    {
        Combat::HitPart part     = Combat::HitPart::None;
        Math::Vector3f  point{};
        Math::Vector3f  normal{ 0.0f, 1.0f, 0.0f };
        float           distance = 0.0f;
        float           facing   = 1.0f;
    };

    struct WeaponWorldQuery
    {
        Collision::RayHit3D (*raycastTerrain)(void* user, const Math::Ray3f& ray, float maxDistance) = nullptr;
        float (*heightAt)(void* user, float x, float z)                                              = nullptr;
        void* terrainUser                                                                            = nullptr;

        int (*targetCount)(void* user)                              = nullptr;
        bool (*targetAlive)(void* user, int index)                  = nullptr;
        Math::Vector3f (*targetCenter)(void* user, int index)       = nullptr;
        Math::Vector3f (*targetHalfExtentsAt)(void* user, int index) = nullptr;
        Entity (*targetEntityAt)(void* user, int index)             = nullptr;
        // Null callback, a null return, or no active segment keeps the center or box test and reports no part.
        const Combat::HitSegment* (*targetCapsules)(void* user, int index, int* outCount) = nullptr;
        Math::Vector3f targetHalfExtents{ 1.0f, 1.0f, 1.0f };
        // Owner's current position and aim, for melee strikes that land after the swing starts.
        // Null, or a false return, keeps the position and aim from fire().
        bool (*ownerAim)(void* user, Math::Vector3f& outPos, Math::Vector3f& outDirection) = nullptr;
        void* ownerUser = nullptr;
        void*          targetUser = nullptr;

        float maxRange = 80.0f;

        // Scene cubes, closed-door boxes, and spheres. A closer solid beats a target.
        const Math::AABox3f*  solids      = nullptr;
        int                   solidCount  = 0;
        const Math::Sphere3f* spheres     = nullptr;
        int                   sphereCount = 0;
    };

    struct WeaponFireRequest
    {
        Math::Vector3f origin{};
        Math::Vector3f direction{};
        Math::Vector3f ownerPos{};
        float          damageScale   = 1.0f; // charged attacks pass a value above 1
        float          cooldownScale = 1.0f; // projectile only
        float          recoilScale   = 1.0f; // projectile only
        float          spreadRadians = 0.0f; // projectile cone radius; 0 stays on direction
        bool           charged       = false; // a charged release; carried onto the hit it makes
    };

    using WeaponHitFn = void (*)(void* user, const WeaponHit& hit);

    // Shared world tests used by melee and projectile weapons.
    int  weaponTargetCount(const WeaponWorldQuery& world);
    bool weaponTargetAlive(const WeaponWorldQuery& world, int index);
    bool weaponTargetCenter(const WeaponWorldQuery& world, int index, Math::Vector3f& out);
    Math::AABox3f weaponTargetBox(const WeaponWorldQuery& world, int index);
    Collision::RayHit3D weaponRaycastTerrain(const WeaponWorldQuery& world, const Math::Ray3f& ray, float maxDistance);
    float weaponHeightAt(const WeaponWorldQuery& world, float x, float z);
    bool weaponRaycastClosest(const WeaponWorldQuery& world, const Math::Ray3f& ray, float maxDistance, WeaponHit& out);
    bool weaponSweepClosest(const WeaponWorldQuery& world, const Math::Vector3f& start, const Math::Vector3f& delta, float radius, WeaponHit& out);
    const Combat::HitSegment* weaponTargetCapsules(const WeaponWorldQuery& world, int index, int& outCount);
    bool weaponCapsulesActive(const Combat::HitSegment* segments, int count);
    int  weaponSampleActiveCapsules(const Combat::HitSegment* segments, int count, const Math::Vector3f& from, WeaponCapsuleSample* out, int outCap);
    // Nearest active shell point inside the horizontal reach and facing gate. Normal points toward origin.
    // maxAbsVertical < 0 keeps the old horizontal-only reach.
    bool weaponPickCapsuleReach(const Combat::HitSegment* segments, int count, const Math::Vector3f& origin, const Math::Vector3f& lookFlat, float range, float minDot, WeaponPartContact& out, float maxAbsVertical = -1.0f);
    // True when a solid sits on the open segment, not counting a hit at the endpoint.
    bool weaponSegmentBlocked(const Math::AABox3f* boxes, int boxCount, const Math::Sphere3f* spheres, int sphereCount, const Math::Vector3f& from, const Math::Vector3f& to);

    class Weapon
    {
    public:
        virtual ~Weapon() = default;

        virtual WeaponKind  kind() const     = 0;
        virtual const char* name() const     = 0;
        virtual float       damage() const   = 0;
        virtual bool        canFire() const  = 0;

        // Returns true if a swing / shot started. Hits are reported through the listener.
        virtual bool fire(const WeaponFireRequest& req, const WeaponWorldQuery& world) = 0;
        virtual void tick(float dt, const WeaponWorldQuery& world)                     = 0;
        virtual void clear()                                                           = 0;

        float cooldownLeft() const { return m_cooldown > 0.0f ? m_cooldown : 0.0f; }
        void  setCooldownLeft(float seconds) { m_cooldown = seconds < 0.0f ? 0.0f : seconds; }

        void setHitListener(WeaponHitFn fn, void* user)
        {
            m_hitFn   = fn;
            m_hitUser = user;
        }

    protected:
        // m_cooldown may sit below zero for one tick: the overshoot past the end of the last
        // cooldown, which the next startCooldown keeps so the fire rate does not depend on dt.
        // A tick that starts with no cooldown clears the overshoot, so idle time is not banked.
        void tickCooldown(float dt)
        {
            if (m_cooldown > 0.0f)
                m_cooldown -= dt;
            else
                m_cooldown = 0.0f;
        }
        void startCooldown(float seconds)
        {
            if (!(seconds > 0.0f))
            {
                m_cooldown = 0.0f;
                return;
            }
            float carry = m_cooldown < 0.0f ? m_cooldown : 0.0f;
            if (carry < -seconds)
                carry = -seconds;
            m_cooldown = seconds + carry;
        }

        void emitHit(const WeaponHit& hit)
        {
            if (m_hitFn)
                m_hitFn(m_hitUser, hit);
        }

        WeaponHitFn m_hitFn   = nullptr;
        void*       m_hitUser = nullptr;
        float       m_cooldown = 0.0f;
    };

} // namespace Dark
