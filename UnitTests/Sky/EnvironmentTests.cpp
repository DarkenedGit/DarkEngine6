#include <gtest/gtest.h>
#include <cmath>

#include "Math/MathDefines.h"
#include "Math/MathHelper.h"
#include "Sky/Environment.h"
#include "Render/Fog.h"

using namespace Dark::Math;
using namespace Dark::Sky;

TEST(Environment, NoonSunIsHigh)
{
    Vector3f sun, moon;
    float    elev = 0.0f;
    Environment::sunMoonDirections(12.0f, 172.0f, 47.6f, sun, moon, elev);
    EXPECT_GT(elev, 0.9f); // ~65 deg at midsummer 47N
    EXPECT_GT(sun.y, 0.75f);
}

TEST(Environment, MidnightSunIsDown)
{
    Vector3f sun, moon;
    float    elev = 0.0f;
    Environment::sunMoonDirections(0.0f, 172.0f, 47.6f, sun, moon, elev);
    EXPECT_LT(elev, 0.0f);
    EXPECT_LT(sun.y, 0.0f);
}

TEST(Environment, SunsetIsRedderThanNoon)
{
    Environment noon;
    noon.timeOfDay = 12.0f;
    noon.weather   = WeatherState::Clear();
    noon.evaluate();

    Environment dusk;
    dusk.timeOfDay = 19.6f;
    dusk.dayOfYear = 172.0f;
    dusk.weather   = WeatherState::Clear();
    dusk.evaluate();

    const Vector3f zh = noon.skyZenith();
    const Vector3f hh = dusk.skyHorizon();
    // Horizon at dusk should have more red relative to blue than noon zenith.
    const float noonRB = zh.x / Max(zh.z, 1.0e-3f);
    const float duskRB = hh.x / Max(hh.z, 1.0e-3f);
    EXPECT_GT(duskRB, noonRB);
    EXPECT_LT(dusk.lightColor().x + dusk.lightColor().y + dusk.lightColor().z,
              noon.lightColor().x + noon.lightColor().y + noon.lightColor().z);
}

TEST(Environment, OvercastDimsTheSun)
{
    Environment clear;
    clear.timeOfDay = 13.0f;
    clear.weather   = WeatherState::Clear();
    clear.evaluate();

    Environment storm;
    storm.timeOfDay = 13.0f;
    storm.weather   = WeatherState::Storm();
    storm.evaluate();

    const float c = clear.lightColor().x + clear.lightColor().y + clear.lightColor().z;
    const float s = storm.lightColor().x + storm.lightColor().y + storm.lightColor().z;
    EXPECT_GT(c, s);
    EXPECT_GT(storm.fogDensity(), clear.fogDensity());
    EXPECT_GT(storm.ambientColor().x + storm.ambientColor().y, 0.0f);
}

TEST(Environment, EvaluateSkyZenithBluerThanHorizonAtNoon)
{
    Environment env;
    env.timeOfDay = 12.0f;
    env.weather   = WeatherState::Clear();
    env.evaluate();

    const Vector3f zen = env.evaluateSky(Vector3f(0.0f, 1.0f, 0.0f));
    const Vector3f hor = env.evaluateSky(Vector3f(1.0f, 0.05f, 0.0f));
    EXPECT_GT(zen.z / Max(zen.x, 1.0e-3f), hor.z / Max(hor.x, 1.0e-3f));
}

TEST(Environment, HeightFogPeaksAtDawnAndDusk)
{
    Environment noon;
    noon.timeOfDay = 12.0f;
    noon.weather   = WeatherState::Clear();
    noon.evaluate();

    Environment dusk;
    dusk.timeOfDay = 19.6f;
    dusk.dayOfYear = 172.0f;
    dusk.weather   = WeatherState::Clear();
    dusk.evaluate();

    Environment dawn;
    dawn.timeOfDay = 4.4f;
    dawn.dayOfYear = 172.0f;
    dawn.weather   = WeatherState::Clear();
    dawn.evaluate();

    Environment midnight;
    midnight.timeOfDay = 0.0f;
    midnight.weather   = WeatherState::Clear();
    midnight.evaluate();

    EXPECT_GT(dusk.heightFogDensity(), noon.heightFogDensity() * 8.0f);
    EXPECT_GT(dawn.heightFogDensity(), noon.heightFogDensity() * 8.0f);
    EXPECT_LT(noon.heightFogDensity(), 1.0e-3f);
    EXPECT_LT(midnight.heightFogDensity(), dusk.heightFogDensity() * 0.25f);
    EXPECT_NEAR(dusk.heightFogDensity(), Dark::heightFogAmount(dusk.sunElevation()) * (0.032f), 0.015f);
}

TEST(Environment, ValleyFogThickensInStorms)
{
    Environment clear;
    clear.timeOfDay = 13.0f;
    clear.weather   = WeatherState::Clear();
    clear.evaluate();

    Environment storm;
    storm.timeOfDay = 13.0f;
    storm.weather   = WeatherState::Storm();
    storm.evaluate();

    EXPECT_GT(storm.volumetricFogDensity(), clear.volumetricFogDensity());
    EXPECT_GT(clear.volumetricFogDensity(), 0.005f);
}

TEST(Environment, ManualFogSurvivesEvaluate)
{
    Environment env;
    env.timeOfDay = 12.0f;
    env.weather   = WeatherState::Clear();
    env.evaluate();
    env.fogAuto = false;
    env.setFogDensity(0.042f);
    env.setHeightFogDensity(0.031f);
    env.setVolumetricFogDensity(0.027f);
    env.setFogColor(Vector3f(0.2f, 0.3f, 0.4f));
    env.evaluate();
    EXPECT_FLOAT_EQ(env.fogDensity(), 0.042f);
    EXPECT_FLOAT_EQ(env.heightFogDensity(), 0.031f);
    EXPECT_FLOAT_EQ(env.volumetricFogDensity(), 0.027f);
    EXPECT_FLOAT_EQ(env.fogColor().x, 0.2f);
}

TEST(Environment, TickAdvancesClock)
{
    Environment env;
    env.timeOfDay = 10.0f;
    env.timeScale = 2.0f; // 2 hours per second
    env.tick(0.5f);
    EXPECT_NEAR(env.timeOfDay, 11.0f, 1.0e-3f);
}

TEST(Environment, SunRadiusGrowsNearHorizon)
{
    const float high = Environment::sunAngularRadius(1.1f);  // ~63°
    const float low  = Environment::sunAngularRadius(0.02f); // on the horizon
    EXPECT_GT(low, high * 1.8f);
    EXPECT_NEAR(high, 0.0046f, 5.0e-4f);
}

TEST(Environment, LimbDarkeningCenterBrighterThanEdge)
{
    Environment env;
    env.timeOfDay = 12.0f;
    env.weather   = WeatherState::Clear();
    env.evaluate();

    const Vector3f sun = env.sunDir();
    Vector3f       axis = sun.Cross(Vector3f(0.0f, 1.0f, 0.0f));
    if (axis.Magnitude() < 1.0e-4f)
        axis = sun.Cross(Vector3f(1.0f, 0.0f, 0.0f));
    axis.Normalize();

    const float    radius = Environment::sunAngularRadius(env.sunElevation());
    const Vector3f center = env.evaluateSky(sun);
    const Vector3f limb   = env.evaluateSky(sun + axis * (radius * 0.72f));

    const float lumC = 0.2126f * center.x + 0.7152f * center.y + 0.0722f * center.z;
    const float lumL = 0.2126f * limb.x + 0.7152f * limb.y + 0.0722f * limb.z;
    EXPECT_GT(lumC, lumL * 1.05f);
}

TEST(Environment, SunsetGlowBandTowardTheSun)
{
    Environment env;
    env.timeOfDay = 19.6f;
    env.dayOfYear = 172.0f;
    env.weather   = WeatherState::Clear();
    env.evaluate();

    Vector3f sunH(env.sunDir().x, 0.0f, env.sunDir().z);
    sunH.Normalize();
    // Sample the glow off the disc so limb/sun white does not dominate the ratio.
    const Vector3f perp(-sunH.z, 0.0f, sunH.x);
    Vector3f toward = sunH * 0.55f + perp * 0.84f;
    toward.y = 0.05f;
    Vector3f away = sunH * -1.0f;
    away.y = 0.05f;
    Vector3f high = toward;
    high.y = 0.55f;

    const Vector3f band = env.evaluateSky(toward);
    const Vector3f back = env.evaluateSky(away);
    const Vector3f up   = env.evaluateSky(high);

    const float bandRB = band.x / Max(band.z, 1.0e-3f);
    const float upRB   = up.x / Max(up.z, 1.0e-3f);
    EXPECT_GT(bandRB, upRB);
    EXPECT_GT(band.x + band.y, back.x + back.y);
}

float luma(const Vector3f& c)
{
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

TEST(Environment, MidnightSkyIsNotSunset)
{
    Environment night;
    night.timeOfDay = 0.0f;
    night.dayOfYear = 172.0f;
    night.latitude  = 47.6f;
    night.weather   = WeatherState::Clear();
    night.evaluate();

    Environment dusk;
    dusk.timeOfDay = 19.6f;
    dusk.dayOfYear = 172.0f;
    dusk.latitude  = 47.6f;
    dusk.weather   = WeatherState::Clear();
    dusk.evaluate();

    Vector3f nightH(night.sunDir().x, 0.0f, night.sunDir().z);
    nightH.Normalize();
    Vector3f nightBand = nightH;
    nightBand.y = 0.05f;
    nightBand.Normalize();

    Vector3f duskH(dusk.sunDir().x, 0.0f, dusk.sunDir().z);
    duskH.Normalize();
    Vector3f duskBand = duskH;
    duskBand.y = 0.05f;
    duskBand.Normalize();

    const Vector3f nightCol = night.evaluateSky(nightBand);
    const Vector3f duskCol  = dusk.evaluateSky(duskBand);
    const Vector3f zen      = night.evaluateSky(Vector3f(0.0f, 1.0f, 0.0f));
    const float    amb      = night.ambientColor().x + night.ambientColor().y + night.ambientColor().z;

    EXPECT_LT(night.sunElevation(), -0.25f);
    EXPECT_GT(nightCol.z, nightCol.x);
    EXPECT_GT(zen.z, zen.x);
    EXPECT_LT(luma(nightCol), luma(duskCol) * 0.35f);
    EXPECT_LT(amb, 0.02f);
    EXPECT_NEAR(night.dayFactor(), 0.0f, 1.0e-4f);
    EXPECT_GT(dusk.dayFactor(), 0.4f);
}

TEST(Environment, DefaultExposureCurveFollowsTheClock)
{
    const ExposureCurve empty{};
    EXPECT_NEAR(sampleExposureCurve(empty, 12.0f), 0.243f, 1.0e-4f);
    EXPECT_NEAR(sampleExposureCurve(empty, 0.0f), 0.0016f, 1.0e-5f);
    // Noon is brighter than dusk, dusk brighter than night.
    EXPECT_GT(sampleExposureCurve(empty, 12.0f), sampleExposureCurve(empty, 19.5f));
    EXPECT_GT(sampleExposureCurve(empty, 19.5f), sampleExposureCurve(empty, 22.0f));

    // evaluate() samples the curve at timeOfDay.
    Environment env;
    env.timeOfDay = 19.5f;
    env.evaluate();
    EXPECT_NEAR(env.expectedMetered(), 0.083f, 1.0e-4f);
    env.timeOfDay = 12.0f;
    env.evaluate();
    EXPECT_NEAR(env.expectedMetered(), 0.243f, 1.0e-4f);
}

TEST(Environment, ExposureCurveIsLogLinearAndWrapsMidnight)
{
    ExposureCurve c;
    c.count     = 2;
    c.points[0] = { 6.0f, 0.01f };
    c.points[1] = { 18.0f, 0.16f };
    // Halfway in hours is halfway in EV: the geometric mean.
    EXPECT_NEAR(sampleExposureCurve(c, 12.0f), 0.04f, 1.0e-5f);
    // 18 h to 6 h runs through midnight: midnight is halfway back.
    EXPECT_NEAR(sampleExposureCurve(c, 0.0f), 0.04f, 1.0e-5f);
    EXPECT_NEAR(sampleExposureCurve(c, 24.0f), sampleExposureCurve(c, 0.0f), 1.0e-6f);
    EXPECT_NEAR(sampleExposureCurve(c, 18.0f), 0.16f, 1.0e-5f);
}

TEST(Environment, SanitizeExposureCurveSortsAndDropsBadPoints)
{
    ExposureCurve c;
    c.count     = 4;
    c.points[0] = { 18.0f, 0.1f };
    c.points[1] = { 30.0f, 0.1f }; // hour out of range
    c.points[2] = { 6.0f, 0.2f };
    c.points[3] = { 12.0f, 0.0f }; // not positive
    EXPECT_EQ(sanitizeExposureCurve(c), 2);
    EXPECT_FLOAT_EQ(c.points[0].hour, 6.0f);
    EXPECT_FLOAT_EQ(c.points[1].hour, 18.0f);
}

TEST(Environment, SanitizeExposureCurveDropsNonFinite)
{
    ExposureCurve c;
    c.count     = 3;
    c.points[0] = { 6.0f, 0.2f };
    c.points[1] = { 12.0f, INFINITY };
    c.points[2] = { NAN, 0.1f };
    EXPECT_EQ(sanitizeExposureCurve(c), 1);
    EXPECT_FLOAT_EQ(c.points[0].hour, 6.0f);
    EXPECT_FLOAT_EQ(c.points[0].metered, 0.2f);
}
