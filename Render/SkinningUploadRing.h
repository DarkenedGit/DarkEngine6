#pragma once

#include "Animation/Pose.h"
#include "Render/RenderItem.h"

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{
	using Microsoft::WRL::ComPtr;

	struct BonePaletteCB
	{
		float curr[AnimPose::kMaxBones][16];
		float prev[AnimPose::kMaxBones][16];
	};
	static_assert(sizeof(BonePaletteCB) == AnimPose::kMaxBones * 2u * 64u, "bone CBV size");
	static_assert(sizeof(BonePaletteCB) <= 65536u, "a CBV is at most 4096 float4");
	static_assert(sizeof(BonePaletteCB) % 256u == 0u, "CBV offsets are 256-byte aligned");

	class SkinningUploadRing
	{
	public:
		static constexpr uint32_t kFrameCount = 2;
		// One slot per distinct pose per frame, sized to the skinned palette cap.
		static constexpr uint32_t kMaxInstances = kMaxSkinnedPalettes;

		bool create(ID3D12Device* device);
		void beginFrame(uint32_t frameIndex);

		// Returns 0 if the ring is full this frame (skip the draw).
		// The same pose uploads once. Shadow faces and each skinned part pass it
		// again; a second copy fills the slots and the color pass skips the body.
		D3D12_GPU_VIRTUAL_ADDRESS alloc(const AnimPose& pose);
		D3D12_GPU_VIRTUAL_ADDRESS dummyGpuVa() const { return m_dummyGpu; }

		bool isValid() const { return m_buffer && m_mapped && m_dummy; }

	private:
		static constexpr UINT64 kStride = sizeof(BonePaletteCB);

		ComPtr<ID3D12Resource>    m_buffer;
		ComPtr<ID3D12Resource>    m_dummy;
		UINT8*                    m_mapped = nullptr;
		D3D12_GPU_VIRTUAL_ADDRESS m_gpu    = 0;
		D3D12_GPU_VIRTUAL_ADDRESS m_dummyGpu = 0;
		uint32_t                  m_frameSlot = 0;
		uint32_t                  m_used      = 0;
		bool                      m_warnedOverflow  = false; // once per session
		uint32_t                  m_skippedOverflow = 0;     // poses refused since create
		// Keyed by address. Callers pass the component pose, which stays live for the frame.
		const AnimPose*           m_pose[kMaxInstances]{};
	};
}
