#include "Render/SkinningUploadRing.h"
#include "Render/GpuAllocator.h"
#include "Render/Renderer.h"
#include "Render/SkinningRingConfig.h"
#include "Core/HrCheck.h"
#include "Core/Log.h"
#include "Math/Matrix4f.h"

#include <cstring>
#include <utility>

namespace Dark
{
	namespace
	{
		GpuResource CreateUpload(GpuAllocator& allocator, UINT64 size, const wchar_t* name)
		{
			GpuResource out;
			allocator.createBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, name, out);
			return out;
		}

		GpuAllocator* allocatorFrom(ID3D12Device* device, Renderer* retireTo)
		{
			if (retireTo)
			{
				if (GpuAllocator* allocator = retireTo->gpuAllocator())
					return allocator;
			}
			return GpuAllocator::fromDevice(device);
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

	bool SkinningUploadRing::allocateBuffer(GpuAllocator& allocator, uint32_t capacity, GpuResource& buffer, UINT8*& mapped) const
	{
		buffer.reset();
		mapped = nullptr;
		const UINT64 bytes = kStride * static_cast<UINT64>(capacity) * kFrameCount;
		if (!allocator.createBuffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.Skinning.BonePalettes", buffer))
			return false;
		if (FailedHr(buffer->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Map bone palettes"))
		{
			buffer.reset();
			return false;
		}
		std::memset(mapped, 0, static_cast<size_t>(bytes));
		return true;
	}

	bool SkinningUploadRing::create(ID3D12Device* device, Renderer* retireTo)
	{
		m_buffer.reset();
		m_dummy.reset();
		m_mapped = nullptr;
		m_gpu = 0;
		m_dummyGpu = 0;
		m_device = device;
		m_retireTo = retireTo;
		m_frameSlot = 0;
		m_used = 0;
		m_capacity = 0;
		m_refused.clear();
		m_pose.clear();
		if (!device)
		{
			DE_LOG_ERROR(LogCategory::Render, "SkinningUploadRing::create: null device");
			return false;
		}

		GpuAllocator* allocator = allocatorFrom(device, retireTo);
		if (!allocator)
		{
			DE_LOG_ERROR(LogCategory::Render, "SkinningUploadRing::create: no GpuAllocator");
			return false;
		}

		const SkinningRingConfig& config = skinningRingConfig();
		m_limit = config.maxPosesPerFrame;
		if (!allocateBuffer(*allocator, config.initialPosesPerFrame, m_buffer, m_mapped))
			return false;
		m_capacity = config.initialPosesPerFrame;
		m_pose.assign(m_capacity, nullptr);

		m_dummy = CreateUpload(*allocator, kStride, L"DE.Skinning.BoneDummy");
		if (!m_dummy)
			return false;
		UINT8* dummyMap = nullptr;
		if (FailedHr(m_dummy->Map(0, nullptr, reinterpret_cast<void**>(&dummyMap)), "Map bone dummy"))
			return false;

		auto* dummyCb = reinterpret_cast<BonePaletteCB*>(dummyMap);
		for (uint32_t i = 0; i < AnimPose::kMaxBones; ++i)
		{
			fillIdentity(dummyCb->curr[i]);
			fillIdentity(dummyCb->prev[i]);
		}
		m_dummy->Unmap(0, nullptr);

		m_gpu = m_buffer->GetGPUVirtualAddress();
		m_dummyGpu = m_dummy->GetGPUVirtualAddress();
		DE_LOG_INFO(LogCategory::Render, "SkinningUploadRing: ready ({} poses per frame x {} frames, limit {})", m_capacity, kFrameCount, m_limit);
		return true;
	}

	void SkinningUploadRing::growIfNeeded()
	{
		const size_t demand64 = static_cast<size_t>(m_used) + m_refused.size();
		const uint32_t demand = demand64 > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(demand64);
		const uint32_t next = nextSkinningRingCapacity(m_capacity, demand, m_limit);
		if (next <= m_capacity)
			return;

		GpuAllocator* allocator = allocatorFrom(m_device, m_retireTo);
		if (!allocator)
		{
			DE_LOG_ERROR(LogCategory::Render, "SkinningUploadRing: no GpuAllocator; keeping {} poses per frame", m_capacity);
			return;
		}

		GpuResource buffer;
		UINT8*      mapped = nullptr;
		if (!allocateBuffer(*allocator, next, buffer, mapped))
		{
			DE_LOG_ERROR(LogCategory::Render, "SkinningUploadRing: could not grow from {} to {} poses per frame; keeping the current size", m_capacity, next);
			return;
		}
		// The old buffer may still be read by in-flight frames. deferRelease holds it until the
		// graphics fence passes this frame's signal.
		if (m_retireTo)
			m_retireTo->deferRelease(std::move(m_buffer));
		m_buffer   = std::move(buffer);
		m_mapped   = mapped;
		m_gpu      = m_buffer->GetGPUVirtualAddress();
		DE_LOG_INFO(LogCategory::Render, "SkinningUploadRing: grew from {} to {} poses per frame (last frame asked for {})", m_capacity, next, demand);
		m_capacity = next;
		m_pose.resize(m_capacity, nullptr);
	}

	void SkinningUploadRing::beginFrame(uint32_t frameIndex)
	{
		growIfNeeded();
		m_frameSlot = frameIndex % kFrameCount;
		m_used = 0;
		m_refused.clear();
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
				return m_gpu + (static_cast<UINT64>(m_frameSlot) * m_capacity + i) * kStride;
		}

		if (m_used >= m_capacity)
		{
			bool seen = false;
			for (const AnimPose* p : m_refused)
			{
				if (p == &pose)
				{
					seen = true;
					break;
				}
			}
			if (!seen)
			{
				m_refused.push_back(&pose);
				// Without a limit the next frame boundary grows the ring, which logs. At the limit
				// the ring cannot grow, so say so once.
				if (m_limit != 0 && m_capacity >= m_limit)
				{
					++m_skippedLimit;
					if (!m_warnedLimit)
					{
						DE_LOG_WARN(LogCategory::Render,
										"SkinningUploadRing: at its configured limit ({} poses per frame), skipping skinned draws; {} skipped so far (logged once per session)",
										m_limit, m_skippedLimit);
						m_warnedLimit = true;
					}
				}
			}
			return 0;
		}

		m_pose[m_used] = &pose;
		auto* cb = reinterpret_cast<BonePaletteCB*>(m_mapped + (static_cast<size_t>(m_frameSlot) * m_capacity + m_used) * kStride);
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
		const D3D12_GPU_VIRTUAL_ADDRESS va = m_gpu + (static_cast<UINT64>(m_frameSlot) * m_capacity + m_used) * kStride;
		++m_used;
		return va;
	}
}
