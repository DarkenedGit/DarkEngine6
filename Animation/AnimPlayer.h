#pragma once

#include "Animation/AnimNotify.h"
#include "Animation/AnimationSet.h"
#include "Animation/Locomotion.h"
#include "Animation/Pose.h"
#include "Animation/Skeleton.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"

#include <cstdint>
#include <string_view>

namespace Dark
{
	class AnimPlayer
	{
	public:
		static constexpr uint32_t kInvalidClip = ~0u;

		void bind(const Skeleton* skel, const AnimationSet* set);
		bool play(std::string_view clipName, float blendSec, bool restart = false);
		bool playIndex(uint32_t clipIndex, float blendSec, bool restart = false);
		void setSpeed(float s);
		void setLoopOverride(int loop);
		void setTime(float t);
		void setApplyRootMotion(bool apply);
		bool applyRootMotion() const { return m_applyRootMotion; }
		// Radians added to Hips and removed from Spine. 0 leaves the clip unchanged.
		void setLowerBodyYaw(float radians) { m_lowerBodyYaw = radians; }
		float lowerBodyYaw() const { return m_lowerBodyYaw; }
		// -1 leans left, +1 leans right.
		void setCornerLean(float lean);
		float cornerLean() const { return m_cornerLean; }
		float speed() const { return m_speed; }
		int loopOverride() const { return m_loopOverride; }
		// 0..1. Attack and block cock the weapon arm back; blockStrike drives it forward.
		void setChargeWindup(float attack, float block, float blockStrike)
		{
			m_chargeAttack = attack;
			m_chargeBlock = block;
			m_chargeStrike = blockStrike;
		}
		void setShieldGuard(float alpha) { m_shieldGuard = alpha; }
		void setHitFlinch(float forward, float side)
		{
			m_flinchForward = forward;
			m_flinchSide    = side;
		}
		void setPartImpact(const PartImpactWeights& weights) { m_partImpact = weights; }
		void stop();
		void update(float dt, AnimNotifyQueue& outNotifies, const AnimMarker* overlay = nullptr, uint32_t overlayCount = 0);

		bool addListener(AnimNotifyFn fn, void* user);

		bool        playing() const { return m_playing; }
		bool        finished() const { return m_finished && !blending(); }
		float       time() const { return m_time; }
		const char* clipName() const;
		const AnimPose& pose() const { return m_pose; }
		uint32_t    incomingClip() const { return m_incoming; }
		uint32_t    outgoingClip() const { return blending() ? m_outgoing : kInvalidClip; }
		float       blendAlpha() const { return blending() ? m_blendAlpha : 1.0f; }
		Math::Vector3f rootMotionDelta() const { return m_rootMotionDelta; }

	private:
		bool blending() const { return m_outgoing != kInvalidClip; }
		bool clipLoops(const AnimationClip& clip) const;
		void sampleClipOrRest(const AnimationClip* clip, float t, Math::Vector3f* T, Math::Quaternion* R, Math::Vector3f* S) const;
		void evalPose(const Math::Vector3f* T, const Math::Quaternion* R, const Math::Vector3f* S);
		Math::Vector3f rootTranslation(const Math::Vector3f* T, const Math::Quaternion* R, const Math::Vector3f* S) const;
		void cacheIncomingRootEndpoints();
		// laps is how many times the clip wrapped this step (0: no wrap). fromStart includes markers at prevT
		// (a marker at t=0 on the first play, or after a restart).
		void collectNotifies(const AnimationClip& clip, uint32_t clipIndex, float prevT, float newT, uint32_t laps, bool fromStart,
			const AnimMarker* overlay, uint32_t overlayCount, AnimNotifyQueue& q) const;
		void dispatch(const AnimNotifyQueue& q);

		const Skeleton*     m_skel = nullptr;
		const AnimationSet* m_set = nullptr;
		AnimPose            m_pose{};
		uint32_t            m_incoming = kInvalidClip;
		uint32_t            m_outgoing = kInvalidClip;
		float               m_time = 0.0f;
		float               m_prevTime = 0.0f;
		float               m_outTime = 0.0f;
		float               m_speed = 1.0f;
		float               m_blendAlpha = 1.0f;
		float               m_blendSec = 0.0f;
		int                 m_loopOverride = -1;
		bool                m_playing = false;
		bool                m_finished = false;
		bool                m_applyRootMotion = false;
		bool                m_rootPrimed = false;
		float               m_lowerBodyYaw = 0.0f;
		float               m_cornerLean = 0.0f;
		float               m_chargeAttack = 0.0f;
		float               m_chargeBlock = 0.0f;
		float               m_chargeStrike = 0.0f;
		float               m_flinchForward = 0.0f;
		float               m_flinchSide = 0.0f;
		PartImpactWeights   m_partImpact{};
		float               m_shieldGuard = 0.0f;
		Math::Vector3f      m_rootMotionDelta{ 0.0f, 0.0f, 0.0f };
		Math::Vector3f      m_prevRootPos{ 0.0f, 0.0f, 0.0f };
		Math::Vector3f      m_clipStartRoot{ 0.0f, 0.0f, 0.0f };
		Math::Vector3f      m_clipEndRoot{ 0.0f, 0.0f, 0.0f };
		// The outgoing clip's own root track while a crossfade runs; root motion blends the two deltas.
		Math::Vector3f      m_prevOutRoot{ 0.0f, 0.0f, 0.0f };
		Math::Vector3f      m_outStartRoot{ 0.0f, 0.0f, 0.0f };
		Math::Vector3f      m_outEndRoot{ 0.0f, 0.0f, 0.0f };
		AnimNotifyListener  m_listeners[kMaxAnimNotifyListeners]{};
		uint32_t            m_listenerCount = 0;
		bool                m_notifyFromStart = false; // the next update also fires markers at the start time

	};
}
