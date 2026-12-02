#pragma once

#include "Core/AtomicFile.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace Dark
{
    // User cache: %LOCALAPPDATA%/DarkEngine6/cache/brdf_lut_<size>_<samples>.bin
    std::filesystem::path brdfLutUserCachePath(uint32_t size, uint32_t samples);
    // Legacy content/env path, still read so a shipped LUT keeps working.
    std::filesystem::path brdfLutLegacyCachePath(uint32_t size, uint32_t samples);

    bool loadBrdfLutCache(const std::filesystem::path& path, float* rg, uint32_t size, uint32_t samples);
    AtomicWriteResult saveBrdfLutCache(const std::filesystem::path& path, const float* rg, uint32_t size, uint32_t samples,
                                       std::string* errorOut = nullptr);

    // A failed write is not retried until size or sample count changes.
    struct BrdfLutSaveState
    {
        bool     failed  = false;
        uint32_t size    = 0;
        uint32_t samples = 0;

        bool shouldAttempt(uint32_t lutSize, uint32_t lutSamples) const
        {
            return !failed || size != lutSize || samples != lutSamples;
        }

        void record(uint32_t lutSize, uint32_t lutSamples, bool ok)
        {
            if (ok)
            {
                failed = false;
                return;
            }
            failed  = true;
            size    = lutSize;
            samples = lutSamples;
        }
    };
} // namespace Dark
