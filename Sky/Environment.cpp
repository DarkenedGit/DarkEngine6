#include "Sky/Environment.h"
#include "ContentDb/ContentDb.h"
#include "Core/Json.h"
#include "Core/Log.h"
#include "Math/MathDefines.h"
#include "Math/MathHelper.h"
#include "Scene/EntityMaster.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace Dark
{
namespace Sky
{

using namespace Math;

namespace
{

float WrapHours(float h)
{
    h = fmodf(h, 24.0f);
    if (h < 0.0f)
        h += 24.0f;
    return h;
}

float WrapDay(float d)
{
    d = fmodf(d, 365.0f);
    if (d < 1.0f)
        d += 365.0f;
    return d;
}

float HenyeyGreenstein(float cosTheta, float g)
{
    const float g2 = g * g;
    const float denom = 1.0f + g2 - 2.0f * g * cosTheta;
    return (1.0f - g2) / (4.0f * Pi * powf(Max(denom, 1.0e-4f), 1.5f));
}

float RayleighPhase(float cosTheta)
{
    return 0.75f * (1.0f + cosTheta * cosTheta);
}

Vector3f SaturateColor(const Vector3f& c)
{
    return Vector3f(Max(c.x, 0.0f), Max(c.y, 0.0f), Max(c.z, 0.0f));
}

// Ground sun color before coverage and rain. Clouds reuse it at the deck elevation.
Vector3f SunColorAt(float elev, float turb)
{
    const float    dayF       = SmoothStep(-0.10f, 0.18f, elev);
    const float    airMass    = 1.0f / Max(sinf(Max(elev, 0.0f)) + 0.15f, 0.08f);
    const float    extinction = expf(-0.09f * turb * airMass * (1.0f - 0.35f * Max(-elev, 0.0f)));
    const Vector3f noonSun(1.00f, 0.97f, 0.90f);
    const Vector3f duskSun(1.00f, 0.48f, 0.18f);
    const float    warm = SmoothStep(0.35f, -0.02f, elev);
    return SaturateColor((noonSun * (1.0f - warm) + duskSun * warm) * (1.35f * extinction * dayF));
}

struct NamedWeather
{
    std::string  name;
    WeatherState state;
};

std::vector<NamedWeather> readWeatherFile()
{
    std::vector<NamedWeather> loaded;
    const std::filesystem::path path = resolveContentFile("env/weather.json");
    if (path.empty())
        return loaded;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return loaded;
    std::ostringstream text;
    text << in.rdbuf();
    const nlohmann::json root = nlohmann::json::parse(text.str(), nullptr, false);
    if (root.is_discarded() || !root.is_object())
        return loaded;
    const auto presets = root.find("presets");
    if (presets == root.end() || !presets->is_array())
        return loaded;
    for (const nlohmann::json& row : *presets)
    {
        if (!row.is_object())
            continue;
        std::string name;
        jsonStringOr(row, "name", name, std::string(), "Weather");
        if (name.empty())
            continue;
        WeatherState state;
        jsonFloatOr(row, "coverage", state.cloudCoverage, state.cloudCoverage, "Weather");
        jsonFloatOr(row, "turbidity", state.turbidity, state.turbidity, "Weather");
        jsonFloatOr(row, "wind", state.windSpeed, state.windSpeed, "Weather");
        jsonFloatOr(row, "rain", state.rain, state.rain, "Weather");
        loaded.push_back(NamedWeather{ std::move(name), state });
    }
    return loaded;
}

const std::vector<NamedWeather>& weatherRows()
{
    static std::vector<NamedWeather> rows;
    static uint64_t seenHash = 0;
    static bool ready = false;
    static bool triedBeforeDatabase = false;
    static bool logged = false;
    const bool database = contentDatabaseLoaded();
    if (!database)
    {
        if (!triedBeforeDatabase)
        {
            rows = readWeatherFile();
            triedBeforeDatabase = true;
            if (rows.empty() && !logged)
            {
                logged = true;
                DE_LOG_WARN(LogCategory::Render, "Weather: env/weather.json is missing");
            }
        }
        return rows;
    }
    const uint64_t hash = contentSetHash();
    if (!ready || hash != seenHash)
    {
        std::vector<NamedWeather> loaded = readWeatherFile();
        if (!loaded.empty())
            rows.swap(loaded);
        else if (!ready)
            rows.clear();
        if (rows.empty() && !logged)
        {
            logged = true;
            DE_LOG_WARN(LogCategory::Render, "Weather: env/weather.json is missing");
        }
        ready = true;
        seenHash = hash;
    }
    return rows;
}

bool sameWeather(const WeatherState& a, const WeatherState& b)
{
    return std::fabs(a.cloudCoverage - b.cloudCoverage) < 1.0e-3f && std::fabs(a.turbidity - b.turbidity) < 1.0e-3f
        && std::fabs(a.windSpeed - b.windSpeed) < 1.0e-3f && std::fabs(a.windDir.x - b.windDir.x) < 1.0e-3f
        && std::fabs(a.windDir.y - b.windDir.y) < 1.0e-3f && std::fabs(a.rain - b.rain) < 1.0e-3f;
}

template <class Rows, class NameOf, class StateOf>
WeatherState pickWeather(const Rows& rows, const char* name, NameOf nameOf, StateOf stateOf)
{
    const WeatherState* partly = nullptr;
    const WeatherState* first = nullptr;
    for (const auto& row : rows)
    {
        if (!first)
            first = &stateOf(row);
        if (name && nameOf(row) == name)
            return stateOf(row);
        if (nameOf(row) == "partly")
            partly = &stateOf(row);
    }
    if (partly)
        return *partly;
    if (first)
        return *first;
    return WeatherState{};
}

WeatherState weatherFromFile(const char* name)
{
    return pickWeather(weatherRows(), name, [](const NamedWeather& row) -> const std::string& { return row.name; },
                       [](const NamedWeather& row) -> const WeatherState& { return row.state; });
}

} // namespace

WeatherState WeatherState::Clear()
{
    return weatherFromFile("clear");
}

WeatherState WeatherState::PartlyCloudy()
{
    return weatherFromFile("partly");
}

WeatherState WeatherState::Overcast()
{
    return weatherFromFile("overcast");
}

WeatherState WeatherState::Storm()
{
    return weatherFromFile("storm");
}

WeatherState weatherPresetNamed(const char* name)
{
    if (!name || name[0] == '\0')
        return weatherFromFile("partly");
    return weatherFromFile(name);
}

WeatherState WeatherPresets::named(const char* name) const
{
    using Row = std::pair<std::string, WeatherState>;
    return pickWeather(rows, (!name || name[0] == '\0') ? "partly" : name, [](const Row& row) -> const std::string& { return row.first; },
                       [](const Row& row) -> const WeatherState& { return row.second; });
}

WeatherPresets snapshotWeatherPresets()
{
    WeatherPresets out;
    for (const NamedWeather& row : weatherRows())
        out.rows.emplace_back(row.name, row.state);
    return out;
}

const char* weatherPresetName(const WeatherState& weather)
{
    const char* match = nullptr;
    int matches = 0;
    for (const NamedWeather& row : weatherRows())
    {
        if (!sameWeather(row.state, weather))
            continue;
        match = row.name.c_str();
        ++matches;
        if (matches > 1)
            return "custom";
    }
    if (matches == 1 && match)
        return match;
    return "custom";
}

void Environment::sunMoonDirections(
    float timeOfDayHours,
    float dayOfYear,
    float latitudeDeg,
    Vector3f& outSunDir,
    Vector3f& outMoonDir,
    float& outSunElevation)
{
    const float lat  = latitudeDeg * DegToRad;
    const float day  = WrapDay(dayOfYear);
    const float hour = WrapHours(timeOfDayHours);

    // Solar declination (approx). Day 81 ≈ March 22.
    const float decl = 0.4093f * sinf(TwoPi / 365.0f * (day - 81.0f));
    const float ha   = (hour - 12.0f) * 15.0f * DegToRad;

    const float sinAlt = sinf(lat) * sinf(decl) + cosf(lat) * cosf(decl) * cosf(ha);
    const float alt    = asinf(Clamp(sinAlt, -1.0f, 1.0f));
    const float cosAlt = cosf(alt);

    float cosAz = 0.0f;
    if (cosAlt > 1.0e-4f)
        cosAz = (sinf(decl) - sinf(alt) * sinf(lat)) / (cosAlt * cosf(lat) + 1.0e-5f);
    cosAz = Clamp(cosAz, -1.0f, 1.0f);
    float az = acosf(cosAz);
    if (ha > 0.0f)
        az = TwoPi - az;

    // Y-up, +X east, +Z north.
    const float cAlt = cosf(alt);
    outSunDir        = Vector3f(sinf(az) * cAlt, sinf(alt), cosf(az) * cAlt);
    outSunDir.Normalize();
    outSunElevation = alt;

    // Moon: opposite hour angle, shallower path.
    const float moonHour = WrapHours(timeOfDayHours + 12.0f);
    const float haM      = (moonHour - 12.0f) * 15.0f * DegToRad;
    const float moonDecl = -decl * 0.35f;
    const float sinAltM  = sinf(lat) * sinf(moonDecl) + cosf(lat) * cosf(moonDecl) * cosf(haM);
    const float altM     = asinf(Clamp(sinAltM, -1.0f, 1.0f));
    float       cosAzM   = 0.0f;
    const float cosAltM  = cosf(altM);
    if (cosAltM > 1.0e-4f)
        cosAzM = (sinf(moonDecl) - sinf(altM) * sinf(lat)) / (cosAltM * cosf(lat) + 1.0e-5f);
    cosAzM = Clamp(cosAzM, -1.0f, 1.0f);
    float azM = acosf(cosAzM);
    if (haM > 0.0f)
        azM = TwoPi - azM;
    outMoonDir = Vector3f(sinf(azM) * cosf(altM), sinf(altM), cosf(azM) * cosf(altM));
    outMoonDir.Normalize();
}

namespace
{

// log-linear between points; the kept points are sorted and positive.
float sampleSorted(const ExposureCurvePoint* p, int n, float hour)
{
    if (n == 1)
        return p[0].metered;
    const float h = WrapHours(hour);
    int         hi = 0;
    while (hi < n && p[hi].hour <= h)
        ++hi;
    // Before the first point or after the last: interpolate across midnight.
    const ExposureCurvePoint& a  = hi == 0 ? p[n - 1] : p[hi - 1];
    const ExposureCurvePoint& b  = hi == n ? p[0] : p[hi];
    float                     ha = a.hour;
    float                     hb = b.hour;
    if (hi == 0)
        ha -= 24.0f;
    if (hi == n)
        hb += 24.0f;
    const float span = hb - ha;
    const float t    = span > 1.0e-5f ? Clamp((h - ha) / span, 0.0f, 1.0f) : 0.0f;
    return exp2f(Lerp(log2f(a.metered), log2f(b.metered), t));
}

} // namespace

const ExposureCurve& defaultExposureCurve()
{
    // Metered luminance of a view of albedo-0.5 surfaces (two thirds lit, a third in shadow, half facing up,
    // half vertical) under this file's sun/moon, studio IBL by day and sky ambient by night, times exposure().
    // Partly cloudy (0.35), day 172, 47.6 N. Symmetric about noon; sunrise near 4 h, sunset near 20 h.
    static const ExposureCurve curve = []
    {
        static constexpr ExposureCurvePoint kPoints[] = {
            { 0.0f, 0.0016f },  { 3.0f, 0.0015f },  { 3.5f, 0.0028f },  { 4.0f, 0.025f },   { 4.5f, 0.083f },
            { 5.0f, 0.157f },   { 5.5f, 0.185f },   { 6.0f, 0.200f },   { 7.0f, 0.220f },   { 8.0f, 0.234f },
            { 9.0f, 0.241f },   { 10.0f, 0.243f },  { 14.0f, 0.243f },  { 15.0f, 0.241f },  { 16.0f, 0.234f },
            { 17.0f, 0.220f },  { 18.0f, 0.200f },  { 18.5f, 0.185f },  { 19.0f, 0.157f },  { 19.5f, 0.083f },
            { 20.0f, 0.025f },  { 20.5f, 0.0028f }, { 21.0f, 0.0015f }, { 24.0f, 0.0016f },
        };
        ExposureCurve c;
        for (const ExposureCurvePoint& p : kPoints)
            c.points[c.count++] = p;
        return c;
    }();
    return curve;
}

float sampleExposureCurve(const ExposureCurve& curve, float hour)
{
    const ExposureCurve& c = curve.count > 0 ? curve : defaultExposureCurve();
    return sampleSorted(c.points, c.count, hour);
}

int sanitizeExposureCurve(ExposureCurve& curve)
{
    const int n    = curve.count < 0 ? 0 : (curve.count > kMaxExposureCurvePoints ? kMaxExposureCurvePoints : curve.count);
    int       kept = 0;
    for (int i = 0; i < n; ++i)
    {
        const ExposureCurvePoint p = curve.points[i];
        if (std::isfinite(p.hour) && p.hour >= 0.0f && p.hour <= 24.0f && std::isfinite(p.metered) && p.metered > 0.0f)
            curve.points[kept++] = p;
    }
    // Insertion sort: at most 32 points.
    for (int i = 1; i < kept; ++i)
    {
        const ExposureCurvePoint p = curve.points[i];
        int                      j = i - 1;
        while (j >= 0 && curve.points[j].hour > p.hour)
        {
            curve.points[j + 1] = curve.points[j];
            --j;
        }
        curve.points[j + 1] = p;
    }
    curve.count = kept;
    return kept;
}

float Environment::dayFactor() const
{
    return SmoothStep(-0.10f, 0.18f, m_sunElevation);
}

float Environment::sunAngularRadius(float sunElevationRadians)
{
    // High sun ~0.26° half-angle. On the horizon the disc + airlight reads larger.
    const float high = 0.0046f;
    const float low  = 0.0150f;
    const float h    = 1.0f - SmoothStep(0.0f, 0.28f, Max(sunElevationRadians, 0.0f));
    return Lerp(high, low, h * h * (3.0f - 2.0f * h));
}

void Environment::resetFogTune()
{
    fogAuto            = true;
    fogDistanceScale   = 1.0f;
    heightFogScale     = 1.0f;
    volumetricFogScale = 1.0f;
    m_heightFogFalloff     = 0.06f;
    m_volumetricFogHeight  = 14.0f;
    evaluate();
}

void Environment::tick(float dt)
{
    if (timeScale != 0.0f)
    {
        timeOfDay = WrapHours(timeOfDay + timeScale * dt);
        if (timeOfDay < 0.001f && timeScale > 0.0f)
            dayOfYear = WrapDay(dayOfYear + 1.0f);
    }
    m_cloudClockSec += dt;

    sanitizeCloudLayer(cloudLayer);
    const float    windMag  = weather.windDir.Magnitude();
    const Vector2f wdirNorm = windMag > 1.0e-4f ? weather.windDir * (1.0f / windMag) : Vector2f(1.0f, 0.0f);
    const float    baseSpeed = cloudLayer.windSpeedMps;
    m_cloudWindBase          = m_cloudWindBase + wdirNorm * (baseSpeed * dt);
    // 0.6/0.8 is already unit length when wdirNorm is. Do not renormalize.
    const Vector2f detailDir(wdirNorm.y * 0.6f - wdirNorm.x * 0.8f, wdirNorm.x * 0.6f + wdirNorm.y * 0.8f);
    m_cloudWindDetail = m_cloudWindDetail + detailDir * (baseSpeed * 1.5f * dt);

    evaluate();
}

void Environment::resetCloudWind()
{
    m_cloudWindBase   = Vector2f(0.0f, 0.0f);
    m_cloudWindDetail = Vector2f(0.0f, 0.0f);
}

void Environment::evaluate()
{
    sanitizeCloudLayer(cloudLayer);
    sunMoonDirections(timeOfDay, dayOfYear, latitude, m_sunDir, m_moonDir, m_sunElevation);

    const float cover = Clamp(weather.cloudCoverage, 0.0f, 1.0f);
    const float rain  = Clamp(weather.rain, 0.0f, 1.0f);
    const float turb  = Clamp(weather.turbidity + rain * 2.0f, 1.0f, 8.0f);

    const float elev = m_sunElevation;
    const float dayF = SmoothStep(-0.10f, 0.18f, elev);
    // Extinction: long path at the horizon reddens and dims the sun.
    m_sunColor = SunColorAt(elev, turb) * (1.0f - 0.82f * cover) * (1.0f - 0.35f * rain);

    const float moonUp = SmoothStep(-0.05f, 0.12f, m_moonDir.y);
    m_moonColor        = Vector3f(0.18f, 0.22f, 0.34f) * (0.22f * moonUp * (1.0f - 0.6f * cover));

    // Dominant illuminant: sun while up, blend through twilight, moon at night.
    const float sunW = SmoothStep(-0.04f, 0.08f, elev);
    m_lightDir       = m_sunDir * sunW + m_moonDir * (1.0f - sunW);
    m_lightDir.Normalize();
    m_lightColor = m_sunColor * sunW + m_moonColor * (1.0f - sunW);

    m_skyZenith  = evaluateSky(Vector3f(0.0f, 1.0f, 0.0f));
    m_skyHorizon = evaluateSky(Vector3f(1.0f, 0.05f, 0.0f));

    const float ambDay = 0.16f + 0.22f * cover;
    const float ambNgt = 0.03f + 0.02f * cover;
    const float amb    = Lerp(ambNgt, ambDay, dayF);
    m_ambientColor     = (m_skyZenith * 0.55f + m_skyHorizon * 0.45f) * amb;

    if (fogAuto)
    {
        m_fogColor   = m_skyHorizon * (0.75f + 0.25f * cover);
        m_fogDensity = (0.007f + 0.016f * cover + 0.024f * rain) * (1.15f - 0.4f * dayF) * Max(fogDistanceScale, 0.0f);
        // Height fog is a twilight valley layer: off at noon and midnight, peak at dawn/dusk.
        const float twilight   = SmoothStep(0.34f, 0.05f, fabsf(elev));
        m_heightFogDensity     = twilight * (0.032f + 0.018f * cover + 0.014f * rain) * Max(heightFogScale, 0.0f);
        m_volumetricFogDensity = (0.020f + 0.018f * cover + 0.024f * rain) * (0.88f + 0.12f * (1.0f - dayF)) * Max(volumetricFogScale, 0.0f);
    }
    m_exposure = Lerp(0.55f, 1.05f, dayF) * (1.0f - 0.15f * cover);
    m_expectedMetered = sampleExposureCurve(exposureCurve, timeOfDay);

    // Deck sees the sun a little earlier than the ground. No coverage dim on that direct color.
    const float dip   = sqrtf(2.0f * cloudLayer.altitude / kCloudPlanetRadius);
    const float elevC = elev + dip;
    const float wC    = SmoothStep(-0.02f, 0.06f, elevC);
    const Vector3f sunTop = SunColorAt(elevC, turb) * (1.0f - 0.35f * rain);
    m_cloudLightDir       = m_sunDir * wC + m_moonDir * (1.0f - wC);
    m_cloudLightDir.Normalize();
    m_cloudLightColor = sunTop * wC + m_moonColor * (1.0f - wC);
}

Vector3f Environment::evaluateSky(const Vector3f& viewDir) const
{
    Vector3f v = viewDir;
    const float mag = v.Magnitude();
    if (mag > 1.0e-5f)
        v *= (1.0f / mag);
    else
        v = Vector3f(0.0f, 1.0f, 0.0f);

    const float cover = Clamp(weather.cloudCoverage, 0.0f, 1.0f);
    const float rain  = Clamp(weather.rain, 0.0f, 1.0f);
    const float turb  = Clamp(weather.turbidity + rain * 2.0f, 1.0f, 8.0f);
    const float elev  = m_sunElevation;
    const float dayF  = SmoothStep(-0.12f, 0.16f, elev);

    const Vector3f dayZen(0.10f, 0.32f, 0.68f);
    const Vector3f dayHor(0.62f, 0.74f, 0.88f);
    const Vector3f duskZen(0.18f, 0.12f, 0.22f);
    const Vector3f duskHor(0.92f, 0.38f, 0.16f);
    const Vector3f nightZen(0.01f, 0.02f, 0.05f);
    const Vector3f nightHor(0.03f, 0.04f, 0.08f);

    const float dusk = SmoothStep(0.32f, -0.02f, elev);
    Vector3f    zen  = dayZen * (1.0f - dusk) + duskZen * dusk;
    Vector3f    hor  = dayHor * (1.0f - dusk) + duskHor * dusk;
    zen              = zen * dayF + nightZen * (1.0f - dayF);
    hor              = hor * dayF + nightHor * (1.0f - dayF);

    const float vy = v.y;
    if (vy < 0.0f)
    {
        const float t = Clamp(-vy, 0.0f, 1.0f);
        Vector3f    ground = hor * 0.35f;
        return SaturateColor(hor * (1.0f - t) + ground * t);
    }

    const float h = powf(1.0f - Clamp(vy, 0.0f, 1.0f), 0.45f);
    Vector3f    base = zen * (1.0f - h) + hor * h;

    const float cosS = Clamp(v.Dot(m_sunDir), -1.0f, 1.0f);
    const float cosM = Clamp(v.Dot(m_moonDir), -1.0f, 1.0f);
    const float mieS = HenyeyGreenstein(cosS, 0.86f);
    const float mieM = HenyeyGreenstein(cosM, 0.80f);
    const float ray  = RayleighPhase(cosS);

    const float sunVis = SmoothStep(-0.02f, 0.06f, elev) * (1.0f - 0.88f * cover);
    const float horizonAmt = 1.0f - SmoothStep(0.0f, 0.28f, Max(elev, 0.0f));
    base.x += m_sunColor.x * (0.12f * ray + 0.35f * mieS) * sunVis;
    base.y += m_sunColor.y * (0.12f * ray + 0.35f * mieS) * sunVis;
    base.z += m_sunColor.z * (0.12f * ray + 0.35f * mieS) * sunVis;

    const float moonVis = SmoothStep(-0.02f, 0.08f, m_moonDir.y) * (1.0f - dayF) * (1.0f - 0.7f * cover);
    base = base + m_moonColor * (1.2f * mieM * moonVis);

    // Limb-darkened disc. Radius grows near the horizon (keep in sync with Sky.hlsl).
    const float radius = sunAngularRadius(elev);
    const float ang    = acosf(cosS);
    const float r      = ang / Max(radius, 1.0e-5f);
    const float edge   = 1.0f - SmoothStep(0.88f, 1.06f, r);
    const float mu     = sqrtf(Max(1.0f - r * r, 0.0f)); // 1 at center, 0 at limb
    const float limb   = 0.22f + 0.78f * mu;            // linear limb darkening
    const Vector3f discCol = Vector3f(1.00f, 0.72f, 0.32f) * (1.0f - mu)
        + Vector3f(1.00f, 0.97f, 0.90f) * mu;
    base = base + discCol * (2.8f * limb * edge * sunVis);

    // Horizon sunset glow. A one-sided step stays at full orange for the whole night.
    // Rise into the horizon, then gone once the sun is about 17 degrees below it.
    const float duskRise = SmoothStep(0.36f, 0.02f, elev);
    const float duskFall = SmoothStep(-0.30f, -0.04f, elev);
    const float duskAmt  = duskRise * duskFall * (1.0f - 0.72f * cover);
    if (duskAmt > 1.0e-3f)
    {
        const float bandY = 0.045f + 0.02f * horizonAmt;
        const float bandW = 0.055f + 0.04f * horizonAmt;
        const float dy    = (vy - bandY) / bandW;
        const float band  = expf(-dy * dy);

        Vector2f vh(v.x, v.z);
        Vector2f sh(m_sunDir.x, m_sunDir.z);
        const float vhm = vh.Magnitude();
        const float shm = sh.Magnitude();
        float az = 0.5f;
        if (vhm > 1.0e-4f && shm > 1.0e-4f)
        {
            vh *= (1.0f / vhm);
            sh *= (1.0f / shm);
            az = Clamp(vh.x * sh.x + vh.y * sh.y, -1.0f, 1.0f) * 0.5f + 0.5f;
        }
        const float azW = powf(az, 1.35f);
        const Vector3f glow = Vector3f(1.00f, 0.38f, 0.08f) * (1.0f - az)
            + Vector3f(1.00f, 0.62f, 0.22f) * az;
        base = base + glow * (0.62f * band * azW * duskAmt * (0.65f + 0.35f * turb / 8.0f));
    }

    const float lum = 0.2126f * base.x + 0.7152f * base.y + 0.0722f * base.z;
    Vector3f    overcast(lum * 0.92f, lum * 0.95f, lum * 1.00f);
    overcast        = overcast * (0.45f + 0.55f * Clamp(vy, 0.0f, 1.0f));
    const Vector3f stormTint(0.18f, 0.20f, 0.22f);
    overcast        = overcast * (1.0f - 0.45f * rain) + stormTint * (0.45f * rain);

    base = base * (1.0f - cover) + overcast * cover;
    (void)turb;
    return SaturateColor(base);
}

EnvironmentLighting Environment::lighting() const
{
    EnvironmentLighting l;
    l.lightDir      = m_lightDir;
    l.lightColor    = m_lightColor;
    l.ambientColor  = m_ambientColor;
    l.skyZenith     = m_skyZenith;
    l.skyHorizon    = m_skyHorizon;
    l.cloudCoverage = weather.cloudCoverage;
    l.rain          = weather.rain;
    return l;
}

EnvironmentFog Environment::fog() const
{
    EnvironmentFog f;
    f.color             = m_fogColor;
    f.density           = m_fogDensity;
    f.heightDensity     = m_heightFogDensity;
    f.heightFalloff     = m_heightFogFalloff;
    f.volumetricDensity = m_volumetricFogDensity;
    f.volumetricHeight  = m_volumetricFogHeight;
    return f;
}

void Environment::skyEval(SkyEvalParams& out) const
{
    out              = {};
    out.sunDir[0]    = m_sunDir.x;
    out.sunDir[1]    = m_sunDir.y;
    out.sunDir[2]    = m_sunDir.z;
    out.coverage     = weather.cloudCoverage;
    out.sunColor[0]  = m_sunColor.x;
    out.sunColor[1]  = m_sunColor.y;
    out.sunColor[2]  = m_sunColor.z;
    out.turbidity    = weather.turbidity;
    out.moonDir[0]   = m_moonDir.x;
    out.moonDir[1]   = m_moonDir.y;
    out.moonDir[2]   = m_moonDir.z;
    out.rain         = weather.rain;
    out.moonColor[0] = m_moonColor.x;
    out.moonColor[1] = m_moonColor.y;
    out.moonColor[2] = m_moonColor.z;
    out.windSpeed    = weather.windSpeed;
    out.windDir[0]   = weather.windDir.x;
    out.windDir[1]   = weather.windDir.y;
    out.sunElevation = m_sunElevation;
    out.exposure     = 1.0f; // deferred sky pass: tonemap owns exposure
    out.cloudTime    = timeOfDay;
    CloudLayerGpu layer{};
    writeCloudLayer(layer, *this);
    std::memcpy(reinterpret_cast<unsigned char*>(&out) + offsetof(SkyEvalParams, clLightColor), &layer, sizeof(layer));
}

} // namespace Sky
} // namespace Dark
