#include "Render/BrdfLutCache.h"

#include "Core/ContentRoots.h"
#include "Core/Log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace Dark
{
    namespace
    {
        constexpr uint32_t kBrdfLutMagic = 0x554c4544u; // 'DELU'

        void lutFileName(char* name, size_t nameBytes, uint32_t size, uint32_t samples)
        {
            std::snprintf(name, nameBytes, "brdf_lut_%u_%u.bin", size, samples);
        }

        std::string pathUtf8(const std::filesystem::path& path)
        {
            const std::u8string u8 = path.generic_u8string();
            return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
        }
    } // namespace

    std::filesystem::path brdfLutUserCachePath(uint32_t size, uint32_t samples)
    {
        char*  env = nullptr;
        size_t len = 0;
        if (_dupenv_s(&env, &len, "LOCALAPPDATA") != 0 || !env || env[0] == '\0')
        {
            free(env);
            return {};
        }
        std::filesystem::path path(env);
        free(env);
        char name[64];
        lutFileName(name, sizeof(name), size, samples);
        return path / "DarkEngine6" / "cache" / name;
    }

    std::filesystem::path brdfLutLegacyCachePath(uint32_t size, uint32_t samples)
    {
        char name[64];
        lutFileName(name, sizeof(name), size, samples);
        for (const std::filesystem::path& root : contentRootCandidates())
        {
            std::error_code ec;
            const std::filesystem::path dir = root / "env";
            if (std::filesystem::is_directory(dir, ec) && !ec)
                return dir / name;
        }
        const std::vector<std::filesystem::path> roots = contentRootCandidates();
        if (!roots.empty())
            return roots.front() / "env" / name;
        return {};
    }

    bool loadBrdfLutCache(const std::filesystem::path& path, float* rg, uint32_t size, uint32_t samples)
    {
        if (path.empty() || !rg)
            return false;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec)
            return false;
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        uint32_t magic = 0, fileSize = 0, fileSamples = 0;
        in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
        in.read(reinterpret_cast<char*>(&fileSize), sizeof(fileSize));
        in.read(reinterpret_cast<char*>(&fileSamples), sizeof(fileSamples));
        if (!in || magic != kBrdfLutMagic || fileSize != size || fileSamples != samples)
            return false;
        const std::streamsize bytes = static_cast<std::streamsize>(size) * size * 2 * static_cast<std::streamsize>(sizeof(float));
        in.read(reinterpret_cast<char*>(rg), bytes);
        return static_cast<bool>(in);
    }

    AtomicWriteResult saveBrdfLutCache(const std::filesystem::path& path, const float* rg, uint32_t size, uint32_t samples,
                                       std::string* errorOut)
    {
        if (path.empty() || !rg)
        {
            if (errorOut)
                *errorOut = "empty path or buffer";
            return AtomicWriteResult::PathInvalid;
        }
        const uint32_t magic = kBrdfLutMagic;
        const std::streamsize bytes = static_cast<std::streamsize>(size) * size * 2 * static_cast<std::streamsize>(sizeof(float));
        std::string blob;
        blob.resize(sizeof(magic) + sizeof(size) + sizeof(samples) + static_cast<size_t>(bytes));
        char* out = blob.data();
        std::memcpy(out, &magic, sizeof(magic));
        out += sizeof(magic);
        std::memcpy(out, &size, sizeof(size));
        out += sizeof(size);
        std::memcpy(out, &samples, sizeof(samples));
        out += sizeof(samples);
        std::memcpy(out, rg, static_cast<size_t>(bytes));
        const AtomicWriteResult result = writeFileAtomic(path, blob, errorOut);
        if (result != AtomicWriteResult::Ok)
            DE_LOG_WARN(LogCategory::Render, "Ibl: could not write BRDF LUT cache '{}'", pathUtf8(path));
        return result;
    }
} // namespace Dark
