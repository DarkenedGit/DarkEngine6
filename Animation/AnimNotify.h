#pragma once

#include "Animation/AnimationClip.h"

#include <cstdint>

namespace Dark
{
	struct AnimNotify
	{
		const char* name = "";
		float       time = 0.0f;
		int32_t     intPayload = 0;
		float       floatPayload = 0.0f;
		uint32_t    clipIndex = 0;
	};

	using AnimNotifyFn = void (*)(void* user, const AnimNotify& n);

	struct AnimNotifyListener
	{
		AnimNotifyFn fn = nullptr;
		void*        user = nullptr;
	};

	struct AnimNotifyQueue
	{
		static constexpr uint32_t kCapacity = 64;

		AnimNotify items[kCapacity]{};
		uint32_t   count = 0;

		bool push(const AnimNotify& n)
		{
			if (count >= kCapacity)
				return false;
			items[count++] = n;
			return true;
		}

		// Drops the oldest entry when full, so the newest events (the window a step lands in) survive.
		// Returns false when an entry was dropped.
		bool pushNewest(const AnimNotify& n)
		{
			const bool dropped = count >= kCapacity;
			if (dropped)
			{
				for (uint32_t i = 1; i < kCapacity; ++i)
					items[i - 1] = items[i];
				count = kCapacity - 1;
			}
			items[count++] = n;
			return !dropped;
		}

		void clear() { count = 0; }
	};

	constexpr uint32_t kMaxAnimNotifyListeners = 8;
}
