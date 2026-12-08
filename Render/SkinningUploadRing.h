#pragma once

#include "Animation/Pose.h"

#include <cstdint>
#include <vector>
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

	class Renderer;

	// One upload buffer with kFrameCount frame slots, each holding `capacity` bone palettes, one
	// per distinct pose. The capacity starts at content/render/skinning.json initialPosesPerFrame
	// and grows at a frame boundary when a frame asks for more distinct poses than it holds.
	class SkinningUploadRing
	{
	public:
		static constexpr uint32_t kFrameCount = 2;

		// `retireTo` takes the old buffer when the ring grows; null releases it at once, so it is
		// only for rings no GPU work references (tests).
		bool create(ID3D12Device* device, Renderer* retireTo = nullptr);
		// Frame boundary. Grows the ring first when the last frame asked for more distinct poses
		// than it holds. The old buffer goes to `retireTo` and is released once the graphics fence
		// passes this frame's signal, after the in-flight frames that use it.
		void beginFrame(uint32_t frameIndex);

		// Returns 0 if the ring is full this frame (skip the draw); the pose still counts toward
		// the demand that grows the ring at the next frame boundary.
		// The same pose uploads once. Shadow faces and each skinned part pass it
		// again; a second copy fills the slots and the color pass skips the body.
		D3D12_GPU_VIRTUAL_ADDRESS alloc(const AnimPose& pose);
		D3D12_GPU_VIRTUAL_ADDRESS dummyGpuVa() const { return m_dummyGpu; }

		bool isValid() const { return m_buffer && m_mapped && m_dummy; }

		uint32_t capacity() const { return m_capacity; }
	private:
		static constexpr UINT64 kStride = sizeof(BonePaletteCB);

		// Creates an upload buffer with kFrameCount slots of `capacity` palettes and maps it.
		bool allocateBuffer(uint32_t capacity, ComPtr<ID3D12Resource>& buffer, UINT8*& mapped) const;
		void growIfNeeded();

		ComPtr<ID3D12Resource>    m_buffer;
		ComPtr<ID3D12Resource>    m_dummy;
		UINT8*                    m_mapped = nullptr;
		D3D12_GPU_VIRTUAL_ADDRESS m_gpu    = 0;
		D3D12_GPU_VIRTUAL_ADDRESS m_dummyGpu = 0;
		ID3D12Device*             m_device   = nullptr;
		Renderer*                 m_retireTo = nullptr;
		uint32_t                  m_frameSlot = 0;
		uint32_t                  m_used      = 0;
		uint32_t                  m_capacity  = 0; // slots per frame in m_buffer
		uint32_t                  m_limit     = 0; // configured maxPosesPerFrame; 0 = none
		bool                      m_warnedLimit  = false; // once per session
		uint32_t                  m_skippedLimit = 0;     // poses refused at the limit since create
		// Distinct poses this frame that found the ring full.
		std::vector<const AnimPose*> m_refused;
		// Keyed by address. Callers pass the component pose, which stays live for the frame.
		std::vector<const AnimPose*> m_pose;
	};
}
