#include "Terrain/FoliageFile.h"

#include "Core/AtomicFile.h"
#include "Core/ByteWriter.h"
#include "Core/Log.h"
#include "Core/PathText.h"

#include <fstream>

namespace Dark::Terrain
{
    namespace
    {
        constexpr uint64_t kHeaderBytes = 32ull;

        uint64_t foliageBytes(uint32_t count)
        {
            return kHeaderBytes + static_cast<uint64_t>(count) * static_cast<uint64_t>(sizeof(FoliageRecord));
        }

        bool countAccepted(uint32_t count)
        {
            return count <= kMaxFoliagePerFile;
        }
    }

    bool saveFoliageTile(const std::filesystem::path& path, int tileX, int tileZ, const FoliageRecord* records, uint32_t count)
    {
        if (count > 0 && records == nullptr)
        {
            DE_LOG_ERROR("FoliageFile: save '{}' null records", pathUtf8(path));
            return false;
        }
        if (!countAccepted(count))
        {
            DE_LOG_ERROR("FoliageFile: save '{}' count {} rejected", pathUtf8(path), count);
            return false;
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            if (records[i].kind >= static_cast<uint8_t>(FoliageKind::Count))
            {
                DE_LOG_ERROR("FoliageFile: save '{}' kind {} rejected", pathUtf8(path), static_cast<uint32_t>(records[i].kind));
                return false;
            }
        }

        std::error_code ec;
        if (path.has_parent_path())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec)
            {
                DE_LOG_ERROR("FoliageFile: failed to create directory for '{}' ({})", pathUtf8(path), ec.message());
                return false;
            }
        }

        ByteWriter out;
        out.reserve(kHeaderBytes + sizeof(FoliageRecord) * static_cast<size_t>(count));
        out.u32(kFoliageMagic);
        out.u32(kFoliageVersion);
        out.i32(static_cast<int32_t>(tileX));
        out.i32(static_cast<int32_t>(tileZ));
        out.u32(count);
        out.u32(0); // flags
        out.u32(0); // reserved
        out.u32(0); // reserved
        if (count > 0)
            out.podArray(records, count);
        std::string reason;
        if (writeFileAtomic(path, out.data(), &reason) != AtomicWriteResult::Ok)
        {
            DE_LOG_ERROR("FoliageFile: failed while writing '{}' ({})", pathUtf8(path), reason);
            return false;
        }
        return true;
    }

    bool loadFoliageTile(const std::filesystem::path& path, int expectTileX, int expectTileZ, std::vector<FoliageRecord>& out)
    {
        out.clear();

        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec)
        {
            DE_LOG_ERROR("FoliageFile: missing '{}'", pathUtf8(path));
            return false;
        }
        const std::uintmax_t fileBytes = std::filesystem::file_size(path, ec);
        if (ec)
        {
            DE_LOG_ERROR("FoliageFile: '{}' unreadable", pathUtf8(path));
            return false;
        }
        if (fileBytes > kMaxFoliageSidecarBytes)
        {
            DE_LOG_ERROR("FoliageFile: '{}' size {} exceeds cap", pathUtf8(path), static_cast<uint64_t>(fileBytes));
            return false;
        }
        if (fileBytes < kHeaderBytes)
        {
            DE_LOG_ERROR("FoliageFile: '{}' shorter than header", pathUtf8(path));
            return false;
        }

        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            DE_LOG_ERROR("FoliageFile: failed to open '{}' for read", pathUtf8(path));
            return false;
        }

        uint32_t magic   = 0;
        uint32_t version = 0;
        int32_t  tileX   = 0;
        int32_t  tileZ   = 0;
        uint32_t count   = 0;
        uint32_t flags   = 0;
        uint32_t reserved0 = 0;
        uint32_t reserved1 = 0;
        in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
        in.read(reinterpret_cast<char*>(&version), sizeof(version));
        in.read(reinterpret_cast<char*>(&tileX), sizeof(tileX));
        in.read(reinterpret_cast<char*>(&tileZ), sizeof(tileZ));
        in.read(reinterpret_cast<char*>(&count), sizeof(count));
        in.read(reinterpret_cast<char*>(&flags), sizeof(flags));
        in.read(reinterpret_cast<char*>(&reserved0), sizeof(reserved0));
        in.read(reinterpret_cast<char*>(&reserved1), sizeof(reserved1));
        if (!in)
        {
            DE_LOG_ERROR("FoliageFile: '{}' header read failed", pathUtf8(path));
            return false;
        }
        // Non-zero flags and reserved words are not a reject.
        (void)flags;
        (void)reserved0;
        (void)reserved1;

        if (magic != kFoliageMagic)
        {
            DE_LOG_ERROR("FoliageFile: '{}' magic {:08X} mismatch", pathUtf8(path), magic);
            return false;
        }
        // v1 bins predate variant and tint. Anything else is not a foliage tile.
        if (version != 1u && version != kFoliageVersion)
        {
            DE_LOG_ERROR("FoliageFile: '{}' version {} mismatch", pathUtf8(path), version);
            return false;
        }
        if (tileX != expectTileX || tileZ != expectTileZ)
        {
            DE_LOG_ERROR("FoliageFile: '{}' tile {},{} expected {},{}", pathUtf8(path), tileX, tileZ, expectTileX, expectTileZ);
            return false;
        }
        if (!countAccepted(count))
        {
            DE_LOG_ERROR("FoliageFile: '{}' count {} rejected", pathUtf8(path), count);
            return false;
        }
        const uint64_t need = foliageBytes(count);
        if (static_cast<uint64_t>(fileBytes) < need)
        {
            DE_LOG_ERROR("FoliageFile: '{}' truncated count {}", pathUtf8(path), count);
            return false;
        }
        if (count == 0)
            return true;

        out.resize(count);
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(need - kHeaderBytes));
        if (!in)
        {
            out.clear();
            DE_LOG_ERROR("FoliageFile: '{}' record read failed", pathUtf8(path));
            return false;
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            if (out[i].kind >= static_cast<uint8_t>(FoliageKind::Count))
            {
                const uint32_t kind = out[i].kind;
                out.clear();
                DE_LOG_ERROR("FoliageFile: '{}' kind {} rejected", pathUtf8(path), kind);
                return false;
            }
            if (version == 1u)
            {
                out[i].pad[0] = 0;
                out[i].pad[1] = 0;
                out[i].pad[2] = 0;
            }
        }
        return true;
    }

} // namespace Dark::Terrain
