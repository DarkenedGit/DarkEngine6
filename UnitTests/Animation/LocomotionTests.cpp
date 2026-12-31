#include <gtest/gtest.h>

#include "Animation/AnimGraph.h"
#include "Animation/AnimGraphJson.h"
#include "Animation/AnimSampler.h"
#include "Animation/Locomotion.h"
#include "Assets/GltfLoader.h"
#include "Core/ContentRoots.h"
#include "StubGltf.h"

#include <cmath>
#include <fstream>
#include <memory>
#include <sstream>

using namespace Dark;
using namespace Dark::Math;

namespace
{
std::filesystem::path findContentFile(const char* relativeUnderContent)
{
	for (const auto& root : contentRootCandidates())
	{
		std::error_code ec;
		const auto      p = root / relativeUnderContent;
		if (std::filesystem::exists(p, ec) && !ec)
			return p;
	}
	return {};
}

std::string readText(const std::filesystem::path& path)
{
	std::ifstream in(path, std::ios::binary);
	if (!in)
		return {};
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

bool bindGraph(const char* gltfRel, const char* jsonRel, GltfCpuModel& cpu, AssetRef<AnimationSet>& set, AnimGraphDef& def, AnimGraphInstance& graph)
{
	auto gltf = findContentFile(gltfRel);
	const auto jsonPath = findContentFile(jsonRel);
	if (jsonPath.empty())
		return false;
	if (gltf.empty())
		gltf = Dark::TestStub::stubGltfForAnimJson(jsonPath);
	if (gltf.empty() || !parseGltfFile(gltf, cpu))
		return false;
	set = std::make_shared<AnimationSet>();
	set->setFromParsed(cpu);
	const std::string text = readText(jsonPath);
	if (!parseAnimGraphJson(text.c_str(), *set, def))
		return false;
	def.animSet = set;
	if (!graph.bind(&def, &cpu.skeleton))
		return false;
	graph.evaluate();
	return true;
}
} // namespace

TEST(LocomotionSample, SidewaysBeatsForward)
{
	const Quaternion facing = Quaternion::IDENTITY;
	const LocomotionSample right = locomotionSample(Vector3f{ 6.0f, 0.0f, 0.0f }, facing);
	EXPECT_NEAR(right.speed, 6.0f, 1.0e-4f);
	EXPECT_NEAR(right.strafe, 6.0f, 1.0e-4f);

	const LocomotionSample left = locomotionSample(Vector3f{ -4.0f, 1.0f, 0.0f }, facing);
	EXPECT_NEAR(left.speed, 4.0f, 1.0e-4f);
	EXPECT_NEAR(left.strafe, -4.0f, 1.0e-4f);

	const LocomotionSample forward = locomotionSample(Vector3f{ 0.0f, 0.0f, 8.0f }, facing);
	EXPECT_NEAR(forward.speed, 8.0f, 1.0e-4f);
	EXPECT_NEAR(forward.strafe, 0.0f, 1.0e-4f);

	const LocomotionSample diagonal = locomotionSample(Vector3f{ 3.0f, 0.0f, 3.0f }, facing);
	EXPECT_NEAR(diagonal.strafe, 0.0f, 1.0e-4f);

	const LocomotionSample stopped = locomotionSample(Vector3f{ 0.0f, 2.0f, 0.0f }, facing);
	EXPECT_NEAR(stopped.speed, 0.0f, 1.0e-4f);
	EXPECT_NEAR(stopped.strafe, 0.0f, 1.0e-4f);
}

TEST(LocomotionGraph, HumanStrafeSelectsSideStep)
{
	GltfCpuModel           cpu;
	AssetRef<AnimationSet> set;
	AnimGraphDef           def;
	AnimGraphInstance      graph;
	ASSERT_TRUE(bindGraph("models/human.gltf", "models/human.anim.json", cpu, set, def, graph));
	EXPECT_STREQ(graph.currentStateName(), "Idle");

	graph.setFloat("speed", 2.0f);
	graph.setFloat("strafe", 2.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "StrafeRight");

	graph.setFloat("strafe", -2.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "StrafeLeft");

	graph.setFloat("speed", 12.0f);
	graph.setFloat("strafe", -12.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "StrafeRunLeft");

	graph.setFloat("strafe", 0.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Run");

	graph.setFloat("speed", 0.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Walk");
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Idle");

	graph.setFloat("speed", 4.0f);
	graph.setBool("backward", true);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "WalkBack");
	graph.setFloat("speed", 14.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "RunBack");

	graph.setBool("backward", false);
	graph.setBool("crouch", true);
	graph.setFloat("speed", 0.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Crouch");
	graph.setFloat("speed", 3.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "CrouchWalk");
	graph.setBool("crouch", false);
	graph.setFloat("speed", 0.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Idle");
}

TEST(LocomotionGraph, SwimDiveTreadAndStand)
{
	GltfCpuModel           cpu;
	AssetRef<AnimationSet> set;
	AnimGraphDef           def;
	AnimGraphInstance      graph;
	ASSERT_TRUE(bindGraph("models/human.gltf", "models/human.anim.json", cpu, set, def, graph));
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Idle");

	graph.setBool("swimming", true);
	graph.setBool("swimMove", true);
	ASSERT_TRUE(graph.setTrigger("dive"));
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Dive");

	AnimNotifyQueue notes;
	graph.player().update(0.6f, notes);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Swim");

	graph.setBool("swimMove", false);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Tread");

	graph.setBool("swimMove", true);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Swim");

	graph.setBool("swimming", false);
	graph.setFloat("speed", 0.0f);
	ASSERT_TRUE(graph.setTrigger("standup"));
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "StandUp");
	graph.player().update(0.7f, notes);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Idle");
}

TEST(LocomotionGraph, SkeletonDiesFromSideStep)
{
	GltfCpuModel           cpu;
	AssetRef<AnimationSet> set;
	AnimGraphDef           def;
	AnimGraphInstance      graph;
	ASSERT_TRUE(bindGraph("models/skeleton.gltf", "models/skeleton.anim.json", cpu, set, def, graph));

	graph.setFloat("speed", 12.0f);
	graph.setFloat("strafe", 12.0f);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "StrafeRight");
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "StrafeRunRight");

	graph.setBool("dead", true);
	graph.evaluate();
	EXPECT_STREQ(graph.currentStateName(), "Die");
}

TEST(LocomotionYaw, OffsetMatchesTravelRelativeToFacing)
{
	const Quaternion facing = Quaternion::IDENTITY;
	EXPECT_NEAR(locomotionYawOffset(Vector3f{ 0.0f, 0.0f, 4.0f }, facing), 0.0f, 1.0e-4f);
	EXPECT_NEAR(locomotionYawOffset(Vector3f{ 4.0f, 0.0f, 0.0f }, facing), HalfPi, 1.0e-4f);
	EXPECT_NEAR(locomotionYawOffset(Vector3f{ -4.0f, 0.0f, 0.0f }, facing), -HalfPi, 1.0e-4f);
	EXPECT_NEAR(locomotionYawOffset(Vector3f{ 0.2f, 0.0f, 0.0f }, facing), 0.0f, 1.0e-4f);
	EXPECT_NEAR(approachAngle(0.0f, HalfPi, 10.0f, 0.1f), 1.0f, 1.0e-4f);
}

TEST(AimLocomotion, ZonesClampLegsThenStrafeThenBack)
{
	const Quaternion facing = Quaternion::IDENTITY;
	auto at = [](float degrees, float speed) {
		const float r = degrees * DegToRad;
		return Vector3f{ std::sinf(r) * speed, 0.0f, std::cosf(r) * speed };
	};
	constexpr float kLeg = 75.0f * DegToRad;

	const AimLocomotion ahead = aimLocomotion(at(40.0f, 4.0f), facing);
	EXPECT_FALSE(ahead.backward);
	EXPECT_NEAR(ahead.strafe, 0.0f, 1.0e-3f);
	EXPECT_NEAR(ahead.lowerYaw, 40.0f * DegToRad, 1.0e-3f);

	const AimLocomotion side = aimLocomotion(at(90.0f, 6.0f), facing);
	EXPECT_FALSE(side.backward);
	EXPECT_NEAR(side.strafe, 6.0f, 1.0e-3f);
	EXPECT_NEAR(side.lowerYaw, kLeg, 1.0e-3f);

	const AimLocomotion sideLeft = aimLocomotion(at(-100.0f, 6.0f), facing);
	EXPECT_FALSE(sideLeft.backward);
	EXPECT_NEAR(sideLeft.strafe, -6.0f, 1.0e-3f);
	EXPECT_NEAR(sideLeft.lowerYaw, -kLeg, 1.0e-3f);

	const AimLocomotion back = aimLocomotion(at(180.0f, 8.0f), facing);
	EXPECT_TRUE(back.backward);
	EXPECT_NEAR(back.strafe, 0.0f, 1.0e-3f);
	EXPECT_NEAR(back.lowerYaw, 0.0f, 1.0e-3f);
	EXPECT_NEAR(back.speed, 8.0f, 1.0e-3f);
}

TEST(LocomotionYaw, LowerBodyTurnsUpperBodyStays)
{
	Skeleton sk;
	sk.meshWorld = Matrix4f();
	auto add = [&](const char* name, int parent, Vector3f t) {
		Joint j;
		j.name = name;
		j.parent = parent;
		j.restT = t;
		j.restR = Quaternion::IDENTITY;
		j.restS = Vector3f(1.0f, 1.0f, 1.0f);
		j.inverseBind = Matrix4f();
		sk.joints.push_back(j);
	};
	add("Hips", -1, Vector3f(0.0f, 0.0f, 0.0f));
	add("Spine", 0, Vector3f(0.0f, 1.0f, 0.0f));
	add("Chest", 1, Vector3f(0.0f, 0.0f, 1.0f));
	add("Foot", 0, Vector3f(0.0f, -1.0f, 1.0f));
	sk.fkOrder = { 0, 1, 2, 3 };

	Vector3f T[4];
	Quaternion R[4];
	Vector3f S[4];
	for (int i = 0; i < 4; ++i)
	{
		T[i] = sk.joints[static_cast<size_t>(i)].restT;
		R[i] = Quaternion::IDENTITY;
		S[i] = Vector3f(1.0f, 1.0f, 1.0f);
	}
	applyLocomotionYawSplit(sk, R, 4, HalfPi);
	AnimPose pose{};
	localToPalette(sk, T, R, S, pose);

	const Vector3f foot = pose.jointWorld[3].GetTranslation();
	const Vector3f chest = pose.jointWorld[2].GetTranslation();
	EXPECT_NEAR(foot.x, 1.0f, 1.0e-3f);
	EXPECT_NEAR(foot.y, -1.0f, 1.0e-3f);
	EXPECT_NEAR(foot.z, 0.0f, 1.0e-3f);
	EXPECT_NEAR(chest.x, 0.0f, 1.0e-3f);
	EXPECT_NEAR(chest.y, 1.0f, 1.0e-3f);
	EXPECT_NEAR(chest.z, 1.0f, 1.0e-3f);
}

TEST(ChargeWindup, AttackPullsTheArmBackAndTheBlockDrivesItForward)
{
	Skeleton sk;
	sk.meshWorld = Matrix4f();
	auto add = [&](const char* name, int parent, Vector3f t) {
		Joint j;
		j.name = name;
		j.parent = parent;
		j.restT = t;
		j.restR = Quaternion::IDENTITY;
		j.restS = Vector3f(1.0f, 1.0f, 1.0f);
		j.inverseBind = Matrix4f();
		sk.joints.push_back(j);
	};
	add("Chest", -1, Vector3f(0.0f, 1.0f, 0.0f));
	add("R_UpperArm", 0, Vector3f(-0.16f, 0.14f, 0.0f));
	add("R_LowerArm", 1, Vector3f(0.0f, -0.26f, 0.06f));
	sk.fkOrder = { 0, 1, 2 };

	auto handZ = [&](ChargeWindup wind) {
		Vector3f T[3];
		Quaternion R[3];
		Vector3f S[3];
		for (int i = 0; i < 3; ++i)
		{
			T[i] = sk.joints[static_cast<size_t>(i)].restT;
			R[i] = Quaternion::IDENTITY;
			S[i] = Vector3f(1.0f, 1.0f, 1.0f);
		}
		applyChargeWindup(sk, R, 3, wind);
		AnimPose pose{};
		localToPalette(sk, T, R, S, pose);
		return pose.jointWorld[2].GetTranslation().z;
	};

	const float rest = handZ({});
	ChargeWindup cock;
	cock.attack = 1.0f;
	EXPECT_LT(handZ(cock), rest - 0.05f);
	ChargeWindup strike;
	strike.blockStrike = 1.0f;
	EXPECT_GT(handZ(strike), rest);

	ChargeWindup pose;
	stepChargeWindup(pose, 0.40f, true, 0.40f, 0.40f, true, 0.45f, 0.45f, false);
	EXPECT_GT(pose.attack, 0.8f);
	EXPECT_GT(pose.block, 0.8f);
	EXPECT_NEAR(pose.blockStrike, 0.0f, 1.0e-3f);
	stepChargeWindup(pose, 0.05f, false, 0.0f, 0.40f, false, 0.0f, 0.45f, true);
	EXPECT_GT(pose.blockStrike, 0.4f);
	EXPECT_LT(pose.attack, 0.8f);
}

namespace
{
	Skeleton impactSkeleton(bool withHead)
	{
		Skeleton sk;
		sk.meshWorld = Matrix4f();
		auto add = [&](const char* name, int parent) {
			Joint j;
			j.name = name;
			j.parent = parent;
			j.restT = Vector3f(0.0f, 0.0f, 0.0f);
			j.restR = Quaternion::IDENTITY;
			j.restS = Vector3f(1.0f, 1.0f, 1.0f);
			j.inverseBind = Matrix4f();
			sk.joints.push_back(j);
		};
		add("Hips", -1);
		add("Spine", 0);
		add("Chest", 1);
		if (withHead)
			add("Head", 2);
		add("R_UpperArm", 2);
		add("R_LowerArm", 0);
		add("L_UpperArm", 2);
		add("L_LowerArm", 0);
		const int n = static_cast<int>(sk.joints.size());
		sk.fkOrder.resize(static_cast<size_t>(n));
		for (int i = 0; i < n; ++i)
			sk.fkOrder[static_cast<size_t>(i)] = i;
		return sk;
	}

	int jointIndex(const Skeleton& sk, const char* name)
	{
		for (int i = 0; i < static_cast<int>(sk.joints.size()); ++i)
		{
			if (sk.joints[static_cast<size_t>(i)].name == name)
				return i;
		}
		return -1;
	}

	void identityLocals(const Skeleton& sk, Quaternion* R)
	{
		for (uint32_t i = 0; i < static_cast<uint32_t>(sk.joints.size()); ++i)
			R[i] = Quaternion::IDENTITY;
	}

	void expectIdentity(const Quaternion& q)
	{
		EXPECT_NEAR(q.w, 1.0f, 1.0e-4f);
		EXPECT_NEAR(q.x, 0.0f, 1.0e-4f);
		EXPECT_NEAR(q.y, 0.0f, 1.0e-4f);
		EXPECT_NEAR(q.z, 0.0f, 1.0e-4f);
	}

	// Spine and Chest rest along +Y so a local Z roll moves the chest off the axis.
	Skeleton cornerLeanSkeleton(bool withSpine)
	{
		Skeleton sk;
		sk.meshWorld = Matrix4f();
		auto add = [&](const char* name, int parent, Vector3f t) {
			Joint j;
			j.name = name;
			j.parent = parent;
			j.restT = t;
			j.restR = Quaternion::IDENTITY;
			j.restS = Vector3f(1.0f, 1.0f, 1.0f);
			j.inverseBind = Matrix4f();
			sk.joints.push_back(j);
		};

		add("Hips", -1, Vector3f(0.0f, 0.0f, 0.0f));
		int chestParent = 0;
		if (withSpine)
		{
			add("Spine", 0, Vector3f(0.0f, 0.18f, 0.0f));
			chestParent = 1;
		}
		add("Chest", chestParent, Vector3f(0.0f, 0.18f, 0.0f));
		const int chest = static_cast<int>(sk.joints.size()) - 1;
		add("Neck", chest, Vector3f(0.0f, 0.16f, 0.0f));
		const int neck = static_cast<int>(sk.joints.size()) - 1;
		add("Head", neck, Vector3f(0.0f, 0.14f, 0.0f));
		add("L_UpperArm", chest, Vector3f(0.16f, 0.0f, 0.0f));
		add("R_UpperArm", chest, Vector3f(-0.16f, 0.0f, 0.0f));
		add("L_UpperLeg", 0, Vector3f(0.0f, 0.0f, 0.0f));
		const int lUpper = static_cast<int>(sk.joints.size()) - 1;
		add("L_LowerLeg", lUpper, Vector3f(0.0f, 0.0f, 0.0f));
		const int lLower = static_cast<int>(sk.joints.size()) - 1;
		add("L_Foot", lLower, Vector3f(0.0f, 0.0f, 0.0f));
		add("R_UpperLeg", 0, Vector3f(0.0f, 0.0f, 0.0f));
		const int rUpper = static_cast<int>(sk.joints.size()) - 1;
		add("R_LowerLeg", rUpper, Vector3f(0.0f, 0.0f, 0.0f));
		const int rLower = static_cast<int>(sk.joints.size()) - 1;
		add("R_Foot", rLower, Vector3f(0.0f, 0.0f, 0.0f));

		const int n = static_cast<int>(sk.joints.size());
		sk.fkOrder.resize(static_cast<size_t>(n));
		for (int i = 0; i < n; ++i)
			sk.fkOrder[static_cast<size_t>(i)] = static_cast<uint32_t>(i);
		return sk;
	}
}

TEST(PartImpact, RightArmTwistsThatArmAndSpineFlinchStillApplies)
{
	const Skeleton sk = impactSkeleton(true);
	const int spine = jointIndex(sk, "Spine");
	const int rightUpper = jointIndex(sk, "R_UpperArm");
	const int rightLower = jointIndex(sk, "R_LowerArm");
	const int leftUpper = jointIndex(sk, "L_UpperArm");
	const int head = jointIndex(sk, "Head");
	ASSERT_GE(spine, 0);
	ASSERT_GE(head, 0);

	Quaternion R[8];
	identityLocals(sk, R);
	PartImpactWeights impact{};
	impact.weight[1] = 1.0f;
	applyHitFlinch(sk, R, static_cast<uint32_t>(sk.joints.size()), 1.0f, 0.0f);
	applyPartImpact(sk, R, static_cast<uint32_t>(sk.joints.size()), impact);

	const float limbHalf = 0.35f * 0.5f;
	const float flinchHalf = 0.30f * 0.5f;
	EXPECT_NEAR(R[rightUpper].w, std::cos(limbHalf), 1.0e-4f);
	EXPECT_NEAR(R[rightUpper].x, std::sin(limbHalf), 1.0e-4f);
	EXPECT_NEAR(R[rightLower].w, std::cos(limbHalf), 1.0e-4f);
	EXPECT_NEAR(R[rightLower].x, std::sin(limbHalf), 1.0e-4f);
	EXPECT_NEAR(R[leftUpper].w, 1.0f, 1.0e-4f);
	EXPECT_NEAR(R[head].w, 1.0f, 1.0e-4f);
	EXPECT_NEAR(R[spine].w, std::cos(flinchHalf), 1.0e-4f);
	EXPECT_NEAR(R[spine].x, std::sin(flinchHalf), 1.0e-4f);
}

TEST(PartImpact, ZeroWeightLeavesEveryJoint)
{
	const Skeleton sk = impactSkeleton(true);
	Quaternion R[8];
	identityLocals(sk, R);
	applyPartImpact(sk, R, static_cast<uint32_t>(sk.joints.size()), {});
	for (uint32_t i = 0; i < static_cast<uint32_t>(sk.joints.size()); ++i)
		EXPECT_NEAR(R[i].w, 1.0f, 1.0e-4f);
}

TEST(PartImpact, MissingHeadJointLeavesThePoseUnchanged)
{
	const Skeleton sk = impactSkeleton(false);
	ASSERT_EQ(jointIndex(sk, "Head"), -1);
	Quaternion R[8];
	identityLocals(sk, R);
	PartImpactWeights impact{};
	impact.weight[0] = 1.0f;
	applyPartImpact(sk, R, static_cast<uint32_t>(sk.joints.size()), impact);
	for (uint32_t i = 0; i < static_cast<uint32_t>(sk.joints.size()); ++i)
		EXPECT_NEAR(R[i].w, 1.0f, 1.0e-4f);
}

TEST(CornerLean, PoseUsesHumanBoneLengths)
{
	const Skeleton sk = cornerLeanSkeleton(true);
	const uint32_t n = static_cast<uint32_t>(sk.joints.size());
	const int hips = jointIndex(sk, "Hips");
	const int chest = jointIndex(sk, "Chest");
	const int head = jointIndex(sk, "Head");
	const int leftArm = jointIndex(sk, "L_UpperArm");
	const int rightArm = jointIndex(sk, "R_UpperArm");
	const int legs[] = {
		jointIndex(sk, "L_UpperLeg"),
		jointIndex(sk, "L_LowerLeg"),
		jointIndex(sk, "L_Foot"),
		jointIndex(sk, "R_UpperLeg"),
		jointIndex(sk, "R_LowerLeg"),
		jointIndex(sk, "R_Foot"),
	};
	ASSERT_GE(hips, 0);
	ASSERT_GE(chest, 0);
	ASSERT_GE(head, 0);
	ASSERT_GE(leftArm, 0);
	ASSERT_GE(rightArm, 0);

	Quaternion R[16];
	identityLocals(sk, R);
	applyCornerLean(sk, R, n, 1.0f, 1.0f);

	Vector3f T[16];
	Vector3f S[16];
	for (uint32_t i = 0; i < n; ++i)
	{
		T[i] = sk.joints[static_cast<size_t>(i)].restT;
		S[i] = Vector3f(1.0f, 1.0f, 1.0f);
	}
	AnimPose pose{};
	localToPalette(sk, T, R, S, pose);
	EXPECT_GT(pose.jointWorld[chest].GetTranslation().x, 0.05f);
	EXPECT_GT(pose.jointWorld[head].GetTranslation().x, 0.0f);

	expectIdentity(R[hips]);
	for (int leg : legs)
	{
		ASSERT_GE(leg, 0);
		expectIdentity(R[leg]);
	}
	EXPECT_LT(R[leftArm].w, 0.999f);
	expectIdentity(R[rightArm]);

	identityLocals(sk, R);
	applyCornerLean(sk, R, n, 1.0f, 0.0f);
	expectIdentity(R[leftArm]);
	expectIdentity(R[rightArm]);
	localToPalette(sk, T, R, S, pose);
	EXPECT_GT(pose.jointWorld[chest].GetTranslation().x, 0.05f);

	identityLocals(sk, R);
	applyCornerLean(sk, R, n, -1.0f, 1.0f);
	localToPalette(sk, T, R, S, pose);
	EXPECT_LT(pose.jointWorld[chest].GetTranslation().x, -0.05f);
	EXPECT_LT(pose.jointWorld[head].GetTranslation().x, 0.0f);
	expectIdentity(R[leftArm]);
	EXPECT_LT(R[rightArm].w, 0.999f);
	expectIdentity(R[hips]);
	for (int leg : legs)
		expectIdentity(R[leg]);

	const Skeleton missing = cornerLeanSkeleton(false);
	ASSERT_EQ(jointIndex(missing, "Spine"), -1);
	const uint32_t missingCount = static_cast<uint32_t>(missing.joints.size());
	Quaternion kept[16];
	identityLocals(missing, kept);
	applyCornerLean(missing, kept, missingCount, 1.0f, 1.0f);
	for (uint32_t i = 0; i < missingCount; ++i)
		expectIdentity(kept[i]);
}
