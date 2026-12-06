#include "Play/ReplicatedActors.h"

#include "AI/AiComponents.h"
#include "Animation/AnimGraphComponent.h"
#include "Animation/Locomotion.h"
#include "Character/HealthComponent.h"
#include "Character/HitReaction.h"
#include "Combat/DamageTypes.h"
#include "Combat/HitPart.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/RemoteAuthority.h"
#include "Combat/StatusId.h"
#include "ECS/Components.h"
#include "ECS/World.h"

#include <cmath>
#include <cstring>

namespace Dark
{
    namespace
    {
        // The swing clip starts this long before the hit lands; earlier in the windup the graph holds the windup pose.
        constexpr float kSwingLeadSec = 0.12f;
        // A replica's max health may differ from the client's archetype card by float noise only.
        constexpr float kMaxHealthEpsilon = 1.0e-3f;
    } // namespace

    void applyNpcAnimInputs(AnimGraphComponent& ag, const Math::Quaternion& facing, const NpcAnimInputs& in)
    {
        ag.graph.setBool("dead", !in.alive);
        LocomotionSample loco{};
        if (in.alive)
            loco = locomotionSample(in.planarVelocity, facing);
        ag.graph.setFloat("speed", loco.speed);
        ag.graph.setFloat("strafe", loco.strafe);
        const char* clip = ag.graph.player().clipName();
        if (!in.wolf)
            ag.graph.setPlaybackScale(locomotionPlaybackScale(clip ? clip : "", loco.speed));
        if (!in.alive || in.windup <= 0.0f)
            return;
        if (in.wolf || in.windup < kSwingLeadSec)
        {
            if (!clip || (std::strcmp(clip, "SwingSword") != 0 && std::strcmp(clip, "Bite") != 0 && std::strcmp(clip, "Die") != 0 && std::strcmp(clip, "Jump") != 0))
                ag.graph.setTrigger("swing");
        }
        else if (!clip || (std::strcmp(clip, "SwingWindup") != 0 && std::strcmp(clip, "SwingSword") != 0))
            ag.graph.setTrigger("windup");
    }

    bool sampleReplicatedActor(World& world, Entity e, NetActorSample& out)
    {
        const AiAgentComponent* ai = world.get<AiAgentComponent>(e);
        const HealthComponent*  hp = world.get<HealthComponent>(e);
        if (!ai || !hp)
            return false;
        out.health         = hp->health.hp();
        out.maxHealth      = hp->health.maxHp();
        out.dead           = !hp->health.alive();
        out.planarVelocity = out.dead ? Math::Vector3f::ZERO : Math::Vector3f(ai->planarVelocity.x, 0.0f, ai->planarVelocity.z);
        out.windup         = out.dead ? 0.0f : ai->meleeWindup;
        const JumpAttackComponent* jac = world.get<JumpAttackComponent>(e);
        out.jumping        = !out.dead && jac && jac->jump.busy();
        const HitReactionComponent* hr = world.get<HitReactionComponent>(e);
        out.staggered      = !out.dead && hr && (hr->hit.stunned() || hr->hit.knockingBack());
        return true;
    }

    void markReplicaActor(World& world, Entity e, bool wolf)
    {
        if (!e.valid() || !world.alive(e))
            return;
        if (!world.has<Combat::RemoteAuthorityComponent>(e))
            world.emplace<Combat::RemoteAuthorityComponent>(e);
        ReplicaActorComponent replica;
        replica.wolf = wolf;
        world.emplace<ReplicaActorComponent>(e, replica);
    }

    bool isReplicaActor(World& world, Entity e)
    {
        return e.valid() && world.has<ReplicaActorComponent>(e);
    }

    bool applyReplicatedActor(World& world, Entity e, const NetActorState& state)
    {
        ReplicaActorComponent* replica = e.valid() ? world.get<ReplicaActorComponent>(e) : nullptr;
        if (!replica)
            return false;
        const NetActorSample& s = state.sample;
        if (HealthComponent* hc = world.get<HealthComponent>(e))
        {
            if (s.maxHealth >= 1.0f && std::fabs(hc->health.maxHp() - s.maxHealth) > kMaxHealthEpsilon)
            {
                HealthSettings settings = hc->health.settings();
                settings.maxHp          = s.maxHealth;
                hc->health              = Health(settings);
            }
            hc->health.restore(s.dead ? 0.0f : s.health, 0.0f);
        }
        if (s.jumping && !replica->jumping)
            replica->jumpEdge = true;
        if (s.staggered && !replica->staggered)
            replica->staggerEdge = true;
        replica->planarVelocity = s.planarVelocity;
        replica->windup         = s.windup;
        replica->dead           = s.dead;
        replica->jumping        = s.jumping;
        replica->staggered      = s.staggered;
        replica->tick           = state.tick;
        return true;
    }

    bool netReadReplicatedActor(World& world, Entity e, NetActorSample& out, void*)
    {
        return sampleReplicatedActor(world, e, out);
    }

    void netApplyReplicatedActor(World& world, Entity e, NetId, const NetActorState& state, void*)
    {
        applyReplicatedActor(world, e, state);
    }

    void driveReplicaActorAnims(World& world)
    {
        world.each<ReplicaActorComponent>([&](Entity e, ReplicaActorComponent& replica) {
            AnimGraphComponent*       ag = world.get<AnimGraphComponent>(e);
            const TransformComponent* xf = world.get<TransformComponent>(e);
            if (!ag || !ag->graphDef || !xf)
                return;
            NpcAnimInputs in;
            in.alive          = !replica.dead;
            in.planarVelocity = replica.planarVelocity;
            in.windup         = replica.windup;
            in.wolf           = replica.wolf;
            applyNpcAnimInputs(*ag, xf->rotation, in);
            if (in.alive && replica.jumpEdge)
                ag->graph.setTrigger("jump_attack");
            if (in.alive && replica.staggerEdge)
                ag->graph.setTrigger("hit");
            replica.jumpEdge    = false;
            replica.staggerEdge = false;
        });
    }

    NetPawnDamage toNetPawnDamage(const Combat::DamageEvent& ev, NetId source)
    {
        NetPawnDamage d;
        d.source           = source;
        d.type             = static_cast<uint8_t>(ev.type);
        d.part             = static_cast<uint8_t>(ev.part);
        d.statusId         = ev.statusId;
        d.teamSource       = ev.teamSource;
        d.flags            = ev.flags;
        d.skipHitReaction  = ev.skipHitReaction;
        d.amount           = ev.amount;
        d.poiseDamage      = ev.poiseDamage;
        d.armorPen         = ev.armorPen;
        d.hitPoint         = ev.hitPoint;
        d.hitDir           = ev.hitDir;
        d.statusMagnitude  = ev.statusMagnitude;
        d.statusDuration   = ev.statusDuration;
        d.knockbackMetres  = ev.knockbackMetres;
        d.knockbackSeconds = ev.knockbackSeconds;
        return d;
    }

    Combat::DamageEvent fromNetPawnDamage(const NetPawnDamage& d, Entity target, Entity source)
    {
        Combat::DamageEvent ev;
        ev.source           = source;
        ev.target           = target;
        ev.type             = d.type < static_cast<uint8_t>(Combat::DamageType::Count) ? static_cast<Combat::DamageType>(d.type) : Combat::DamageType::Laceration;
        ev.part             = d.part <= static_cast<uint8_t>(Combat::HitPart::Waist) ? static_cast<Combat::HitPart>(d.part) : Combat::HitPart::None;
        ev.statusId         = d.statusId < static_cast<uint8_t>(Combat::kStatusIdCount) ? d.statusId : 0;
        ev.teamSource       = d.teamSource;
        ev.flags            = d.flags;
        ev.skipHitReaction  = d.skipHitReaction;
        ev.amount           = d.amount;
        ev.poiseDamage      = d.poiseDamage;
        ev.armorPen         = d.armorPen;
        ev.hitPoint         = d.hitPoint;
        ev.hitDir           = d.hitDir;
        ev.statusMagnitude  = d.statusMagnitude;
        ev.statusDuration   = d.statusDuration;
        ev.knockbackMetres  = d.knockbackMetres;
        ev.knockbackSeconds = d.knockbackSeconds;
        return ev;
    }
    bool applyPawnVital(World& world, Entity pawn, float hp)
    {
        if (!pawn.valid() || !world.alive(pawn) || !std::isfinite(hp))
            return false;
        HealthComponent* hc = world.get<HealthComponent>(pawn);
        if (!hc)
            return false;
        hc->health.restore(hp, hc->health.timeSinceDamage());
        return true;
    }

} // namespace Dark
