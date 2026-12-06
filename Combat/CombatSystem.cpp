#include "Combat/CombatSystem.h"

#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Character/HitReaction.h"
#include "Combat/ArmorComponent.h"
#include "Combat/ArmorPieces.h"
#include "Combat/ArmorStats.h"
#include "Combat/DefenseComponent.h"
#include "Combat/HitVolumes.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/PlayerMode.h"
#include "Combat/PoiseComponent.h"
#include "Combat/RemoteAuthority.h"
#include "Combat/StatusDef.h"
#include "Combat/StatusEffectComponent.h"
#include "Combat/StatusId.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/MathHelper.h"
#include "Scene/EntityCombat.h"


namespace Dark::Combat
{
    using Math::Vector3f;

    void punishParry(World& world, const DamageEvent& ev, DefenseComponent* defense, bool charged);

    Vector3f facingFromYaw(float yawRad)
    {
        return Vector3f{ sinf(yawRad), 0.0f, cosf(yawRad) };
    }

    bool isInsideBlockArc(const Vector3f& hitDir, const Vector3f& facingFlat, float blockArcDeg)
    {
        Vector3f incoming = hitDir;
        incoming.y        = 0.0f;
        Vector3f face     = facingFlat;
        face.y            = 0.0f;
        if (incoming.MagnitudeSqrd() < 1.0e-8f || face.MagnitudeSqrd() < 1.0e-8f)
            return false;
        incoming.Normalize();
        face.Normalize();
        // Defender faces the attacker when facing ≈ -incoming.
        const Vector3f fromAttacker = -incoming;
        const float    halfArcRad   = Math::DegreesToRadians(Math::Max(0.0f, blockArcDeg) * 0.5f);
        const float    minDot       = cosf(halfArcRad);
        return face.Dot(fromAttacker) >= minDot;
    }

    ResolveResult CombatSystem::resolve(World& world, const DamageEvent& ev, ArmorBreak* armorBreak)
    {
        ResolveResult r{};
        if (armorBreak)
            *armorBreak = {};
        if (!ev.target.valid() || !world.alive(ev.target))
        {
            r.filtered = true;
            return r;
        }
        const bool dot = (ev.flags & DamageFlags::DotTick) != 0;
        if (ev.source.valid() && ev.source.id() == ev.target.id() && !dot)
        {
            r.filtered = true;
            return r;
        }

        // Another peer resolves this body against its own block, parry and armor state.
        if (const RemoteAuthorityComponent* remote = world.get<RemoteAuthorityComponent>(ev.target))
        {
            if (remote->forward)
                remote->forward(world, ev, remote->user);
            r.filtered  = true;
            r.forwarded = remote->forward != nullptr;
            return r;
        }

        DefenseComponent* defense = world.get<DefenseComponent>(ev.target);
        if (defense && (ev.flags & DamageFlags::SameTeamOk) == 0 && defense->team != 0 && ev.teamSource != 0
            && defense->team == ev.teamSource)
        {
            r.filtered = true;
            return r;
        }

        // God and Reaper must run before resolveDirect. Dot ticks apply damage in that
        // function before the iframe check, and hit reactions are applied there too.
        if (const PlayerModeComponent* mode = world.get<PlayerModeComponent>(ev.target))
        {
            if (mode->godMode || mode->reaperMode)
            {
                if (mode->reaperMode && ev.source.valid() && world.alive(ev.source) && ev.source.id() != ev.target.id())
                {
                    if (HealthComponent* attackerHp = world.get<HealthComponent>(ev.source))
                    {
                        if (attackerHp->health.alive())
                            attackerHp->health.applyDamage(attackerHp->health.maxHp());
                    }
                    if (JumpAttackComponent* jac = world.get<JumpAttackComponent>(ev.source))
                        jac->jump.cancel(JumpAttackCancel::ForceIdle);
                    if (HitReactionComponent* attackerHit = world.get<HitReactionComponent>(ev.source))
                    {
                        attackerHit->hit.reset();
                        if (HitVolumesComponent* volumes = world.get<HitVolumesComponent>(ev.source))
                            clearHitPartState(*volumes);
                    }
                }
                r.iframe = true;
                return r;
            }
        }

        HealthComponent*       hpComp  = world.get<HealthComponent>(ev.target);
        HitReactionComponent*  hrComp  = world.get<HitReactionComponent>(ev.target);
        ArmorComponent*        armor   = world.get<ArmorComponent>(ev.target);
        PoiseComponent*        poise   = world.get<PoiseComponent>(ev.target);
        StatusEffectComponent* status  = world.get<StatusEffectComponent>(ev.target);

        Health*      health = hpComp ? &hpComp->health : nullptr;
        HitReaction* hitRx  = hrComp ? &hrComp->hit : nullptr;
        Vector3f     facing = facingFromYaw(defense ? defense->facingYawRad : 0.0f);
        const float  maxHp  = health ? health->maxHp() : 100.0f;

        const bool chargedParry = defense && defense->chargedParry;
        const TransformComponent* targetXf = world.get<TransformComponent>(ev.target);
        const TransformComponent* attackerXf = nullptr;
        if (ev.source.valid() && world.alive(ev.source))
            attackerXf = world.get<TransformComponent>(ev.source);
        const Vector3f knock = partKnockbackDirection(ev.part, attackerXf, ev.hitPoint, ev.hitDir);
        ArmorPiecesComponent* pieces = world.get<ArmorPiecesComponent>(ev.target);
        r = resolveDirect(ev, health, hitRx, defense, armor, poise, status, &facing, maxHp, &knock, pieces,
                          targetXf ? &targetXf->position : nullptr, targetXf ? &targetXf->rotation : nullptr, armorBreak);
        if (r.parried)
            punishParry(world, ev, defense, chargedParry);
        // resolveDirect does not touch hit volumes. One note here covers jump, melee release, and editor shots.
        if (partHitLanded(r) && ev.part != HitPart::None && health && health->alive())
        {
            if (HitVolumesComponent* volumes = world.get<HitVolumesComponent>(ev.target))
                noteLandedPartHit(*volumes, ev.part);
        }
        return r;
    }

    void punishParry(World& world, const DamageEvent& ev, DefenseComponent* defense, bool charged)
    {
        if (!ev.source.valid() || !world.alive(ev.source) || ev.source.id() == ev.target.id())
            return;

        const EntityCombat& parryCombat = entityCombatProfile(world, ev.target);
        const float parryStun = (defense && defense->parryStunSeconds > 0.0f) ? defense->parryStunSeconds : parryCombat.parryStun;
        float       slamStun  = (defense && defense->chargedParryStunSeconds > 0.0f) ? defense->chargedParryStunSeconds : parryCombat.chargedParryStun;
        if (slamStun <= parryStun)
            slamStun = parryStun + 0.50f;

        const float dur = charged ? slamStun : parryStun;
        Vector3f    push{ -ev.hitDir.x, 0.0f, -ev.hitDir.z };
        if (push.MagnitudeSqrd() < 1.0e-8f)
            push = Vector3f{ 0.0f, 0.0f, -1.0f };
        else
            push.Normalize();

        if (StatusEffectComponent* st = world.get<StatusEffectComponent>(ev.source))
        {
            if (charged)
                st->applyCc(CcCategory::Knockdown, dur, true, static_cast<uint8_t>(StatusId::Knockdown), parryCombat.chargedParryKnockback, ev.target);
            else
                st->applyCc(CcCategory::Stun, dur, true, static_cast<uint8_t>(StatusId::Stun), 1.0f, ev.target);
        }

        if (HitReactionComponent* hr = world.get<HitReactionComponent>(ev.source))
        {
            HitReactionSettings saved = hr->hit.settings();
            HitReactionSettings slam = saved;
            slam.stunSeconds       = dur;
            slam.knockbackDistance = charged ? parryCombat.chargedParryKnockback : parryCombat.parryKnockback;
            slam.knockbackSeconds  = charged ? parryCombat.chargedParryKnockSeconds : parryCombat.parryKnockSeconds;
            slam.horizontalOnly    = true;
            hr->hit.setSettings(slam);
            hr->hit.apply(push);
            hr->hit.setSettings(saved);
        }

        if (defense)
            defense->chargedParry = false;
    }

    ResolveResult CombatSystem::resolveDirect(const DamageEvent& ev,
                                              Health* health,
                                              HitReaction* hitReaction,
                                              DefenseComponent* defense,
                                              ArmorComponent* armor,
                                              PoiseComponent* poise,
                                              StatusEffectComponent* status,
                                              const Vector3f* targetFacingFlat,
                                              float maxHpForSeverity,
                                              const Vector3f* knockDirection,
                                              ArmorPiecesComponent* armorPieces,
                                              const Vector3f* armorOwnerPos,
                                              const Math::Quaternion* armorOwnerRot,
                                              ArmorBreak* armorBreak)
    {
        ResolveResult r{};

        if (ev.amount < 0.0f)
        {
            r.filtered = true;
            return r;
        }
        if (health && !health->alive())
        {
            r.filtered = true;
            return r;
        }

        const bool dot = (ev.flags & DamageFlags::DotTick) != 0;
        if (dot)
        {
            float dmg = ev.amount;
            const bool ignoreArmor = (ev.flags & DamageFlags::IgnoresArmor) != 0;
            ArmorStats stats{};
            if (armor)
                stats = armor->stats;
            dmg = mitigateTyped(dmg, ev.type, stats, ev.armorPen, ignoreArmor);
            if (dmg < 0.0f)
                dmg = 0.0f;

            bool killed = false;
            if (health && dmg > 0.0f)
                killed = health->applyDamage(dmg);
            r.killed      = killed;
            r.finalDamage = dmg;
            r.applied     = true;
            r.severity    = killed ? Severity::Fatal : Severity::Tick;
            return r;
        }

        if (defense && defense->inIFrame())
        {
            r.iframe = true;
            return r;
        }

        Vector3f facing{ 0.0f, 0.0f, 1.0f };
        if (targetFacingFlat)
            facing = *targetFacingFlat;

        const bool downed   = status && status->knockedDown();
        const bool canParry = (ev.flags & DamageFlags::CanParry) != 0;
        const bool canBlock = (ev.flags & DamageFlags::CanBlock) != 0;

        if (canParry && !downed && defense && defense->inParryWindow()
            && isInsideBlockArc(ev.hitDir, facing, defense->blockArcDeg))
        {
            r.parried  = true;
            r.applied  = true;
            r.severity = Severity::Tick;
            defense->parrying        = false;
            defense->parryWindowLeft = 0.0f;
            return r;
        }

        float dmg = ev.amount;

        if (canBlock && !downed && defense && defense->blocking
            && isInsideBlockArc(ev.hitDir, facing, defense->blockArcDeg))
        {
            if (defense->stamina >= defense->blockStaminaCost)
            {
                defense->stamina -= defense->blockStaminaCost;
                const ArmorStats& stats = armor ? armor->stats : ArmorStats{};
                const float       mit   = Math::Clamp(stats.blockMitigation, 0.0f, 1.0f);
                dmg *= mit;
                r.blocked = true;
            }
        }

        // A block already reduced the hit. Spending a piece after resolve would leave that reduction unused.
        if (!r.blocked && armorPieces && armorOwnerPos && armorOwnerRot)
        {
            ArmorBreak unused{};
            ArmorBreak& broke = armorBreak ? *armorBreak : unused;
            dmg = absorbArmorHit(*armorPieces, *armorOwnerPos, *armorOwnerRot, ev.hitPoint, ev.hitDir, dmg, broke, ev.part,
                                 usesFlatArmor(armor), ev.flags, ev.type);
        }

        const bool ignoreArmor = (ev.flags & DamageFlags::IgnoresArmor) != 0;
        ArmorStats stats{};
        if (armor)
            stats = armor->stats;
        dmg = mitigateTyped(dmg, ev.type, stats, ev.armorPen, ignoreArmor);
        if (dmg < 0.0f)
            dmg = 0.0f;

        bool poiseBroke = false;
        if (poise && ev.poiseDamage > 0.0f)
            poiseBroke = poise->applyPoiseDamage(ev.poiseDamage);
        r.poiseBroke = poiseBroke;

        bool killed = false;
        if (health && dmg > 0.0f)
            killed = health->applyDamage(dmg);
        r.killed      = killed;
        r.finalDamage = dmg;
        r.applied     = true;

        const bool mappedKnockdown = (ev.flags & DamageFlags::Knockdown) != 0;
        const bool hadShock        = status && status->has(StatusId::Shock);
        const EntityCombat& actorCombat = combatProfileForId("core:player");
        if (status && !r.blocked)
        {
            if (ev.statusId != 0)
            {
                r.ccDuration = status->applyStatus(static_cast<StatusId>(ev.statusId), ev.statusDuration, ev.statusMagnitude, ev.source);
            }
            else if ((ev.flags & (DamageFlags::SoftCc | DamageFlags::HardCc | DamageFlags::Knockdown)) != 0)
            {
                CcCategory cat        = CcCategory::Root;
                bool       hard       = false;
                StatusId   durationId = StatusId::Root;
                if (mappedKnockdown)
                {
                    cat        = CcCategory::Knockdown;
                    hard       = true;
                    durationId = StatusId::Knockdown;
                }
                else if ((ev.flags & DamageFlags::HardCc) != 0)
                {
                    cat        = CcCategory::Stun;
                    hard       = true;
                    durationId = StatusId::Stun;
                }
                const StatusDef* row = statusDef(durationId);
                const float catalogDur = row ? row->defaultDuration : 0.0f;
                const float dur = ev.statusDuration > 0.0f ? ev.statusDuration : catalogDur;
                r.ccDuration    = status->applyCc(cat, dur, hard, ev.statusId, ev.statusMagnitude, ev.source);
            }
        }

        const float maxHp = maxHpForSeverity > 1.0e-6f ? maxHpForSeverity : 100.0f;
        const float norm  = dmg / maxHp;
        r.severity        = severityFromNormalized(norm, poiseBroke, killed);

        if (hitReaction && !r.blocked && !ev.skipHitReaction)
        {
            const Vector3f& reactionDir = knockDirection ? *knockDirection : ev.hitDir;
            const bool hyper        = poise && poise->hyperArmor;
            const bool knockdownHit = (ev.statusId == 0 && mappedKnockdown)
                || static_cast<StatusId>(ev.statusId) == StatusId::Knockdown;
            const bool shockApplied = static_cast<StatusId>(ev.statusId) == StatusId::Shock && r.ccDuration > 0.0f && !hadShock;
            if (knockdownHit && r.ccDuration > 0.0f)
            {
                if (!hyper)
                {
                    HitReactionSettings kd{};
                    kd.stunSeconds       = r.ccDuration;
                    kd.knockbackDistance = ev.statusMagnitude > 0.0f ? ev.statusMagnitude : actorCombat.chargedParryKnockback;
                    kd.knockbackSeconds  = actorCombat.chargedParryKnockSeconds;
                    kd.horizontalOnly    = true;
                    hitReaction->setSettings(kd);
                    hitReaction->apply(reactionDir);
                }
            }
            else if (shockApplied && !hyper)
            {
                HitReactionSettings hitch{};
                hitch.stunSeconds       = actorCombat.shockHitch;
                hitch.knockbackDistance = 0.0f;
                hitch.knockbackSeconds  = 0.0f;
                hitch.horizontalOnly    = true;
                hitReaction->setSettings(hitch);
                hitReaction->apply(reactionDir);
            }
            else if ((r.severity != Severity::Tick || ev.knockbackMetres > 0.0f) && !hyper)
            {
                HitReactionSettings shove = hitReactionForSeverity(r.severity);
                if (ev.knockbackMetres > 0.0f)
                {
                    shove.knockbackDistance = ev.knockbackMetres;
                    if (ev.knockbackSeconds > 0.0f)
                        shove.knockbackSeconds = ev.knockbackSeconds;
                }
                hitReaction->setSettings(shove);
                hitReaction->apply(reactionDir);
            }
        }

        return r;
    }

} // namespace Dark::Combat
