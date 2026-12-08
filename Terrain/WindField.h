#pragma once

#include "Terrain/GrassWind.h"
#include "Terrain/WindTypes.h"

namespace Dark::Terrain
{
    struct WindClock
    {
        double time     = 0.0;
        double prevTime = 0.0;

        void tick(float dt)
        {
            prevTime = time;
            time += static_cast<double>(dt);
        }
    };

    GrassWindSample sampleWind(float x, float z, double timeSec, const WindSettings& settings);

    float gustAt(double timeSec, const WindSettings& settings);

    // World-space AABB margin that encloses TreeWindOffset at this kind's clamps.
    float kindSwayMetres(const WindSettings& settings, int kindIndex);

    // Copies the shared field onto grass. Tip length changes only when grassFollowsStrength is set.
    void applyWindToGrass(const WindSettings& wind, GrassParams& params);

    // Built-in default for content/terrain/wind.json "gpuTimeWrapSeconds": the period the foliage
    // wind time sent to the GPU is wrapped into. A missing file or unusable value keeps this.
    constexpr double kDefaultGpuWindTimeWrapSeconds = 3600.0; // one hour

    // Wraps `timeSec` into [0, periodSec). A period that is not finite and positive leaves it as is.
    double wrapWindTime(double timeSec, double periodSec);

    // Reads content/terrain/wind.json from the content roots once. A missing file, a missing key or
    // a value that is not a finite number above 0 logs and keeps kDefaultGpuWindTimeWrapSeconds.
    double gpuWindTimeWrapSeconds();

} // namespace Dark::Terrain
