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

        // Melee and ranged requests share one cooldown slot, keyed as the melee kind.
        NetAttackKind cooldownSlotKind(NetAttackKind kind)
        {
            return kind == NetAttackKind::Ranged ? NetAttackKind::Melee : kind;
        }

        bool validWeaponValue(float v)
        {
            return std::isfinite(v) && v > 0.0f;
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
        case AttackVerdict::WrongWeapon:
            return "weapon not in hand";
        case AttackVerdict::DamageMismatch:
            return "claimed damage above the weapon's";
        }
        return "unknown";
    }

    void HostAttackGate::setWeapons(const HostWeaponStats& stats)
    {
        if (validWeaponValue(stats.meleeDamage))
            m_weapons.meleeDamage = stats.meleeDamage;
        if (validWeaponValue(stats.meleeRange))
            m_weapons.meleeRange = stats.meleeRange;
        if (validWeaponValue(stats.rangedDamage))
            m_weapons.rangedDamage = stats.rangedDamage;
        if (validWeaponValue(stats.rangedRange))
            m_weapons.rangedRange = stats.rangedRange;
        if (validWeaponValue(stats.chargedScale))
            m_weapons.chargedScale = stats.chargedScale;
        m_rules.meleeReach  = m_weapons.meleeRange + m_rules.meleeReachSlack;
        m_rules.rangedReach = m_weapons.rangedRange + m_rules.rangedReachSlack;
    }

    void HostAttackGate::setTuning(const WeaponTuning& tuning)
    {
        m_rules.meleeReachSlack         = tuning.swordReachSlack;
        m_rules.rangedReachSlack        = tuning.rifleReachSlack;
        m_rules.meleeCooldownTicks      = tuning.sharedCooldownTicks;
        m_rules.rangedCooldownTicks     = tuning.sharedCooldownTicks;
        m_rules.chargedCooldownTicks    = tuning.chargedSpacingTicks;
        m_rules.damageTolerance         = tuning.damageTolerance;
        m_rules.weaponSwitchGraceTicks  = tuning.weaponSwitchGraceTicks;
        m_rules.rangedFlightTicks       = tuning.rifleFlightTicks;
        m_rules.meleeReach              = m_weapons.meleeRange + m_rules.meleeReachSlack;
        m_rules.rangedReach             = m_weapons.rangedRange + m_rules.rangedReachSlack;
    }

    AttackVerdict HostAttackGate::check(const AttackCheck& c)
    {
        const NetAttackKind kind = c.request.kind;
        if (kind == NetAttackKind::None || kind >= NetAttackKind::Count)
            return AttackVerdict::BadKind;
        if (kind == NetAttackKind::Melee || kind == NetAttackKind::Ranged)
        {
            // The weapon is the one the owner reports holding. A report that changed within the grace
            // window cannot say which weapon this request left from, so either kind passes then.
            const uint8_t held = kind == NetAttackKind::Melee ? NetWeaponSlot::Melee : NetWeaponSlot::Projectile;
            const int32_t since        = static_cast<int32_t>(c.hostTick - c.weaponSlotTick);
            const bool    recentSwitch = c.weaponSlotTick != 0 && since >= 0 && since <= static_cast<int32_t>(m_rules.weaponSwitchGraceTicks);
            // A ranged request is sent when the round lands. The round may have left while the rifle was
            // in hand and landed after a switch, so a Ranged request also passes for the flight time
            // after the hand last left the rifle. A melee request does not get that window.
            bool inFlight = false;
            if (kind == NetAttackKind::Ranged && c.riflePutAway)
            {
                const int32_t sinceLeft = static_cast<int32_t>(c.hostTick - c.riflePutAwayTick);
                inFlight                = sinceLeft >= 0 && sinceLeft <= static_cast<int32_t>(m_rules.rangedFlightTicks);
            }
            if (c.weaponSlot != held && !recentSwitch && !inFlight)
                return AttackVerdict::WrongWeapon;
            // Negated so a NaN claim fails too.
            const bool charged = (c.request.flags & NetAttackFlags::Charged) != 0;
            if (!(c.request.amount <= damageFor(kind, charged) * (1.0f + m_rules.damageTolerance)))
                return AttackVerdict::DamageMismatch;
        }
        if (!c.targetAlive)
            return AttackVerdict::TargetDead;
        Math::Vector3f targetPos = c.targetPos;
        // Takedowns use the arrival pose: awareness and facing are current, so reach and LOS must be too.
        if (kind != NetAttackKind::Takedown)
            poseAt(c.target, rewindTick(c.request.tick, c.hostTick), targetPos);
        // Takedown reach matches takedownAllowed: horizontal distance plus a height cap.
        // A 3D body-centre cap would refuse a stair step that the facing test would allow.
        if (kind == NetAttackKind::Takedown)
        {
            const float dx = c.attackerPos.x - targetPos.x;
            const float dz = c.attackerPos.z - targetPos.z;
            if (dx * dx + dz * dz > m_rules.takedownReach * m_rules.takedownReach ||
                std::fabs(c.attackerPos.y - targetPos.y) > m_rules.takedownHeight)
                return AttackVerdict::TooFar;
        }
        else if (distance(c.attackerPos, targetPos) > reachFor(m_rules, kind))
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
            // The client segment is only a claimed path. Slack balls can place both ends on one
            // side of a wall, and weaponSegmentBlocked treats a segment under 5 cm as clear.
            if (weaponSegmentBlocked(c.solids, c.solidCount, c.spheres, c.sphereCount, c.request.aimOrigin, c.request.hitPoint))
                return AttackVerdict::Blocked;
        }
        else if (kind == NetAttackKind::Melee && distance(c.request.hitPoint, targetPos + lift) > m_rules.hitPointSlack)
            return AttackVerdict::HitTooFar;
        // Host chest to host chest always: a ranged claim must not skip the space between the bodies.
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

        // View-tick cooldown absorbs delivery jitter; host-tick cooldown stops a burst of
        // increasing stamps inside the 20-tick age window from landing faster than the cooldown.
        const uint64_t slot = key(c.attacker, static_cast<EntityID>(cooldownSlotKind(kind)));
        const auto     last = m_last.find(slot);
        uint32_t       cd   = cooldownFor(m_rules, kind);
        if ((kind == NetAttackKind::Melee || kind == NetAttackKind::Ranged) && (c.request.flags & NetAttackFlags::Charged) != 0)
            cd = std::max(cd, m_rules.chargedCooldownTicks);
        if (last != m_last.end())
        {
            if (static_cast<int32_t>(c.request.tick - last->second.viewTick) < static_cast<int32_t>(cd))
                return AttackVerdict::Cooldown;
            if (static_cast<int32_t>(c.hostTick - last->second.hostTick) < static_cast<int32_t>(cd))
                return AttackVerdict::Cooldown;
        }
        // Facing and alertness are checked after this, so a takedown does not occupy the slot yet.
        if (kind != NetAttackKind::Takedown)
            m_last[slot] = LastAttack{ c.request.tick, c.hostTick };
        return AttackVerdict::Accepted;
    }

    float HostAttackGate::damageFor(NetAttackKind kind, bool charged) const
    {
        float base = 0.0f;
        if (kind == NetAttackKind::Melee)
            base = m_weapons.meleeDamage;
        else if (kind == NetAttackKind::Ranged)
            base = m_weapons.rangedDamage;
        else
            return 0.0f;
        return charged ? base * m_weapons.chargedScale : base;
    }

    void HostAttackGate::noteHitOnPawn(EntityID pawn, EntityID source, uint32_t hostTick)
    {
        if (pawn != 0 && source != 0)
            m_pawnHits[key(pawn, source)] = hostTick;
    }

    void HostAttackGate::noteAccepted(EntityID attacker, NetAttackKind kind, uint32_t viewTick, uint32_t hostTick)
    {
        if (attacker == 0 || kind == NetAttackKind::None || kind >= NetAttackKind::Count || kind == NetAttackKind::Parry)
            return;
        m_last[key(attacker, static_cast<EntityID>(cooldownSlotKind(kind)))] = LastAttack{ viewTick, hostTick };
    }

    void HostAttackGate::forget(EntityID attacker)
    {
        for (auto it = m_last.begin(); it != m_last.end();)
            it = (static_cast<EntityID>(it->first >> 32) == attacker) ? m_last.erase(it) : std::next(it);
        for (auto it = m_pawnHits.begin(); it != m_pawnHits.end();)
            it = (static_cast<EntityID>(it->first >> 32) == attacker) ? m_pawnHits.erase(it) : std::next(it);
    }

    void HostAttackGate::clear()
    {
        m_last.clear();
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
