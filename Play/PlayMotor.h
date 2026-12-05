#pragma once

#include "Character/PlayerMotor.h"
#include "Collision/StaticCollision.h"
#include "Collision/SweptCollision.h"
#include "Combat/JumpAttack.h"
#include "Math/MathHelper.h"
#include "Math/Vector3f.h"
#include "Physics/PhysicsWorld.h"

#include <cmath>
#include <cstdint>

namespace Dark
{

    inline constexpr float kPlayBodyRadius = 0.45f;

    struct PlayMotorEdges
    {
        bool sprintDown    = false;
        bool crouchPressed = false;
        bool crouchDown    = false;
        bool jumpPressed   = false;
        bool jumpDown      = false;
        bool forward       = false;
        bool back          = false;
        bool left          = false;
        bool right         = false;
    };

    // Fills steer, crouch latch, jump, and dodge. speedScale and the skill scales stay with the caller.
    // sprintAllowed already includes the sandbox swing lock. Pass a fresh motorIn; this does not read the old one.
    inline void buildPlayMotorInput(PlayerMotorInput& motorIn, bool& crouchLatch, const Math::Vector3f& wish, const Math::Vector3f& flat, const Math::Vector3f& right, bool canSteer, bool jumpBusy, bool uiKeys, bool inAirCommit, const Combat::JumpAttack* jump, bool sprintAllowed, const PlayMotorEdges& edges)
    {
        motorIn.wish            = canSteer ? wish : Math::Vector3f{ 0.0f, 0.0f, 0.0f };
        motorIn.sprint          = sprintAllowed && edges.sprintDown;
        if (crouchLatch && edges.crouchPressed)
            crouchLatch = false;
        motorIn.crouch          = canSteer && !jumpBusy && !uiKeys && (crouchLatch || edges.crouchDown);
        motorIn.jumpPressed     = canSteer && !jumpBusy && !uiKeys && edges.jumpPressed;
        motorIn.jumpHeld        = canSteer && !uiKeys && edges.jumpDown;
        motorIn.allowDoubleJump = !inAirCommit;
        motorIn.allowJumpBuffer = !jumpBusy;
        motorIn.airControlScale = (inAirCommit && jump) ? jump->def().airControlScale : 1.0f;
        motorIn.allowDodge      = canSteer && !jumpBusy && !uiKeys;
        if (!motorIn.allowDodge)
            return;
        motorIn.dodgeTap     = moveCardinalFromEdges(edges.forward, edges.back, edges.left, edges.right);
        motorIn.dodgeTapWish = moveCardinalWish(motorIn.dodgeTap, flat, right);
    }

    struct PlanarContact
    {
        bool           hit       = false;
        float          t         = 1.0f;
        Math::Vector3f normal    = Math::Vector3f::ZERO;
        bool           hasNormal = false;
    };

    inline constexpr float kPlanarSkinFraction    = 0.02f;
    inline constexpr int   kPlanarSlideIterations = 3;
    inline constexpr float kPlanarMinWallXZ       = 0.5f;
    inline constexpr float kSameSolidMetres       = 0.02f;
    inline constexpr bool  kPlanarSlideCounters   = false;

    struct PlanarSlideCounts
    {
        uint32_t substeps  = 0;
        uint32_t hardStops = 0;
    };

    inline PlanarContact contactSphereSolid(const Math::Sphere3f& sphere, const Math::Vector3f& step, const Math::AABox3f& box)
    {
        PlanarContact out;
        const Collision::SweptHit3D swept = Collision::SweptIntersects(sphere, step, box);
        if (!swept.hit)
            return out;
        out.hit = true;
        out.t   = swept.t;
        const Math::Vector3f center = sphere.Center + step * swept.t;
        const Math::Vector3f closest{
            Math::Clamp(center.x, box.Min.x, box.Max.x),
            Math::Clamp(center.y, box.Min.y, box.Max.y),
            Math::Clamp(center.z, box.Min.z, box.Max.z),
        };
        Math::Vector3f n = center - closest;
        if (!(n.MagnitudeSqrd() > 0.0f))
        {
            // The center is inside the solid, so there is no face delta. The nearest face is the way out.
            // A door that shuts around the body then slides along that face instead of hard-stopping every step.
            const Math::Vector3f mid  = box.Center();
            const Math::Vector3f half = box.Extents();
            const Math::Vector3f d    = center - mid;
            const float          ax   = d.x < 0.0f ? -d.x : d.x;
            const float          ay   = d.y < 0.0f ? -d.y : d.y;
            const float          az   = d.z < 0.0f ? -d.z : d.z;
            const float          px   = half.x - ax;
            const float          py   = half.y - ay;
            const float          pz   = half.z - az;
            if (px <= py && px <= pz)
                n = Math::Vector3f{ d.x < 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f };
            else if (py <= pz)
                n = Math::Vector3f{ 0.0f, d.y < 0.0f ? -1.0f : 1.0f, 0.0f };
            else
                n = Math::Vector3f{ 0.0f, 0.0f, d.z < 0.0f ? -1.0f : 1.0f };
            out.normal    = n;
            out.hasNormal = true;
            return out;
        }
        n.Normalize();
        out.normal    = n;
        out.hasNormal = true;
        return out;
    }

    inline PlanarContact contactSphereSolid(const Math::Sphere3f& sphere, const Math::Vector3f& step, const Math::Sphere3f& solid)
    {
        PlanarContact out;
        const Collision::SweptHit3D swept = Collision::SweptIntersects(sphere, step, solid);
        if (!swept.hit)
            return out;
        out.hit = true;
        out.t   = swept.t;
        const Math::Vector3f center = sphere.Center + step * swept.t;
        if (solid.Contains(center))
            return out;
        Math::Vector3f n = center - solid.Center;
        if (!(n.MagnitudeSqrd() > 0.0f))
            return out;
        n.Normalize();
        out.normal    = n;
        out.hasNormal = true;
        return out;
    }

    inline constexpr float kMaxDepenetrationMetres = 0.5f;

    // Horizontal push that moves a ball out of a solid it overlaps from the side. Zero when the
    // ball center is above or below the solid (standing on it, or under it) or does not overlap.
    // The push is capped, so a deep overlap clears over several frames instead of launching.
    inline Math::Vector3f depenetrateBallFromBox(const Math::Sphere3f& ball, const Math::AABox3f& box)
    {
        const Math::Vector3f c = ball.Center;
        if (!(c.y > box.Min.y && c.y < box.Max.y))
            return Math::Vector3f::ZERO;
        const float nx = Math::Clamp(c.x, box.Min.x, box.Max.x);
        const float nz = Math::Clamp(c.z, box.Min.z, box.Max.z);
        float       dx = c.x - nx;
        float       dz = c.z - nz;
        const float d2 = dx * dx + dz * dz;
        if (d2 >= ball.Radius * ball.Radius)
            return Math::Vector3f::ZERO;
        float push = 0.0f;
        if (d2 > 1.0e-10f)
        {
            const float d = std::sqrt(d2);
            push          = ball.Radius - d;
            dx /= d;
            dz /= d;
        }
        else
        {
            // Center inside the footprint: leave by the nearest face.
            const float toMinX = c.x - box.Min.x;
            const float toMaxX = box.Max.x - c.x;
            const float toMinZ = c.z - box.Min.z;
            const float toMaxZ = box.Max.z - c.z;
            float       best   = toMinX;
            dx = -1.0f;
            dz = 0.0f;
            if (toMaxX < best) { best = toMaxX; dx = 1.0f; dz = 0.0f; }
            if (toMinZ < best) { best = toMinZ; dx = 0.0f; dz = -1.0f; }
            if (toMaxZ < best) { best = toMaxZ; dx = 0.0f; dz = 1.0f; }
            push = best + ball.Radius;
        }
        if (push > kMaxDepenetrationMetres)
            push = kMaxDepenetrationMetres;
        return Math::Vector3f(dx * push, 0.0f, dz * push);
    }

    inline Math::Vector3f depenetrateBallFromSphere(const Math::Sphere3f& ball, const Math::Sphere3f& solid)
    {
        Math::Vector3f d = ball.Center - solid.Center;
        const float    dist = d.Magnitude();
        const float    sum  = ball.Radius + solid.Radius;
        if (dist >= sum)
            return Math::Vector3f::ZERO;
        // Only walls. A contact whose normal is mostly vertical is standing on, or under, the sphere.
        if (dist > 1.0e-5f && (d.y * d.y) >= 0.5f * (dist * dist))
            return Math::Vector3f::ZERO;
        d.y             = 0.0f;
        const float len = d.Magnitude();
        Math::Vector3f dir = len > 1.0e-5f ? d * (1.0f / len) : Math::Vector3f(1.0f, 0.0f, 0.0f);
        float          push = sum - len;
        if (push > kMaxDepenetrationMetres)
            push = kMaxDepenetrationMetres;
        return dir * push;
    }

    // Spends `push` against a per-frame budget so several overlapping solids cannot launch the body.
    inline Math::Vector3f takeDepenetration(const Math::Vector3f& push, float& remaining)
    {
        if (!(remaining > 0.0f))
            return Math::Vector3f::ZERO;
        const float len = push.Magnitude();
        if (!(len > 0.0f))
            return Math::Vector3f::ZERO;
        if (len <= remaining)
        {
            remaining -= len;
            return push;
        }
        const Math::Vector3f used = push * (remaining / len);
        remaining = 0.0f;
        return used;
    }

    // Fraction of an upward move `rise` that a ball can travel before a static solid. 1 is clear.
    // Already overlapping (a head against an overhang) is t = 0, so the rise is cancelled.
    inline float ceilingFraction(const Math::Sphere3f& ball, float rise, const Math::AABox3f& box)
    {
        if (!(rise > 0.0f))
            return 1.0f;
        const PlanarContact hit = contactSphereSolid(ball, Math::Vector3f(0.0f, rise, 0.0f), box);
        return hit.hit ? hit.t : 1.0f;
    }

    inline float ceilingFraction(const Math::Sphere3f& ball, float rise, const Math::Sphere3f& solid)
    {
        if (!(rise > 0.0f))
            return 1.0f;
        const PlanarContact hit = contactSphereSolid(ball, Math::Vector3f(0.0f, rise, 0.0f), solid);
        return hit.hit ? hit.t : 1.0f;
    }

    inline PlanarContact preferPlanarContact(const PlanarContact& host, const Physics::PhysicsWorld::MoverHit& phys, float stepLength)
    {
        const bool hostHit = host.hit;
        const bool physHit = phys.fraction < 1.0f;
        if (!hostHit && !physHit)
        {
            PlanarContact miss;
            miss.hit = false;
            miss.t   = 1.0f;
            return miss;
        }
        if (hostHit && physHit)
        {
            const float gapM = (host.t - phys.fraction) * stepLength;
            if (gapM <= kSameSolidMetres)
            {
                PlanarContact out = host;
                out.hit           = true;
                out.t             = Math::Min(host.t, phys.fraction);
                return out;
            }
            PlanarContact out;
            out.hit = true;
            out.t   = phys.fraction;
            if (phys.hasNormal)
            {
                out.hasNormal = true;
                out.normal    = phys.normal;
            }
            return out;
        }
        if (hostHit)
        {
            PlanarContact out = host;
            out.hit           = true;
            return out;
        }
        PlanarContact out;
        out.hit = true;
        out.t   = phys.fraction;
        if (phys.hasNormal)
        {
            out.hasNormal = true;
            out.normal    = phys.normal;
        }
        return out;
    }

    template <typename Sweep>
    inline void slidePlanar(Math::Vector3f& position, const Math::Vector3f& before, Math::Vector3f& delta, float dt, PlayerMotor* motor, float sweepY, float minWallXZ, Sweep&& sweep,
                            PlanarSlideCounts* counts = nullptr)
    {
        Math::Vector3f rest{ delta.x, 0.0f, delta.z };
        float          posX     = before.x;
        float          posZ     = before.z;
        Math::Vector3f applied{ 0.0f, 0.0f, 0.0f };
        bool           hardStop = false;
        bool           blocked  = false;
        Math::Vector3f planes[kPlanarSlideIterations];
        int            planeCount = 0;

        for (int iter = 0; iter < kPlanarSlideIterations; ++iter)
        {
            if (rest.MagnitudeSqrd() <= 1.0e-10f)
                break;

            const Math::Vector3f origin{ posX, sweepY, posZ };
            const PlanarContact  contact = sweep(origin, rest);
            if constexpr (kPlanarSlideCounters)
            {
                if (counts)
                    ++counts->substeps;
            }

            if (!contact.hit || !(contact.t < 1.0f))
            {
                posX += rest.x;
                posZ += rest.z;
                applied += rest;
                break;
            }

            Math::Vector3f n = contact.normal;
            n.y              = 0.0f;
            const float xzLen  = n.Magnitude();
            const bool  planar = contact.hasNormal && (xzLen > 0.0f) && (xzLen >= minWallXZ);
            if (planar)
                n.Normalize();

            // The climb probe is a 0.3 m capsule and the body is 0.45 m, so a wall
            // you are on already contains the sweep center. t == 0 is that overlap.
            // A step that does not push into the face still moves.
            if (!(contact.t > 0.0f))
            {
                if (!planar)
                {
                    blocked  = true;
                    hardStop = true;
                    if constexpr (kPlanarSlideCounters)
                    {
                        if (counts)
                            ++counts->hardStops;
                    }
                    break;
                }
                const float into = rest.Dot(n);
                if (into < -1.0e-4f)
                {
                    blocked = true;
                    rest -= n * into;
                    if (planeCount < kPlanarSlideIterations)
                        planes[planeCount++] = n;
                    if (iter + 1 >= kPlanarSlideIterations)
                        break;
                    continue;
                }
                posX += rest.x;
                posZ += rest.z;
                applied += rest;
                break;
            }

            const float          keep    = Math::Max(0.0f, contact.t - kPlanarSkinFraction);
            const Math::Vector3f advance = rest * keep;
            posX += advance.x;
            posZ += advance.z;
            applied += advance;
            Math::Vector3f left = rest * (1.0f - keep);

            if (!planar)
            {
                blocked  = true;
                hardStop = true;
                if constexpr (kPlanarSlideCounters)
                {
                    if (counts)
                        ++counts->hardStops;
                }
                break;
            }

            if (!(rest.Dot(n) < 0.0f))
            {
                blocked  = true;
                hardStop = true;
                if constexpr (kPlanarSlideCounters)
                {
                    if (counts)
                        ++counts->hardStops;
                }
                break;
            }

            blocked = true;

            const float intoLeft = left.Dot(n);
            left -= n * intoLeft;
            if (planeCount < kPlanarSlideIterations)
                planes[planeCount++] = n;

            if (iter + 1 >= kPlanarSlideIterations)
                break;
            rest = left;
        }

        position.x = posX;
        position.z = posZ;
        delta.x    = applied.x;
        delta.y    = 0.0f;
        delta.z    = applied.z;

        if (blocked && motor && dt > 1.0e-4f)
        {
            if (hardStop)
            {
                motor->setHorizontalVelocity(0.0f, 0.0f);
                return;
            }
            Math::Vector3f v{ applied.x / dt, 0.0f, applied.z / dt };
            for (int i = 0; i < planeCount; ++i)
            {
                const float into = v.Dot(planes[i]);
                if (into < 0.0f)
                    v -= planes[i] * into;
            }
            motor->setHorizontalVelocity(v.x, v.z);
        }
    }

} // namespace Dark
