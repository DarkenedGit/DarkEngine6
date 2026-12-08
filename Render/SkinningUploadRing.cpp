#include "Render/SkinningUploadRing.h"
#include "Render/GpuAllocator.h"
#include "Core/HrCheck.h"
#include "Core/Log.h"
#include "Math/Matrix4f.h"

#include <cstring>

namespace Dark
{
	namespace
	{
		ComPtr<ID3D12Resource> CreateUpload(ID3D12Device* device, UINT64 size, const char* what, const wchar_t* name)
		{
			return GpuAllocator::createCommittedBuffer(device, size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, what, name);
		}

		void fillIdentity(float m[16])
		{
			std::memset(m, 0, 16 * sizeof(float));
			m[0] = m[5] = m[10] = m[15] = 1.0f;
		}

		void copyMat(float dst[16], const Math::Matrix4f& src)
		{
			src.store(dst);
		}
	} // namespace

	bool SkinningUploadRing::create(ID3D12Device* device)
	{
		m_buffer.Reset();
		m_dummy.Reset();
		m_mapped = nullptr;
		m_gpu = 0;
		m_dummyGpu = 0;
		m_frameSlot = 0;
		m_used = 0;
		if (!device)
		{
			DE_LOG_ERROR(LogCategory::Render, "SkinningUploadRing::create: null device");
			return false;
		}

		m_buffer = CreateUpload(device, kStride * kMaxInstances * kFrameCount, "CreateCommittedResource bone palettes", L"DE.Skinning.BonePalettes");
		m_dummy  = CreateUpload(device, kStride, "CreateCommittedResource bone dummy", L"DE.Skinning.BoneDummy");
		if (!m_buffer || !m_dummy)
			return false;

		if (FailedHr(m_buffer->Map(0, nullptr, reinterpret_cast<void**>(&m_mapped)), "Map bone palettes"))
			return false;
		UINT8* dummyMap = nullptr;
		if (FailedHr(m_dummy->Map(0, nullptr, reinterpret_cast<void**>(&dummyMap)), "Map bone dummy"))
			return false;

		std::memset(m_mapped, 0, static_cast<size_t>(kStride * kMaxInstances * kFrameCount));
		auto* dummyCb = reinterpret_cast<BonePaletteCB*>(dummyMap);
		for (uint32_t i = 0; i < AnimPose::kMaxBones; ++i)
		{
			fillIdentity(dummyCb->curr[i]);
			fillIdentity(dummyCb->prev[i]);
		}
		m_dummy->Unmap(0, nullptr);

		m_gpu = m_buffer->GetGPUVirtualAddress();
		m_dummyGpu = m_dummy->GetGPUVirtualAddress();
		DE_LOG_INFO(LogCategory::Render, "SkinningUploadRing: ready ({} instances x {} frames)", kMaxInstances, kFrameCount);
		return true;
	}

	void SkinningUploadRing::beginFrame(uint32_t frameIndex)
	{
		m_frameSlot = frameIndex % kFrameCount;
		m_used = 0;
	}

	D3D12_GPU_VIRTUAL_ADDRESS SkinningUploadRing::alloc(const AnimPose& pose)
	{
		if (!isValid())
			return 0;

		// One slot per pose. Each cascade, each local-shadow face, and each skinned
		// part redraws that same AnimPose. Copying it again used to fill this ring
		// once the lantern's six faces were live, and the color pass then skipped the body.
		for (uint32_t i = 0; i < m_used; ++i)
		{
			if (m_pose[i] == &pose)
				return m_gpu + (static_cast<UINT64>(m_frameSlot) * kMaxInstances + i) * kStride;
		}

		if (m_used >= kMaxInstances)
		{
			++m_skippedOverflow;
			if (!m_warnedOverflow)
			{
				DE_LOG_WARN(LogCategory::Render, "SkinningUploadRing: full this frame ({} poses), skipping skinned draws; {} skipped so far (logged once per session)", kMaxInstances,
				                m_skippedOverflow);
				m_warnedOverflow = true;
			}
			return 0;
		}

		m_pose[m_used] = &pose;
		auto* cb = reinterpret_cast<BonePaletteCB*>(m_mapped + (static_cast<size_t>(m_frameSlot) * kMaxInstances + m_used) * kStride);
		const uint32_t n = pose.boneCount > AnimPose::kMaxBones ? AnimPose::kMaxBones : pose.boneCount;
		for (uint32_t i = 0; i < AnimPose::kMaxBones; ++i)
		{
			if (i < n)
			{
				copyMat(cb->curr[i], pose.palette[i]);
				copyMat(cb->prev[i], pose.prevPalette[i]);
			}
			else
			{
				fillIdentity(cb->curr[i]);
				fillIdentity(cb->prev[i]);
			}
		}
		const D3D12_GPU_VIRTUAL_ADDRESS va = m_gpu + (static_cast<UINT64>(m_frameSlot) * kMaxInstances + m_used) * kStride;
		++m_used;
		return va;
	}
}
