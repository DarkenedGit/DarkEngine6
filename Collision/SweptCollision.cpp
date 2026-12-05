#include "SweptCollision.h"
#include "SweptFinite.h"
#include "StaticCollision.h"
#include "Math/MathDefines.h"
#include "Math/Ray3f.h"
#include "Math/Ray2f.h"
#include <cmath>
#include <algorithm>

namespace Dark::Collision
{
	using namespace Math;

	// Conservative advancement: gapAt(t, closeOut) is the surface separation at time t
	// (0 if overlapping) and writes an upper bound on current closing speed along the
	// SAT axis of separation. Under translation-only motion that rate cannot increase,
	// so the step stays safe. maxTravel (relative path length) still clamps the rate.
	// Stop when the gap is within 1e-5, or when the next safe step would pass t = 1
	// (a miss). A fixed iteration count is not used to decide a miss or a hit at t = 1.
	template <typename GapFn>
	static bool ConservativeAdvanceToi(GapFn&& gapAt, float maxTravel, float& tOut)
	{
		const float hitGap = 1.0e-5f;
		float close = 0.0f;
		const float g0 = gapAt(0.0f, close);
		if (g0 <= hitGap)
		{
			tOut = 0.0f;
			return true;
		}
		if (!(maxTravel > hitGap))
			return false;

		float t = 0.0f;
		float g = g0;
		for (;;)
		{
			if (g <= hitGap)
			{
				tOut = t;
				return true;
			}
			float rate = close;
			if (rate > maxTravel)
				rate = maxTravel;
			if (!(rate > hitGap))
				rate = maxTravel;
			if (!(rate > hitGap))
				return false;
			const float dt = g / rate;
			if (!(dt > 0.0f) || t + dt == t || t + dt > 1.0f)
				return false;
			t += dt;
			g = gapAt(t, close);
		}
	}

	// Projected gap along a unit axis: >0 if separated, <=0 if the projections overlap.
	static float axisGap(float minA, float maxA, float minB, float maxB)
	{
		if (maxA < minB)
			return minB - maxA;
		if (maxB < minA)
			return minA - maxB;
		return 0.0f;
	}

	// SAT separation in metres. 0 if the boxes overlap; otherwise the best-axis gap
	// (a lower bound on the Euclidean distance). closeOut is the closing speed of that
	// axis under translation-only relative motion vrel over t in [0,1].
	static float ObbSeparation(const Box3f& a, const Box3f& b, const Vector3f& vrel, float& closeOut)
	{
		Vector3f ca[8], cb[8];
		a.GetCorners(ca);
		b.GetCorners(cb);
		float best = 0.0f;
		closeOut = 0.0f;
		auto consider = [&](Vector3f axis) {
			const float lenSq = axis.MagnitudeSqrd();
			if (lenSq < 1.0e-12f)
				return;
			axis *= 1.0f / std::sqrt(lenSq);
			float minA = ca[0].Dot(axis), maxA = minA;
			float minB = cb[0].Dot(axis), maxB = minB;
			for (int k = 1; k < 8; ++k)
			{
				const float pa = ca[k].Dot(axis);
				const float pb = cb[k].Dot(axis);
				minA = std::min(minA, pa); maxA = std::max(maxA, pa);
				minB = std::min(minB, pb); maxB = std::max(maxB, pb);
			}
			const float g = axisGap(minA, maxA, minB, maxB);
			if (g <= best)
				return;
			best = g;
			const float vn = axis.Dot(vrel);
			if (maxA < minB)
				closeOut = vn > 0.0f ? vn : 0.0f;
			else if (maxB < minA)
				closeOut = vn < 0.0f ? -vn : 0.0f;
			else
				closeOut = 0.0f;
		};
		for (int i = 0; i < 3; ++i)
		{
			consider(a.Axis[i]);
			consider(b.Axis[i]);
		}
		for (int i = 0; i < 3; ++i)
			for (int j = 0; j < 3; ++j)
				consider(a.Axis[i].Cross(b.Axis[j]));
		return best;
	}

	static float ObbSeparation(const Box2f& a, const Box2f& b, const Vector2f& vrel, float& closeOut)
	{
		Vector2f ca[4], cb[4];
		a.GetCorners(ca);
		b.GetCorners(cb);
		float best = 0.0f;
		closeOut = 0.0f;
		auto consider = [&](Vector2f axis) {
			const float lenSq = axis.MagnitudeSqrd();
			if (lenSq < 1.0e-12f)
				return;
			axis *= 1.0f / std::sqrt(lenSq);
			float minA = ca[0].Dot(axis), maxA = minA;
			float minB = cb[0].Dot(axis), maxB = minB;
			for (int k = 1; k < 4; ++k)
			{
				const float pa = ca[k].Dot(axis);
				const float pb = cb[k].Dot(axis);
				minA = std::min(minA, pa); maxA = std::max(maxA, pa);
				minB = std::min(minB, pb); maxB = std::max(maxB, pb);
			}
			const float g = axisGap(minA, maxA, minB, maxB);
			if (g <= best)
				return;
			best = g;
			const float vn = axis.Dot(vrel);
			if (maxA < minB)
				closeOut = vn > 0.0f ? vn : 0.0f;
			else if (maxB < minA)
				closeOut = vn < 0.0f ? -vn : 0.0f;
			else
				closeOut = 0.0f;
		};
		for (int i = 0; i < 2; ++i)
		{
			consider(a.Axis[i]);
			consider(b.Axis[i]);
		}
		return best;
	}

	// ─────────────────────────────────────────────────────────────────────
	// Shared solvers
	// ─────────────────────────────────────────────────────────────────────

	// Moving sphere centers: C0 + V t, radii ra+rb. First root in [0,1].
	static bool SolveSweptSpheres(const Vector3f& c0, const Vector3f& v,
		                            float radiusSum, float& tOut)
	{
		// |c0 + v t|^2 = R^2
		const float R2 = radiusSum * radiusSum;
		const float a = v.Dot(v);
		const float b = 2.0f * c0.Dot(v);
		const float c = c0.Dot(c0) - R2;

		if (c <= 0.0f)
		{
			// Already overlapping
			tOut = 0.0f;
			return true;
		}

		if (a < Epsilon)
		{
			// No relative motion
			return false;
		}

		const float discr = b * b - 4.0f * a * c;
		if (discr < 0.0f)
			return false;

		const float sqrtD = sqrtf(discr);
		float t = (-b - sqrtD) / (2.0f * a);
		if (t < 0.0f)
			t = (-b + sqrtD) / (2.0f * a);

		if (t < 0.0f || t > 1.0f)
			return false;

		tOut = t;
		return true;
	}

	static bool SolveSweptSpheres2(const Vector2f& c0, const Vector2f& v,
		                            float radiusSum, float& tOut)
	{
		const float R2 = radiusSum * radiusSum;
		const float a = v.Dot(v);
		const float b = 2.0f * c0.Dot(v);
		const float c = c0.Dot(c0) - R2;

		if (c <= 0.0f)
		{
			tOut = 0.0f;
			return true;
		}
		if (a < Epsilon)
			return false;

		const float discr = b * b - 4.0f * a * c;
		if (discr < 0.0f)
			return false;

		const float sqrtD = sqrtf(discr);
		float t = (-b - sqrtD) / (2.0f * a);
		if (t < 0.0f)
			t = (-b + sqrtD) / (2.0f * a);
		if (t < 0.0f || t > 1.0f)
			return false;
		tOut = t;
		return true;
	}

	// Swept AABB vs AABB with relative velocity v (A moves relative to B).
	// Slab method in time.
    static bool SweptAabbAabb(const AABox3f& a, const AABox3f& b, const Vector3f& v, float& tOut)
	{
		// Already overlapping?
		if (a.Intersects(b))
		{
			tOut = 0.0f;
			return true;
		}

		float tEnter = 0.0f;
		float tLeave = 1.0f;

		for (int i = 0; i < 3; ++i)
		{
			float minA = a.Min[i], maxA = a.Max[i];
			float minB = b.Min[i], maxB = b.Max[i];
			float vi = v[i];

			if (fabsf(vi) < Epsilon)
			{
				if (maxA < minB || maxB < minA)
					return false;
				continue;
			}

			// Times when edges touch
			float t0 = (minB - maxA) / vi; // A.max meets B.min
			float t1 = (maxB - minA) / vi; // A.min meets B.max
			if (t0 > t1)
				std::swap(t0, t1);

			tEnter = std::max(tEnter, t0);
			tLeave = std::min(tLeave, t1);
			if (tEnter > tLeave)
				return false;
		}

		if (tEnter > 1.0f || tLeave < 0.0f)
			return false;

		tOut = std::max(tEnter, 0.0f);
		return tOut <= 1.0f;
	}

	static bool SweptAabbAabb2(const AABox2f& a, const AABox2f& b, const Vector2f& v, float& tOut)
	{
		if (a.Intersects(b))
		{
			tOut = 0.0f;
			return true;
		}

		float tEnter = 0.0f;
		float tLeave = 1.0f;

		for (int i = 0; i < 2; ++i)
		{
			float minA = a.Min[i], maxA = a.Max[i];
			float minB = b.Min[i], maxB = b.Max[i];
			float vi = v[i];

			if (fabsf(vi) < Epsilon)
			{
				if (maxA < minB || maxB < minA)
					return false;
				continue;
			}

			float t0 = (minB - maxA) / vi;
			float t1 = (maxB - minA) / vi;
			if (t0 > t1)
				std::swap(t0, t1);

			tEnter = std::max(tEnter, t0);
			tLeave = std::min(tLeave, t1);
			if (tEnter > tLeave)
				return false;
		}

		if (tEnter > 1.0f || tLeave < 0.0f)
			return false;

		tOut = std::max(tEnter, 0.0f);
		return tOut <= 1.0f;
	}

	// Sphere vs frustum with linear motion: half-space constraints on t.
	static bool SweptSphereFrustum(const Sphere3f& s, const Vector3f& delta,
		                            const Frustum3f& f, float& tOut)
	{
		// At time t: n·(c + t v) + d >= -r  for all planes
		// n·c + d + r + t (n·v) >= 0
		float tEnter = 0.0f;
		float tLeave = 1.0f;

		for (const auto& plane : f.Planes)
		{
			float nd = plane.Normal().Dot(delta);
			float base = plane.DistanceToPoint(s.Center) + s.Radius; // need base + t*nd >= 0

			if (nd > Epsilon)
			{
				// t >= -base/nd
				float te = -base / nd;
				tEnter = std::max(tEnter, te);
			}
			else if (nd < -Epsilon)
			{
				// t <= -base/nd
				float tl = -base / nd;
				tLeave = std::min(tLeave, tl);
			}
			else if (base < 0.0f)
			{
				return false; // parallel and outside for all t
			}

			if (tEnter > tLeave)
				return false;
		}

		if (tLeave < 0.0f || tEnter > 1.0f)
			return false;

		tOut = std::max(tEnter, 0.0f);
		return tOut <= 1.0f && tOut <= tLeave;
	}

	// ─────────────────────────────────────────────────────────────────────
	// Point sweeps
	// ─────────────────────────────────────────────────────────────────────

	SweptHit3D SweptIntersects(const Vector3f& p0, const Vector3f& delta, const Sphere3f& sphere)
	{
		if (!AllFinite(p0, delta, sphere))
			return {};
		SweptHit3D hit;
		Ray3f ray(p0, delta);
		// Direction not unit: scale t from ray param
		float len = delta.Magnitude();
		if (len < Epsilon)
		{
			if (Intersects(p0, sphere))
			{
				hit.hit = true;
				hit.t = 0.0f;
				hit.point = p0;
			}
			return hit;
		}

		Vector3f dir = delta * (1.0f / len);
		Ray3f unitRay(p0, dir);
		RayHit3D rh = Intersect(unitRay, sphere);
		if (!rh.hit)
			return hit;

		float t = rh.t / len;
		if (t < 0.0f || t > 1.0f)
			return hit;

		hit.hit = true;
		hit.t = t;
		hit.point = p0 + delta * t;
		hit.normal = rh.normal;
		return hit;
	}

	SweptHit3D SweptIntersects(const Vector3f& p0, const Vector3f& delta, const AABox3f& box)
	{
		if (!AllFinite(p0, delta, box))
			return {};
		SweptHit3D hit;
		float len = delta.Magnitude();
		if (len < Epsilon)
		{
			if (Intersects(p0, box))
			{
				hit.hit = true;
				hit.t = 0.0f;
				hit.point = p0;
			}
			return hit;
		}

		Vector3f dir = delta * (1.0f / len);
		RayHit3D rh = Intersect(Ray3f(p0, dir), box);
		if (!rh.hit)
			return hit;

		float t = rh.t / len;
		if (t > 1.0f)
			return hit;

		hit.hit = true;
		hit.t = std::max(t, 0.0f);
		hit.point = p0 + delta * hit.t;
		hit.normal = rh.normal;
		return hit;
	}

	SweptHit3D SweptIntersects(const Vector3f& p0, const Vector3f& delta, const Box3f& box)
	{
		if (!AllFinite(p0, delta, box))
			return {};
		SweptHit3D hit;
		float len = delta.Magnitude();
		if (len < Epsilon)
		{
			if (Intersects(p0, box))
			{
				hit.hit = true;
				hit.t = 0.0f;
				hit.point = p0;
			}
			return hit;
		}

		Vector3f dir = delta * (1.0f / len);
		RayHit3D rh = Intersect(Ray3f(p0, dir), box);
		if (!rh.hit)
			return hit;

		float t = rh.t / len;
		if (t > 1.0f)
			return hit;

		hit.hit = true;
		hit.t = std::max(t, 0.0f);
		hit.point = p0 + delta * hit.t;
		hit.normal = rh.normal;
		return hit;
	}

	SweptHit3D SweptIntersects(const Vector3f& p0, const Vector3f& delta, const Frustum3f& frustum)
	{
		SweptHit3D hit;
		float len = delta.Magnitude();
		if (len < Epsilon)
		{
			if (Intersects(p0, frustum))
			{
				hit.hit = true;
				hit.t = 0.0f;
				hit.point = p0;
			}
			return hit;
		}

		Vector3f dir = delta * (1.0f / len);
		RayHit3D rh = Intersect(Ray3f(p0, dir), frustum);
		if (!rh.hit)
			return hit;

		float t = rh.t / len;
		if (t > 1.0f)
			return hit;

		hit.hit = true;
		hit.t = std::max(t, 0.0f);
		hit.point = p0 + delta * hit.t;
		return hit;
	}

	// ─────────────────────────────────────────────────────────────────────
	// Sphere sweeps
	// ─────────────────────────────────────────────────────────────────────

	SweptHit3D SweptIntersects(const Sphere3f& a, const Vector3f& deltaA,
		                        const Sphere3f& b, const Vector3f& deltaB)
	{
		if (!AllFinite(a, deltaA, b, deltaB))
			return {};
		SweptHit3D hit;
		Vector3f c0 = a.Center - b.Center;
		Vector3f v  = deltaA - deltaB;
		float t = 0.0f;
		if (!SolveSweptSpheres(c0, v, a.Radius + b.Radius, t))
			return hit;

		hit.hit = true;
		hit.t = t;
		Vector3f ca = a.Center + deltaA * t;
		Vector3f cb = b.Center + deltaB * t;
		hit.point = ca + (cb - ca) * (a.Radius / std::max(a.Radius + b.Radius, Epsilon));
		hit.normal = ca - cb;
		if (hit.normal.MagnitudeSqrd() > Epsilon)
			hit.normal.Normalize();
		return hit;
	}

	// Sphere center path p0 + d t against [bmin, bmax] grown by r with rounded edges and
	// corners: the union of three one-axis slab boxes, twelve edge cylinders and eight
	// corner spheres. A square-expanded box reports contact up to r(sqrt(3)-1) early near
	// corners. Normal is from the box surface to the center (B to A).
	static SweptHit3D SweepSphereLocalBox(const Vector3f& p0, const Vector3f& d, const Vector3f& bmin, const Vector3f& bmax, float r)
	{
		SweptHit3D hit;
		auto closestOnBox = [&](const Vector3f& p) {
			return Vector3f(std::clamp(p.x, bmin.x, bmax.x), std::clamp(p.y, bmin.y, bmax.y), std::clamp(p.z, bmin.z, bmax.z));
		};
		auto finish = [&](float t) {
			hit.hit    = true;
			hit.t      = t;
			hit.point  = p0 + d * t;
			hit.normal = hit.point - closestOnBox(hit.point);
			if (hit.normal.MagnitudeSqrd() > Epsilon * Epsilon)
				hit.normal.Normalize();
			else
				hit.normal = Vector3f::ZERO;
			return hit;
		};

		if ((p0 - closestOnBox(p0)).MagnitudeSqrd() <= r * r)
			return finish(0.0f);
		if (d.MagnitudeSqrd() < Epsilon * Epsilon)
			return hit;

		// Broad: the square-expanded box contains the rounded one.
		const Vector3f rr(r, r, r);
		if (!SweptIntersects(p0, d, AABox3f(bmin - rr, bmax + rr)).hit)
			return hit;

		float best = 2.0f;
		for (int i = 0; i < 3; ++i)
		{
			Vector3f lo = bmin;
			Vector3f hi = bmax;
			lo[i] -= r;
			hi[i] += r;
			const SweptHit3D face = SweptIntersects(p0, d, AABox3f(lo, hi));
			if (face.hit)
				best = std::min(best, face.t);
		}

		for (int k = 0; k < 3; ++k)
		{
			const int u = (k + 1) % 3;
			const int v = (k + 2) % 3;
			const float a = d[u] * d[u] + d[v] * d[v];
			if (a < Epsilon * Epsilon)
				continue;
			for (int corner = 0; corner < 4; ++corner)
			{
				const float cu = (corner & 1) ? bmax[u] : bmin[u];
				const float cv = (corner & 2) ? bmax[v] : bmin[v];
				const float ou = p0[u] - cu;
				const float ov = p0[v] - cv;
				const float b = 2.0f * (ou * d[u] + ov * d[v]);
				const float c = ou * ou + ov * ov - r * r;
				const float disc = b * b - 4.0f * a * c;
				if (disc < 0.0f)
					continue;
				const float t = (-b - std::sqrt(disc)) / (2.0f * a);
				if (t < 0.0f || t >= best)
					continue;
				const float along = p0[k] + d[k] * t;
				if (along >= bmin[k] && along <= bmax[k])
					best = t;
			}
		}

		for (int corner = 0; corner < 8; ++corner)
		{
			const Vector3f c((corner & 1) ? bmax.x : bmin.x, (corner & 2) ? bmax.y : bmin.y, (corner & 4) ? bmax.z : bmin.z);
			float t = 0.0f;
			if (SolveSweptSpheres(p0 - c, d, r, t) && t < best)
				best = t;
		}

		if (best > 1.0f)
			return hit;
		return finish(best);
	}

	SweptHit3D SweptIntersects(const Sphere3f& sphere, const Vector3f& delta, const AABox3f& box)
	{
		if (!AllFinite(sphere, delta, box))
			return {};
		return SweepSphereLocalBox(sphere.Center, delta, box.Min, box.Max, sphere.Radius);
	}

	SweptHit3D SweptIntersects(const Sphere3f& sphere, const Vector3f& delta, const Box3f& box)
	{
		if (!AllFinite(sphere, delta, box))
			return {};
		// Box space: axes are orthonormal, so the sweep is the AABB case at the origin.
		const Vector3f rel = sphere.Center - box.Center;
		const Vector3f p0(rel.Dot(box.Axis[0]), rel.Dot(box.Axis[1]), rel.Dot(box.Axis[2]));
		const Vector3f d(delta.Dot(box.Axis[0]), delta.Dot(box.Axis[1]), delta.Dot(box.Axis[2]));
		const Vector3f e(box.Extent[0], box.Extent[1], box.Extent[2]);
		SweptHit3D hit = SweepSphereLocalBox(p0, d, -e, e, sphere.Radius);
		if (!hit.hit)
			return hit;
		hit.point  = sphere.Center + delta * hit.t;
		hit.normal = box.Axis[0] * hit.normal.x + box.Axis[1] * hit.normal.y + box.Axis[2] * hit.normal.z;
		return hit;
	}

	SweptHit3D SweptIntersects(const Sphere3f& sphere, const Vector3f& delta,
		                        const Frustum3f& frustum)
	{
		SweptHit3D hit;
		float t = 0.0f;
		if (!SweptSphereFrustum(sphere, delta, frustum, t))
			return hit;
		hit.hit = true;
		hit.t = t;
		hit.point = sphere.Center + delta * t;
		return hit;
	}

	// ─────────────────────────────────────────────────────────────────────
	// AABB / OBB sweeps
	// ─────────────────────────────────────────────────────────────────────

	SweptHit3D SweptIntersects(const AABox3f& a, const Vector3f& deltaA, const AABox3f& b, const Vector3f& deltaB)
	{
		if (!AllFinite(a, deltaA, b, deltaB))
			return {};
		SweptHit3D hit;
		Vector3f v = deltaA - deltaB;
		float t = 0.0f;
		if (!SweptAabbAabb(a, b, v, t))
			return hit;

		hit.hit = true;
		hit.t = t;
		Vector3f ca = a.Center() + deltaA * t;
		Vector3f cb = b.Center() + deltaB * t;
		hit.point = (ca + cb) * 0.5f;
		Vector3f n = ca - cb;
		if (n.MagnitudeSqrd() > Epsilon)
		{
			// Approximate normal from dominant axis of separation at TOI
			n.Normalize();
			hit.normal = n;
		}
		return hit;
	}

	SweptHit3D SweptIntersects(const Box3f& a, const Vector3f& deltaA,
		                        const Box3f& b, const Vector3f& deltaB)
	{
		if (!AllFinite(a, deltaA, b, deltaB))
			return {};
		// Relative motion of centers; orientations fixed.
		// Broadphase: bounding spheres, then binary search with static OBB test.
		SweptHit3D hit;

		float ra = Vector3f(a.Extent[0], a.Extent[1], a.Extent[2]).Magnitude();
		float rb = Vector3f(b.Extent[0], b.Extent[1], b.Extent[2]).Magnitude();
		Sphere3f sa(a.Center, ra);
		Sphere3f sb(b.Center, rb);

		SweptHit3D broad = SweptIntersects(sa, deltaA, sb, deltaB);
		if (!broad.hit)
		{
			// Still may touch if spheres miss due to... spheres are conservative outer, so if spheres miss, OBBs miss.
			return hit;
		}

		auto gap = [&](float t, float& close) -> float
		{
			Box3f at = a;
			Box3f bt = b;
			at.Center = a.Center + deltaA * t;
			bt.Center = b.Center + deltaB * t;
			return ObbSeparation(at, bt, deltaA - deltaB, close);
		};

		float toi = 0.0f;
		if (!ConservativeAdvanceToi(gap, (deltaA - deltaB).Magnitude(), toi))
			return hit;

		hit.hit = true;
		hit.t = toi;
		hit.point = a.Center + deltaA * toi;
		Vector3f n = (a.Center + deltaA * toi) - (b.Center + deltaB * toi);
		if (n.MagnitudeSqrd() > Epsilon)
		{
			n.Normalize();
			hit.normal = n;
		}
		return hit;
	}

	SweptHit3D SweptIntersects(const AABox3f& box, const Vector3f& delta, const Frustum3f& frustum)
	{
		// Conservative: bounding sphere of AABB
		Sphere3f s = box.ToBoundingSphere();
		return SweptIntersects(s, delta, frustum);
	}

	SweptHit3D SweptIntersects(const Box3f& box, const Vector3f& delta, const Frustum3f& frustum)
	{
		float r = Vector3f(box.Extent[0], box.Extent[1], box.Extent[2]).Magnitude();
		return SweptIntersects(Sphere3f(box.Center, r), delta, frustum);
	}

	// ─────────────────────────────────────────────────────────────────────
	// 2D
	// ─────────────────────────────────────────────────────────────────────

	SweptHit2D SweptIntersects(const Vector2f& p0, const Vector2f& delta, const Sphere2f& circle)
	{
		if (!AllFinite(p0, delta, circle))
			return {};
		SweptHit2D hit;
		float len = delta.Magnitude();
		if (len < Epsilon)
		{
			if (Intersects(p0, circle))
			{
				hit.hit = true;
				hit.t = 0.0f;
				hit.point = p0;
			}
			return hit;
		}
		Vector2f dir = delta * (1.0f / len);
        RayHit2D rh;

		if (!Intersect(Ray2f(p0, dir), circle, rh))
		{
            hit.hit = false;
            return hit;
		}

		float t = rh.t / len;
		if (t > 1.0f)
			return hit;
		hit.hit = true;
		hit.t = std::max(t, 0.0f);
		hit.point = p0 + delta * hit.t;
		hit.normal = rh.normal;
		return hit;
	}

	SweptHit2D SweptIntersects(const Vector2f& p0, const Vector2f& delta, const AABox2f& box)
	{
		if (!AllFinite(p0, delta, box))
			return {};
		SweptHit2D hit;
		float len = delta.Magnitude();
		if (len < Epsilon)
		{
			if (Intersects(p0, box))
			{
				hit.hit = true;
				hit.t = 0.0f;
				hit.point = p0;
			}
			return hit;
		}
		Vector2f dir = delta * (1.0f / len);
		RayHit2D rh{};
		if (!Intersect(Ray2f(p0, dir), box, rh) || !rh.hit)
			return hit;
		float t = rh.t / len;
		if (t > 1.0f)
			return hit;
		hit.hit = true;
		hit.t = std::max(t, 0.0f);
		hit.point = p0 + delta * hit.t;
		return hit;
	}

	SweptHit2D SweptIntersects(const Vector2f& p0, const Vector2f& delta, const Box2f& box)
	{
		if (!AllFinite(p0, delta, box))
			return {};
		SweptHit2D hit;
		float len = delta.Magnitude();
		if (len < Epsilon)
		{
			if (Intersects(p0, box))
			{
				hit.hit = true;
				hit.t = 0.0f;
				hit.point = p0;
			}
			return hit;
		}
		Vector2f dir = delta * (1.0f / len);
		RayHit2D rh{};
		if (!Intersect(Ray2f(p0, dir), box, rh) || !rh.hit)
			return hit;
		float t = rh.t / len;
		if (t > 1.0f)
			return hit;
		hit.hit = true;
		hit.t = std::max(t, 0.0f);
		hit.point = p0 + delta * hit.t;
		return hit;
	}

	SweptHit2D SweptIntersects(const Sphere2f& a, const Vector2f& deltaA,
		                        const Sphere2f& b, const Vector2f& deltaB)
	{
		if (!AllFinite(a, deltaA, b, deltaB))
			return {};
		SweptHit2D hit;
		Vector2f c0 = a.Center - b.Center;
		Vector2f v  = deltaA - deltaB;
		float t = 0.0f;
		if (!SolveSweptSpheres2(c0, v, a.Radius + b.Radius, t))
			return hit;
		hit.hit = true;
		hit.t = t;
		Vector2f ca = a.Center + deltaA * t;
		Vector2f cb = b.Center + deltaB * t;
		hit.point = (ca + cb) * 0.5f;
		hit.normal = ca - cb;
		if (hit.normal.MagnitudeSqrd() > Epsilon)
			hit.normal.Normalize();
		return hit;
	}

	SweptHit2D SweptIntersects(const Sphere2f& circle, const Vector2f& delta, const AABox2f& box)
	{
		if (!AllFinite(circle, delta, box))
			return {};
        AABox2f expanded(
			box.Min - Vector2f(circle.Radius, circle.Radius),
			box.Max + Vector2f(circle.Radius, circle.Radius));
		return SweptIntersects(circle.Center, delta, expanded);
	}

	SweptHit2D SweptIntersects(const Sphere2f& circle, const Vector2f& delta, const Box2f& box)
	{
		if (!AllFinite(circle, delta, box))
			return {};
		SweptHit2D hit;
		if (Intersects(circle, box))
		{
			hit.hit = true;
			hit.t = 0.0f;
			hit.point = circle.Center;
			return hit;
		}

		float lo = 0.0f, hi = 1.0f;
		bool found = false;
		for (int i = 1; i <= 16; ++i)
		{
			float t = static_cast<float>(i) / 16.0f;
			Sphere2f s(circle.Center + delta * t, circle.Radius);
			if (Intersects(s, box))
			{
				found = true;
				hi = t;
				break;
			}
			lo = t;
		}
		if (!found)
			return hit;

		for (int i = 0; i < 20; ++i)
		{
			float mid = 0.5f * (lo + hi);
			Sphere2f s(circle.Center + delta * mid, circle.Radius);
			if (Intersects(s, box))
				hi = mid;
			else
				lo = mid;
		}
		hit.hit = true;
		hit.t = hi;
		hit.point = circle.Center + delta * hi;
		return hit;
	}

	SweptHit2D SweptIntersects(const AABox2f& a, const Vector2f& deltaA, const AABox2f& b, const Vector2f& deltaB)
	{
		if (!AllFinite(a, deltaA, b, deltaB))
			return {};
		SweptHit2D hit;
		float t = 0.0f;
		if (!SweptAabbAabb2(a, b, deltaA - deltaB, t))
			return hit;
		hit.hit = true;
		hit.t = t;
		hit.point = a.Center() + deltaA * t;
		return hit;
	}

	SweptHit2D SweptIntersects(const Box2f& a, const Vector2f& deltaA,
		                        const Box2f& b, const Vector2f& deltaB)
	{
		if (!AllFinite(a, deltaA, b, deltaB))
			return {};
		SweptHit2D hit;
		auto gap = [&](float t, float& close) -> float
		{
			Box2f at = a;
			Box2f bt = b;
			at.Center = a.Center + deltaA * t;
			bt.Center = b.Center + deltaB * t;
			return ObbSeparation(at, bt, deltaA - deltaB, close);
		};

		float toi = 0.0f;
		if (!ConservativeAdvanceToi(gap, (deltaA - deltaB).Magnitude(), toi))
			return hit;

		hit.hit = true;
		hit.t = toi;
		hit.point = a.Center + deltaA * toi;
		return hit;
	}
} // Dark::Collision
