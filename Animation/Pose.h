#pragma once

#include "Math/Matrix4f.h"
#include <cstdint>

namespace Dark
{
	struct AnimPose
	{
		// Shared by the loader, the CPU palettes and every skinning shader (cbuffer BonePalette and
		// SkinnedInstance.hlsli). Joint indices are packed in 8 bits, so it cannot pass 256.
		static constexpr uint32_t kMaxBones = 128;
		static_assert(kMaxBones <= 256, "JOINTS_0 is packed in 8 bits per influence");
		static_assert(kMaxBones % 32 == 0, "instanced palettes are read in 32-bone chunks");

		Math::Matrix4f palette[kMaxBones];
		Math::Matrix4f prevPalette[kMaxBones];
		Math::Matrix4f jointWorld[kMaxBones]; // armature/model space; debug draw + root motion
		uint32_t       boneCount = 0;
	};
}
