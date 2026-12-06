#include "Play/Interaction.h"

#include "AI/AiComponents.h"
#include "Character/HealthComponent.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Gameplay/Inventory.h"
#include "Gameplay/PowerComponents.h"
#include "Play/Carry.h"
#include "Play/ReplicatedActors.h"
#include "Scene/EntityCombat.h"
#include "Weapons/Weapon.h"

#include <cmath>

namespace Dark
{

    void setInteractable(World& world, Entity e, InteractKind kind, float range)
    {
        if (!e.valid() || !world.alive(e))
            return;
        if (InteractableComponent* have = world.get<InteractableComponent>(e))
        {
            have->kind  = kind;
            have->range = range;
            return;
        }
        InteractableComponent mark;
        mark.kind  = kind;
        mark.range = range;
        world.emplace<InteractableComponent>(e, mark);
    }

    void clearInteractable(World& world, Entity e)
    {
        if (e.valid() && world.alive(e) && world.has<InteractableComponent>(e))
            world.remove<InteractableComponent>(e);
    }

    bool isInteractGuard(World& world, Entity e)
    {
        const InteractableComponent* mark = e.valid() ? world.get<InteractableComponent>(e) : nullptr;
        return mark && mark->kind == InteractKind::Guard;
    }

    PlayInteractPick pickInteractable(World& world, Entity player, const Math::Vector3f& eye, const Math::Vector3f& lookIn, float minAim)
    {
        PlayInteractPick best{};
        if (carriedBody(world).valid())
            return best;
        const TransformComponent* pxf = player.valid() ? world.get<TransformComponent>(player) : nullptr;
        if (!pxf)
            return best;
        Math::Vector3f look = lookIn;
        if (look.MagnitudeSqrd() < 1.0e-6f)
            return best;
        look.Normalize();
        float bestAim = minAim;
        auto  consider = [&](PlayInteract kind, Entity e, const Math::Vector3f& at, float range) {
            if (Math::Vector3f{ at.x - pxf->position.x, 0.0f, at.z - pxf->position.z }.MagnitudeSqrd() > range * range)
                return;
            Math::Vector3f to = at - eye;
            if (to.MagnitudeSqrd() < 1.0e-6f)
                return;
            to.Normalize();
            const float aim = look.Dot(to);
            if (aim <= bestAim)
                return;
            bestAim = aim;
            best    = PlayInteractPick{ kind, e };
        };
        world.each<InteractableComponent>([&](Entity e, InteractableComponent& mark) {
            const TransformComponent* xf = world.get<TransformComponent>(e);
            if (mark.kind == InteractKind::Guard)
            {
                const AiAgentComponent* ai = world.get<AiAgentComponent>(e);
                const HealthComponent*  hp = world.get<HealthComponent>(e);
                if (!ai || !hp || !xf || hp->health.alive() || ai->carried)
                    return;
                consider(PlayInteract::Body, e, xf->position, mark.range);
                return;
            }
            if (mark.kind == InteractKind::Power)
            {
                Math::Vector3f at = xf ? xf->position : Math::Vector3f{};
                if (!xf)
                {
                    const PowerBoxComponent* box = world.get<PowerBoxComponent>(e);
                    if (!box)
                        return;
                    at = box->pos;
                }
                consider(PlayInteract::Power, e, at, mark.range);
                return;
            }
            if (!xf)
                return;
            if (mark.kind == InteractKind::Item)
            {
                const ItemPickupComponent* pickup = world.get<ItemPickupComponent>(e);
                if (pickup && !pickup->item.empty())
                    consider(PlayInteract::Item, e, xf->position, mark.range);
                return;
            }
            if (mark.kind == InteractKind::Hide)
            {
                consider(PlayInteract::Hide, e, xf->position + Math::Vector3f{ 0.0f, 1.0f, 0.0f }, mark.range);
                return;
            }
            if (mark.kind == InteractKind::Door)
            {
                consider(PlayInteract::Door, e, xf->position, mark.range);
                return;
            }
            if (mark.kind == InteractKind::Loot)
            {
                const LootComponent* loot = world.get<LootComponent>(e);
                if (loot && itemCount(loot->contents) > 0)
                    consider(PlayInteract::Item, e, xf->position, mark.range);
            }
        });
        return best;
    }

    namespace
    {
        // Standing behind `guardPos` facing `guardForward`, within reach and height, with a clear line.
        bool takedownGeometry(World& world, Entity player, const Math::Vector3f& guardPos, const Math::Vector3f& guardForward, float range, float maxAbsDy, float backDot,
                              const Math::AABox3f* solids, int solidCount, const Math::Sphere3f* spheres, int sphereCount, float* outDistSq)
        {
            const TransformComponent* pxf = player.valid() ? world.get<TransformComponent>(player) : nullptr;
            if (!pxf)
                return false;
            const float          reach = range > 0.0f ? range : kGuardTakedownRange;
            const Math::Vector3f to{ pxf->position.x - guardPos.x, 0.0f, pxf->position.z - guardPos.z };
            const float          d = to.MagnitudeSqrd();
            Math::Vector3f       fwd{ guardForward.x, 0.0f, guardForward.z };
            if (d > reach * reach || d < 1.0e-6f || std::fabs(pxf->position.y - guardPos.y) > maxAbsDy || fwd.MagnitudeSqrd() < 1.0e-6f)
                return false;
            fwd.Normalize();
            if (fwd.Dot(to * (1.0f / std::sqrt(d))) > backDot)
                return false;
            const float          lift = entityCombatProfile(world, player).groundOffset;
            const Math::Vector3f from{ pxf->position.x, pxf->position.y + lift, pxf->position.z };
            const Math::Vector3f toPoint{ guardPos.x, guardPos.y + lift, guardPos.z };
            if (weaponSegmentBlocked(solids, solidCount, spheres, sphereCount, from, toPoint))
                return false;
            if (outDistSq)
                *outDistSq = d;
            return true;
        }
    } // namespace

    bool takedownAllowed(World& world, Entity player, Entity guard, float range, float maxAbsDy, float backDot, const Math::AABox3f* solids, int solidCount,
                         const Math::Sphere3f* spheres, int sphereCount)
    {
        const InteractableComponent* mark = guard.valid() ? world.get<InteractableComponent>(guard) : nullptr;
        const AiAgentComponent*      ai   = guard.valid() ? world.get<AiAgentComponent>(guard) : nullptr;
        const TransformComponent*    gxf  = guard.valid() ? world.get<TransformComponent>(guard) : nullptr;
        const HealthComponent*       hp   = guard.valid() ? world.get<HealthComponent>(guard) : nullptr;
        if (!mark || mark->kind != InteractKind::Guard || !ai || !gxf || !hp || !hp->health.alive() || ai->aware.alertness == AI::Alertness::Alert)
            return false;
        return takedownGeometry(world, player, gxf->position, ai->forward, range, maxAbsDy, backDot, solids, solidCount, spheres, sphereCount, nullptr);
    }

    Entity findTakedownTarget(World& world, Entity player, bool enabled, float range, float maxAbsDy, float backDot, const Math::AABox3f* solids, int solidCount,
                              const Math::Sphere3f* spheres, int sphereCount)
    {
        if (!enabled || carriedBody(world).valid())
            return {};
        Entity best{};
        float  bestD = 0.0f;
        world.each<InteractableComponent>([&](Entity e, InteractableComponent& mark) {
            if (mark.kind != InteractKind::Guard)
                return;
            const AiAgentComponent*   ai  = world.get<AiAgentComponent>(e);
            const TransformComponent* gxf = world.get<TransformComponent>(e);
            const HealthComponent*    hp  = world.get<HealthComponent>(e);
            if (!ai || !gxf || !hp || !hp->health.alive() || ai->aware.alertness == AI::Alertness::Alert)
                return;
            float d = 0.0f;
            if (!takedownGeometry(world, player, gxf->position, ai->forward, range, maxAbsDy, backDot, solids, solidCount, spheres, sphereCount, &d))
                return;
            if (best.valid() && d > bestD)
                return;
            best  = e;
            bestD = d;
        });
        return best;
    }

    Entity findReplicaTakedownTarget(World& world, Entity player, bool enabled, float range, float maxAbsDy, float backDot, const Math::AABox3f* solids, int solidCount,
                                     const Math::Sphere3f* spheres, int sphereCount)
    {
        if (!enabled || carriedBody(world).valid())
            return {};
        Entity best{};
        float  bestD = 0.0f;
        world.each<ReplicaActorComponent>([&](Entity e, ReplicaActorComponent& replica) {
            const TransformComponent* gxf = world.get<TransformComponent>(e);
            if (replica.wolf || replica.dead || !gxf)
                return;
            const Math::Vector3f fwd = gxf->rotation.Rotate(Math::Vector3f{ 0.0f, 0.0f, 1.0f });
            float                d   = 0.0f;
            if (!takedownGeometry(world, player, gxf->position, fwd, range, maxAbsDy, backDot, solids, solidCount, spheres, sphereCount, &d))
                return;
            if (best.valid() && d > bestD)
                return;
            best  = e;
            bestD = d;
        });
        return best;
    }

} // namespace Dark
