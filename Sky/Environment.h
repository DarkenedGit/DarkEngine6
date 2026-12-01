#pragma once

#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Render/EnvironmentProvider.h"
#include "Sky/CloudLayer.h"

#include <string>
#include <utility>
#include <vector>

namespace Dark
{
namespace Sky
{

inline constexpr float kDefaultTimeOfDay = 16.2f;

// Cloud / haze / rain knobs. Coverage is the master weather slider.
struct WeatherState
{
    float          cloudCoverage = 0.20f; // 0 = clear, 1 = overcast
    float          turbidity     = 2.2f;  // 1..8, haze / Mie
    float          windSpeed     = 0.04f;
    Math::Vector2f windDir       = Math::Vector2f(1.0f, 0.2f);
    float          rain          = 0.0f;  // 0..1, darkens and raises haze

    static WeatherState Clear();
    static WeatherState PartlyCloudy();
    static WeatherState Overcast();
    static WeatherState Storm();
};

// Expected metered luminance (measured scene luminance x the artistic exposure) through the day.
// Auto exposure corrects only the deviation from it, so the clock still sets how dark the scene is.
struct ExposureCurvePoint
{
    float hour    = 0.0f; // [0, 24]
    float metered = 0.0f; // > 0
};

inline constexpr int kMaxExposureCurvePoints = 32;

// Points sorted by hour. count 0 means the built-in default.
struct ExposureCurve
{
    ExposureCurvePoint points[kMaxExposureCurvePoints]{};
    int                count = 0;
};

// The built-in curve, derived from this file's lighting at the default sky (day 172, 47.6 N, partly cloudy).
const ExposureCurve& defaultExposureCurve();

// Interpolates log2(metered) linearly between points and wraps through midnight (hour 24 meets hour 0).
// An empty curve samples the default.
float sampleExposureCurve(const ExposureCurve& curve, float hour);

// Sorts by hour and drops points outside [0, 24] or with metered <= 0. Returns the kept count.
int sanitizeExposureCurve(ExposureCurve& curve);

// Preset from env/weather.json. An unknown name uses "partly", then the first row.
// Main thread only: the preset table is a cache refreshed when the content set changes.
WeatherState weatherPresetNamed(const char* name);

// A copy of the preset table for an IO worker, taken on the main thread.
struct WeatherPresets
{
    std::vector<std::pair<std::string, WeatherState>> rows;
    // Same lookup as weatherPresetNamed.
    WeatherState named(const char* name) const;
};
WeatherPresets snapshotWeatherPresets();
// The one preset whose numbers match. "custom" when none match or several match.
const char* weatherPresetName(const WeatherState& weather);

// Shared celestial + weather state. Call evaluate() after changing inputs
// (tick() does this). Terrain, water, and the sky pass all read the outputs.
class Environment final : public IEnvironmentProvider
{
public:
    float           timeOfDay  = kDefaultTimeOfDay; // hours, [0, 24)
    float           dayOfYear  = 172.0f; // 1..365
    float           latitude   = 47.6f;  // degrees
    float           timeScale  = 0.0f;   // hours advanced per real second
    WeatherState    weather    = WeatherState::PartlyCloudy();
    CloudLayerDesc  cloudLayer;

    // Fog art direction. When fogAuto is true, evaluate() writes densities from
    // weather/time then multiplies by the scales. When false, setFog* sticks.
    bool  fogAuto             = true;
    float fogDistanceScale    = 1.0f;
    float heightFogScale      = 1.0f;
    float volumetricFogScale  = 1.0f;

    // Expected metered luminance by hour; count 0 uses defaultExposureCurve().
    ExposureCurve exposureCurve{};

    void tick(float dt);
    void evaluate();
    void resetCloudWind();

    // Direction *toward* the body (same convention as existing lightDirWS).
    const Math::Vector3f& sunDir() const { return m_sunDir; }
    const Math::Vector3f& moonDir() const { return m_moonDir; }
    const Math::Vector3f& lightDir() const { return m_lightDir; }

    const Math::Vector3f& sunColor() const { return m_sunColor; }
    const Math::Vector3f& moonColor() const { return m_moonColor; }
    const Math::Vector3f& lightColor() const { return m_lightColor; }
    const Math::Vector3f& ambientColor() const { return m_ambientColor; }
    const Math::Vector3f& fogColor() const { return m_fogColor; }
    const Math::Vector3f& skyZenith() const { return m_skyZenith; }
    const Math::Vector3f& skyHorizon() const { return m_skyHorizon; }

    const Math::Vector3f& cloudLightDir() const { return m_cloudLightDir; }
    const Math::Vector3f& cloudLightColor() const { return m_cloudLightColor; }
    const Math::Vector2f& cloudWindBase() const { return m_cloudWindBase; }
    const Math::Vector2f& cloudWindDetail() const { return m_cloudWindDetail; }

    float sunElevation() const { return m_sunElevation; } // radians, negative = below horizon
    float dayFactor() const;                              // 0 below twilight, 1 in full day
    float cloudClockSec() const { return m_cloudClockSec; }
    float fogDensity() const { return m_fogDensity; }
    float heightFogDensity() const { return m_heightFogDensity; }
    float heightFogFalloff() const { return m_heightFogFalloff; }
    float volumetricFogDensity() const { return m_volumetricFogDensity; }
    float volumetricFogHeight() const { return m_volumetricFogHeight; }
    float exposure() const { return m_exposure; }
    float expectedMetered() const { return m_expectedMetered; } // exposureCurve at timeOfDay

    void setFogColor(const Math::Vector3f& c) { m_fogColor = c; }
    void setFogDensity(float v) { m_fogDensity = v; }
    void setHeightFogDensity(float v) { m_heightFogDensity = v; }
    void setHeightFogFalloff(float v) { m_heightFogFalloff = v; }
    void setVolumetricFogDensity(float v) { m_volumetricFogDensity = v; }
    void setVolumetricFogHeight(float v) { m_volumetricFogHeight = v; }
    void resetFogTune();

    EnvironmentLighting lighting() const override;
    EnvironmentFog      fog() const override;
    void                skyEval(SkyEvalParams& out) const override;

    // Analytic sky / reflection color for a world-space view direction.
    Math::Vector3f evaluateSky(const Math::Vector3f& viewDir) const;

    // Apparent solar half-angle in radians. Grows near the horizon (refraction / airlight).
    static float sunAngularRadius(float sunElevationRadians);

    static void sunMoonDirections(
        float timeOfDayHours,
        float dayOfYear,
        float latitudeDeg,
        Math::Vector3f& outSunDir,
        Math::Vector3f& outMoonDir,
        float& outSunElevation);

private:
    Math::Vector3f m_sunDir{ 0.35f, 0.85f, -0.35f };
    Math::Vector3f m_moonDir{ -0.2f, 0.4f, 0.3f };
    Math::Vector3f m_lightDir{ 0.35f, 0.85f, -0.35f };
    Math::Vector3f m_sunColor{ 1.0f, 0.96f, 0.88f };
    Math::Vector3f m_moonColor{ 0.15f, 0.18f, 0.28f };
    Math::Vector3f m_lightColor{ 1.0f, 0.96f, 0.88f };
    Math::Vector3f m_ambientColor{ 0.18f, 0.20f, 0.24f };
    Math::Vector3f m_fogColor{ 0.55f, 0.62f, 0.72f };
    Math::Vector3f m_skyZenith{ 0.22f, 0.40f, 0.62f };
    Math::Vector3f m_skyHorizon{ 0.62f, 0.72f, 0.82f };
    float          m_sunElevation          = 0.8f;
    float          m_cloudClockSec         = 0.0f;
    float          m_fogDensity            = 0.004f;
    float          m_heightFogDensity      = 0.0f;
    float          m_heightFogFalloff      = 0.06f;
    float          m_volumetricFogDensity  = 0.012f;
    float          m_volumetricFogHeight   = 14.0f;
    float          m_exposure              = 1.0f;
    float          m_expectedMetered       = 0.0f;

    Math::Vector3f m_cloudLightDir{ 0.35f, 0.85f, -0.35f };
    Math::Vector3f m_cloudLightColor{ 1.0f, 0.96f, 0.88f };
    Math::Vector2f m_cloudWindBase{ 0.0f, 0.0f };
    Math::Vector2f m_cloudWindDetail{ 0.0f, 0.0f };
};

} // namespace Sky
} // namespace Dark
