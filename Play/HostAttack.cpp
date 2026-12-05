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
        Math::Vector3f targetPos = c.targetPos;
        poseAt(c.target, rewindTick(c.request.tick, c.hostTick), targetPos);
        if (distance(c.attackerPos, targetPos) > reachFor(m_rules, kind))
            return AttackVerdict::TooFar;
        const Math::Vector3f lift{ 0.0f, m_rules.eyeHeight, 0.0f };
        Math::Vector3f       from = c.attackerPos + lift;
        Math::Vector3f       to   = targetPos + lift;
        if (kind == NetAttackKind::Ranged)
        {
            if (distance(c.request.aimOrigin, c.attackerPos + lift) > m_rules.aimOriginSlack)
                return AttackVerdict::AimTooFar;
            if (distance(c.request.hitPoint, targetPos + lift) > m_rules.hitPointSlack)
                return AttackVerdict::HitTooFar;
            from = c.request.aimOrigin;
            to   = c.request.hitPoint;
        }
        else if (kind == NetAttackKind::Melee && distance(c.request.hitPoint, targetPos + lift) > m_rules.hitPointSlack)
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
        m_poses.clear();
    }

    void HostAttackGate::recordPose(EntityID actor, uint32_t hostTick, const Math::Vector3f& pos)
    {
        if (actor == 0 || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            return;
        PoseRing& ring = m_poses[actor];
        // Re-recording a tick overwrites it rather than spending a slot.
        if (ring.count > 0)
        {
            const uint32_t last = (ring.next + kPoseHistoryCap - 1) % kPoseHistoryCap;
            if (ring.ticks[last] == hostTick)
            {
                ring.pos[last] = pos;
                return;
            }
        }
        ring.ticks[ring.next] = hostTick;
        ring.pos[ring.next]   = pos;
        ring.next             = (ring.next + 1) % kPoseHistoryCap;
        ring.count            = std::min(ring.count + 1, kPoseHistoryCap);
    }

    void HostAttackGate::prunePoses(uint32_t hostTick)
    {
        const uint32_t window = std::min(m_rules.rewindTicks, kPoseHistoryCap - 1);
        for (auto it = m_poses.begin(); it != m_poses.end();)
        {
            const PoseRing& ring = it->second;
            const uint32_t  last = (ring.next + kPoseHistoryCap - 1) % kPoseHistoryCap;
            const bool      gone = ring.count == 0 || static_cast<int32_t>(hostTick - ring.ticks[last]) > static_cast<int32_t>(window);
            it = gone ? m_poses.erase(it) : std::next(it);
        }
    }

    uint32_t HostAttackGate::rewindTick(uint32_t viewTick, uint32_t hostTick) const
    {
        const uint32_t window = std::min(m_rules.rewindTicks, kPoseHistoryCap - 1);
        const int32_t  back   = static_cast<int32_t>(hostTick - viewTick);
        if (back <= 0)
            return hostTick;
        if (back > static_cast<int32_t>(window))
            return hostTick - window;
        return viewTick;
    }

    bool HostAttackGate::poseAt(EntityID actor, uint32_t tick, Math::Vector3f& out) const
    {
        const auto it = m_poses.find(actor);
        if (it == m_poses.end() || it->second.count == 0)
            return false;
        const PoseRing& ring = it->second;
        uint32_t        best = kPoseHistoryCap;
        uint32_t        gap  = 0;
        for (uint32_t i = 0; i < ring.count; ++i)
        {
            const int32_t  d   = static_cast<int32_t>(ring.ticks[i] - tick);
            const uint32_t abs = static_cast<uint32_t>(d < 0 ? -d : d);
            // Ties go to the older pose: the client has seen it.
            if (best == kPoseHistoryCap || abs < gap || (abs == gap && d < 0))
            {
                best = i;
                gap  = abs;
            }
        }
        out = ring.pos[best];
        return true;
    }

} // namespace Dark
