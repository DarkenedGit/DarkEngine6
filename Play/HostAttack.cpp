#include "Play/HostAttack.h"

#include "Math/AABox3f.h"
#include "Math/Sphere3f.h"
#include "Weapons/Weapon.h"

#include <algorithm>
#include <cmath>

namespace Dark
{
    namespace
    {
        float distance(const Math::Vector3f& a, const Math::Vector3f& b)
        {
            return (a - b).Magnitude();
        }

        float reachFor(const HostAttackRules& r, NetAttackKind kind)
        {
            switch (kind)
            {
            case NetAttackKind::Melee:
                return r.meleeReach;
            case NetAttackKind::Ranged:
                return r.rangedReach;
            case NetAttackKind::Takedown:
                return r.takedownReach;
            case NetAttackKind::Parry:
                return r.parryReach;
            default:
                return 0.0f;
            }
        }

        uint32_t cooldownFor(const HostAttackRules& r, NetAttackKind kind)
        {
            switch (kind)
            {
            case NetAttackKind::Melee:
                return r.meleeCooldownTicks;
            case NetAttackKind::Ranged:
                return r.rangedCooldownTicks;
            case NetAttackKind::Takedown:
                return r.takedownCooldownTicks;
            default:
                return 0u;
            }
        }
    } // namespace

    const char* attackVerdictName(AttackVerdict verdict)
    {
        switch (verdict)
        {
        case AttackVerdict::Accepted:
            return "accepted";
        case AttackVerdict::BadKind:
            return "bad kind";
        case AttackVerdict::TargetDead:
            return "target dead";
        case AttackVerdict::TooFar:
            return "too far";
        case AttackVerdict::AimTooFar:
            return "aim origin off the attacker";
        case AttackVerdict::HitTooFar:
            return "hit point off the target";
        case AttackVerdict::Blocked:
            return "no line of sight";
        case AttackVerdict::Cooldown:
            return "cooldown";
        case AttackVerdict::NoParryableHit:
            return "no hit to parry";
        case AttackVerdict::NotFromBehind:
            return "takedown not from behind";
        }
        return "unknown";
    }

    AttackVerdict HostAttackGate::check(const AttackCheck& c)
    {
        const NetAttackKind kind = c.request.kind;
        if (kind == NetAttackKind::None || kind >= NetAttackKind::Count)
            return AttackVerdict::BadKind;
        if (!c.targetAlive)
            return AttackVerdict::TargetDead;
        if (distance(c.attackerPos, c.targetPos) > reachFor(m_rules, kind))
            return AttackVerdict::TooFar;
        const Math::Vector3f lift{ 0.0f, m_rules.eyeHeight, 0.0f };
        Math::Vector3f       from = c.attackerPos + lift;
        Math::Vector3f       to   = c.targetPos + lift;
        if (kind == NetAttackKind::Ranged)
        {
            if (distance(c.request.aimOrigin, c.attackerPos + lift) > m_rules.aimOriginSlack)
                return AttackVerdict::AimTooFar;
            if (distance(c.request.hitPoint, c.targetPos + lift) > m_rules.hitPointSlack)
                return AttackVerdict::HitTooFar;
            from = c.request.aimOrigin;
            to   = c.request.hitPoint;
        }
        else if (kind == NetAttackKind::Melee && distance(c.request.hitPoint, c.targetPos + lift) > m_rules.hitPointSlack)
            return AttackVerdict::HitTooFar;
        if (weaponSegmentBlocked(c.solids, c.solidCount, c.spheres, c.sphereCount, from, to))
            return AttackVerdict::Blocked;

        if (kind == NetAttackKind::Parry)
        {
            const auto hit = m_pawnHits.find(key(c.attacker, c.target));
            if (hit == m_pawnHits.end() || static_cast<int32_t>(c.hostTick - hit->second) > static_cast<int32_t>(m_rules.parryWindowTicks))
                return AttackVerdict::NoParryableHit;
            m_pawnHits.erase(hit);
            return AttackVerdict::Accepted;
        }

        // Cooldowns run on the client's view tick, so delivery jitter does not bunch legal attacks.
        const uint64_t slot = key(c.attacker, static_cast<EntityID>(kind));
        const auto     last = m_lastTick.find(slot);
        if (last != m_lastTick.end() && static_cast<int32_t>(c.request.tick - last->second) < static_cast<int32_t>(cooldownFor(m_rules, kind)))
            return AttackVerdict::Cooldown;
        m_lastTick[slot] = c.request.tick;
        return AttackVerdict::Accepted;
    }

    float HostAttackGate::capDamage(NetAttackKind kind, float amount) const
    {
        if (!std::isfinite(amount) || amount <= 0.0f)
            return 0.0f;
        if (kind == NetAttackKind::Melee)
            return std::min(amount, m_rules.maxMeleeDamage);
        if (kind == NetAttackKind::Ranged)
            return std::min(amount, m_rules.maxRangedDamage);
        return 0.0f;
    }

    void HostAttackGate::noteHitOnPawn(EntityID pawn, EntityID source, uint32_t hostTick)
    {
        if (pawn != 0 && source != 0)
            m_pawnHits[key(pawn, source)] = hostTick;
    }

    void HostAttackGate::forget(EntityID attacker)
    {
        for (auto it = m_lastTick.begin(); it != m_lastTick.end();)
            it = (static_cast<EntityID>(it->first >> 32) == attacker) ? m_lastTick.erase(it) : std::next(it);
        for (auto it = m_pawnHits.begin(); it != m_pawnHits.end();)
            it = (static_cast<EntityID>(it->first >> 32) == attacker) ? m_pawnHits.erase(it) : std::next(it);
    }

    void HostAttackGate::clear()
    {
        m_lastTick.clear();
        m_pawnHits.clear();
    }

} // namespace Dark
