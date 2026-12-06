#include <gtest/gtest.h>

#include "Animation/AnimPlayer.h"
#include "Animation/AnimSampler.h"
#include "Math/MathHelper.h"

#include <cmath>

using namespace Dark;
using namespace Dark::Math;

namespace
{
Skeleton travelingBone()
{
	Skeleton sk;
	Joint j;
	j.name = "hips";
	j.restS = Vector3f(1.0f, 1.0f, 1.0f);
	j.inverseBind = Matrix4f();
	sk.joints.push_back(j);
	sk.fkOrder = { 0 };
	sk.rootMotionJoint = 0;
	Vector3f T[1]{ j.restT };
	Quaternion R[1]{ j.restR };
	Vector3f S[1]{ j.restS };
	localToPalette(sk, T, R, S, sk.restPose);
	return sk;
}

AnimationClip travelClip(const char* name, float endX)
{
	AnimationClip clip;
	clip.name = name;
	clip.duration = 1.0f;
	clip.loopDefault = true;
	AnimChannel ch;
	ch.joint = 0;
	ch.path = AnimPath::Translation;
	ch.interp = AnimInterp::Linear;
	ch.times = { 0.0f, 1.0f };
	ch.values = { 0.0f, 0.0f, 0.0f, endX, 0.0f, 0.0f };
	clip.channels.push_back(ch);
	return clip;
}
} // namespace

TEST(AnimRootMotion, FlagOnMovesOneMeter)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	p.setApplyRootMotion(true);
	ASSERT_TRUE(p.play("Walk", 0.0f));
	EXPECT_TRUE(NearEqual(p.rootMotionDelta().x, 0.0f, 1.0e-5f));

	Vector3f pos = Vector3f::ZERO;
	AnimNotifyQueue q;
	const float dt = 1.0f / 60.0f;
	for (int i = 0; i < 60; ++i)
	{
		p.update(dt, q);
		pos += p.rootMotionDelta();
	}
	EXPECT_NEAR(pos.x, 1.0f, 2.0e-2f);
}

TEST(AnimRootMotion, FlagOffStaysPut)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	p.setApplyRootMotion(false);
	p.play("Walk", 0.0f);
	Vector3f pos = Vector3f::ZERO;
	AnimNotifyQueue q;
	for (int i = 0; i < 60; ++i)
	{
		p.update(1.0f / 60.0f, q);
		pos += p.rootMotionDelta();
	}
	EXPECT_NEAR(pos.x, 0.0f, 1.0e-5f);
}

TEST(AnimRootMotion, LoopWrapDoesNotRewind)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	p.setApplyRootMotion(true);
	p.play("Walk", 0.0f);
	AnimNotifyQueue q;
	p.update(0.9f, q);
	const float d = p.rootMotionDelta().x;
	EXPECT_GT(d, 0.5f);
	p.update(0.2f, q);
	EXPECT_GT(p.rootMotionDelta().x, 0.0f);
	EXPECT_LT(p.rootMotionDelta().x, 0.4f);
}

TEST(AnimRootMotion, TwoPlayersIndependentFlags)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer a;
	AnimPlayer b;
	a.bind(&sk, &set);
	b.bind(&sk, &set);
	a.setApplyRootMotion(true);
	b.setApplyRootMotion(false);
	a.play("Walk", 0.0f);
	b.play("Walk", 0.0f);
	AnimNotifyQueue q;
	a.update(1.0f, q);
	b.update(1.0f, q);
	EXPECT_NEAR(a.rootMotionDelta().x, 1.0f, 2.0e-2f);
	EXPECT_NEAR(b.rootMotionDelta().x, 0.0f, 1.0e-5f);
}

TEST(AnimRootMotion, BlendDoesNotSnapToIncoming)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("A", 1.0f), travelClip("B", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	p.setApplyRootMotion(true);
	p.play("A", 0.0f);
	AnimNotifyQueue q;
	p.update(0.5f, q);
	EXPECT_NEAR(p.rootMotionDelta().x, 0.5f, 5.0e-2f);
	p.play("B", 0.2f);
	p.update(0.05f, q);
	EXPECT_GT(p.rootMotionDelta().x, -0.2f);
	EXPECT_LT(p.rootMotionDelta().x, 0.2f);
}

TEST(AnimRootMotion, SeveralLapsInOneStepKeepEveryLap)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	p.setApplyRootMotion(true);
	ASSERT_TRUE(p.play("Walk", 0.0f));
	AnimNotifyQueue q;
	p.update(0.25f, q);
	EXPECT_NEAR(p.rootMotionDelta().x, 0.25f, 1.0e-4f);
	// 0.25 -> 3.5: three wraps, 3.25 m of travel.
	p.update(3.25f, q);
	EXPECT_NEAR(p.rootMotionDelta().x, 3.25f, 1.0e-3f);
	EXPECT_NEAR(p.time(), 0.5f, 1.0e-4f);
}

TEST(AnimRootMotion, CrossfadeLoopUsesEachClipsOwnEnds)
{
	// Walk travels 1 m per lap, Run 3 m. A crossfade that wraps Run must not measure the blended
	// root against Run's ends.
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f), travelClip("Run", 3.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	p.setApplyRootMotion(true);
	ASSERT_TRUE(p.play("Walk", 0.0f));
	AnimNotifyQueue q;
	p.update(0.5f, q);
	ASSERT_TRUE(p.play("Run", 4.0f));
	float total = 0.0f;
	const float dt = 0.1f;
	for (int i = 0; i < 15; ++i)
	{
		p.update(dt, q);
		const float d = p.rootMotionDelta().x;
		// Per step the travel lies between Walk's and Run's speed.
		EXPECT_GE(d, 1.0f * dt - 1.0e-3f) << i;
		EXPECT_LE(d, 3.0f * dt + 1.0e-3f) << i;
		total += d;
	}
	EXPECT_GT(total, 1.5f);
}

TEST(AnimPlayerNonFinite, SpeedTimeAndDtIgnoreNaN)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	ASSERT_TRUE(p.play("Walk", 0.0f));
	p.setSpeed(std::nanf(""));
	AnimNotifyQueue q;
	p.update(0.25f, q);
	EXPECT_NEAR(p.time(), 0.25f, 1.0e-5f);
	p.update(std::nanf(""), q);
	EXPECT_NEAR(p.time(), 0.25f, 1.0e-5f);
	p.setTime(std::nanf(""));
	EXPECT_EQ(p.time(), 0.0f);
	for (uint32_t i = 0; i < p.pose().boneCount; ++i)
		EXPECT_TRUE(std::isfinite(p.pose().palette[i].GetTranslation().x));
}

TEST(AnimPlayerNonFinite, OverflowingStepKeepsTimeFinite)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	ASSERT_TRUE(p.play("Walk", 0.0f));
	AnimNotifyQueue q;
	p.update(0.25f, q);
	p.setSpeed(1.0e30f);
	p.update(1.0e30f, q);
	EXPECT_TRUE(std::isfinite(p.time()));
	EXPECT_NEAR(p.time(), 0.25f, 1.0e-5f);
	p.setSpeed(1.0f);
	p.update(0.25f, q);
	EXPECT_NEAR(p.time(), 0.5f, 1.0e-5f);
}

TEST(AnimPlayerNonFinite, SeekIsNotRootMotion)
{
	Skeleton sk = travelingBone();
	AnimationSet set;
	set.setClips({ travelClip("Walk", 1.0f) });
	AnimPlayer p;
	p.bind(&sk, &set);
	p.setApplyRootMotion(true);
	ASSERT_TRUE(p.play("Walk", 0.0f));
	AnimNotifyQueue q;
	p.update(0.5f, q);
	p.setTime(std::nanf(""));
	p.update(0.01f, q);
	EXPECT_NEAR(p.rootMotionDelta().x, 0.01f, 1.0e-3f);
}
