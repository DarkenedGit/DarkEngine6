#include <gtest/gtest.h>

#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsLimits.h"
#include "Physics/PhysicsSurface.h"
#include "Core/Log.h"
#include "TestContentFile.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Dark::Math;
using namespace Dark::Physics;
using Dark::PhysicsComponent;

namespace
{
    constexpr const char* kCatalogJson = R"({
  "version": 1,
  "surfaces": [
    { "id": "default", "friction": 0.6, "restitution": 0.0, "density": 1.0, "rolling": 0.0,
      "tags": ["generic"], "footstep": "audio/foot_dirt.wav" },
    { "id": "wood",    "friction": 0.5, "restitution": 0.05, "density": 0.7, "tags": ["wood"],
      "footstep": "audio/foot_wood.wav" },
    { "id": "metal",   "friction": 0.4, "restitution": 0.2, "density": 3.0, "tags": ["metal"] },
    { "id": "water",   "friction": 0.0, "restitution": 0.0, "density": 0.0, "sensor": true,
      "tags": ["water"] },
    { "id": "hurt",    "friction": 0.6, "restitution": 0.0, "density": 0.0, "sensor": true,
      "tags": ["damage"], "damagePerSecond": 10 }
  ]
})";
} // namespace

namespace
{
    std::vector<std::string>* g_logs = nullptr;

    void captureLog(Dark::LogLevel, Dark::LogCategory, const char* message)
    {
        if (g_logs != nullptr && message != nullptr)
            g_logs->push_back(message);
    }

    class LogCapture
    {
    public:
        explicit LogCapture(std::vector<std::string>& out) :
            m_out(out)
        {
            m_out.clear();
            g_logs = &m_out;
            Dark::Log::setCapture(&captureLog);
        }

        ~LogCapture()
        {
            Dark::Log::setCapture(nullptr);
            g_logs = nullptr;
        }

        LogCapture(const LogCapture&)            = delete;
        LogCapture& operator=(const LogCapture&) = delete;

    private:
        std::vector<std::string>& m_out;
    };

    bool logContains(const std::vector<std::string>& logs, const char* needle)
    {
        for (const std::string& line : logs)
        {
            if (line.find(needle) != std::string::npos)
                return true;
        }
        return false;
    }
} // namespace

TEST(PhysicsSurface, ParseCatalog)
{
    PhysicsSurfaceCatalog cat;
    ASSERT_TRUE(cat.parse(kCatalogJson));
    EXPECT_EQ(cat.count(), 5u);

    const PhysicsSurface* def = cat.find("default");
    ASSERT_NE(def, nullptr);
    EXPECT_EQ(def->internId, 1u);
    EXPECT_NEAR(def->friction, 0.6f, 1.0e-5f);
    EXPECT_NEAR(def->density, 1.0f, 1.0e-5f);
    EXPECT_FALSE(def->sensor);
    ASSERT_EQ(def->tags.size(), 1u);
    EXPECT_EQ(def->tags[0], "generic");
    EXPECT_EQ(def->footstep, "audio/foot_dirt.wav");

    const PhysicsSurface* wood = cat.find("wood");
    ASSERT_NE(wood, nullptr);
    EXPECT_NEAR(wood->friction, 0.5f, 1.0e-5f);
    EXPECT_NEAR(wood->restitution, 0.05f, 1.0e-5f);
    EXPECT_NEAR(wood->density, 0.7f, 1.0e-5f);

    const PhysicsSurface* water = cat.find("water");
    ASSERT_NE(water, nullptr);
    EXPECT_TRUE(water->sensor);
    EXPECT_NEAR(water->density, 0.0f, 1.0e-5f);

    const PhysicsSurface* hurt = cat.find("hurt");
    ASSERT_NE(hurt, nullptr);
    EXPECT_TRUE(hurt->sensor);
    EXPECT_NEAR(hurt->damagePerSecond, 10.0f, 1.0e-5f);

    EXPECT_EQ(cat.idOf("metal"), 3u);
    EXPECT_EQ(cat.idOf("missing"), kNullPhysicsSurfaceId);
    EXPECT_EQ(cat.find("missing"), nullptr);
}

TEST(PhysicsSurface, UserMaterialIdRoundTrip)
{
    PhysicsSurfaceCatalog cat;
    ASSERT_TRUE(cat.parse(kCatalogJson));

    const PhysicsSurface* wood = cat.find("wood");
    ASSERT_NE(wood, nullptr);
    const uint64_t umid = wood->userMaterialId();
    EXPECT_EQ(umid, static_cast<uint64_t>(wood->internId));

    const PhysicsSurface* again = cat.findByUserMaterialId(umid);
    ASSERT_NE(again, nullptr);
    EXPECT_EQ(again->id, "wood");
    EXPECT_EQ(again, wood);
    EXPECT_EQ(cat.find(wood->internId), wood);

    EXPECT_EQ(cat.findByUserMaterialId(0), nullptr);
    EXPECT_EQ(cat.find(kNullPhysicsSurfaceId), nullptr);
}

TEST(PhysicsSurface, BadJsonDoesNotThrow)
{
    PhysicsSurfaceCatalog cat;
    ASSERT_TRUE(cat.parse(kCatalogJson));
    const uint32_t before = cat.count();

    EXPECT_FALSE(cat.parse("{"));
    EXPECT_FALSE(cat.parse("not json"));
    EXPECT_FALSE(cat.parse("null"));
    EXPECT_FALSE(cat.parse("[]"));
    EXPECT_FALSE(cat.parse(""));
    EXPECT_FALSE(cat.parse(R"({ "version": 2, "surfaces": [] })"));
    EXPECT_FALSE(cat.parse(R"({ "version": 1 })"));
    EXPECT_FALSE(cat.parse(R"({ "version": 1, "surfaces": "wood" })"));
    EXPECT_FALSE(cat.parse(R"({ "version": 1, "surfaces": [ { "id": "wood" }, { "id": "wood" } ] })"));

    EXPECT_EQ(cat.count(), before);
    EXPECT_NE(cat.find("wood"), nullptr);
}

TEST(PhysicsSurface, WrongFieldTypesKeepDefaults)
{
    PhysicsSurfaceCatalog cat;
    ASSERT_TRUE(cat.parse(R"({
      "version": 1,
      "surfaces": [
        { "id": "slip", "friction": "ice", "sensor": "yes", "tags": "wood" }
      ]
    })"));

    const PhysicsSurface* s = cat.find("slip");
    ASSERT_NE(s, nullptr);
    EXPECT_NEAR(s->friction, 0.6f, 1.0e-5f);
    EXPECT_FALSE(s->sensor);
    EXPECT_TRUE(s->tags.empty());
    EXPECT_NE(cat.find("default"), nullptr);
}

TEST(PhysicsSurface, OptionalFields)
{
    PhysicsSurfaceCatalog cat;
    ASSERT_TRUE(cat.parse(R"({
      "version": 1,
      "surfaces": [
        { "id": "belt", "climbable": true, "customColor": "#ff8800",
          "tangentVelocity": [1.5, 0, 0] }
      ]
    })"));

    const PhysicsSurface* s = cat.find("belt");
    ASSERT_NE(s, nullptr);
    EXPECT_TRUE(s->climbable);
    EXPECT_EQ(s->customColor, 0x00ff8800u);
    EXPECT_NEAR(s->tangentVelocity.x, 1.5f, 1.0e-5f);
    EXPECT_NEAR(s->tangentVelocity.y, 0.0f, 1.0e-5f);
    EXPECT_NEAR(s->tangentVelocity.z, 0.0f, 1.0e-5f);
}

TEST(PhysicsSurface, LoadFromContent)
{
    PhysicsSurfaceCatalog cat;
    if (!cat.loadFromContent())
    {
        const std::filesystem::path path = Dark::Test::findCheckedInContent("physics/surfaces.json");
        ASSERT_FALSE(path.empty());
        ASSERT_TRUE(cat.loadFile(path));
    }
    EXPECT_GE(cat.count(), 5u);

    const PhysicsSurface& def = cat.getDefault();
    EXPECT_EQ(def.id, "default");
    EXPECT_NEAR(def.friction, 0.6f, 1.0e-5f);

    const PhysicsSurface* wood = cat.find("wood");
    ASSERT_NE(wood, nullptr);
    const PhysicsSurface* roundTrip = cat.findByUserMaterialId(wood->userMaterialId());
    ASSERT_NE(roundTrip, nullptr);
    EXPECT_EQ(roundTrip->id, "wood");

    const PhysicsSurface* water = cat.find("water");
    ASSERT_NE(water, nullptr);
    EXPECT_TRUE(water->sensor);
}

TEST(PhysicsSurface, ApplyCatalogMaterialUsesCatalogUnlessBodyOverrides)
{
    PhysicsSurfaceCatalog catalog;
    ASSERT_TRUE(catalog.parse(kCatalogJson));
    const uint32_t metal = catalog.idOf("metal");
    ASSERT_NE(metal, 0u);

    float density     = PhysicsComponent::kDefaultDensity;
    float friction    = PhysicsComponent::kDefaultFriction;
    float restitution = PhysicsComponent::kDefaultRestitution;
    PhysicsSurfaceCatalog::applyCatalogMaterial(&catalog, metal, density, friction, restitution);
    EXPECT_NEAR(density, 3.0f, 1.0e-5f);
    EXPECT_NEAR(friction, 0.4f, 1.0e-5f);
    EXPECT_NEAR(restitution, 0.2f, 1.0e-5f);

    // Body values that differ from the component defaults win.
    density     = 0.5f;
    friction    = 0.1f;
    restitution = 0.9f;
    PhysicsSurfaceCatalog::applyCatalogMaterial(&catalog, metal, density, friction, restitution);
    EXPECT_NEAR(density, 0.5f, 1.0e-5f);
    EXPECT_NEAR(friction, 0.1f, 1.0e-5f);
    EXPECT_NEAR(restitution, 0.9f, 1.0e-5f);

    // Unknown or null surface leaves the body values alone.
    density = PhysicsComponent::kDefaultDensity;
    PhysicsSurfaceCatalog::applyCatalogMaterial(&catalog, 0, density, friction, restitution);
    EXPECT_NEAR(density, PhysicsComponent::kDefaultDensity, 1.0e-5f);
    PhysicsSurfaceCatalog::applyCatalogMaterial(nullptr, metal, density, friction, restitution);
    EXPECT_NEAR(density, PhysicsComponent::kDefaultDensity, 1.0e-5f);
}

TEST(PhysicsSurface, ClampMaterialAfterCatalog)
{
    PhysicsSurfaceCatalog catalog;
    ASSERT_TRUE(catalog.parse(kCatalogJson));

    // Water/hurt catalog density is 0, below kMinDensity. After clamp, a dynamic
    // solid gets the floor; sensors still store 0 on the shape in fillShapeDef.
    const uint32_t water = catalog.idOf("water");
    const uint32_t hurt  = catalog.idOf("hurt");
    ASSERT_NE(water, 0u);
    ASSERT_NE(hurt, 0u);

    float density     = PhysicsComponent::kDefaultDensity;
    float friction    = PhysicsComponent::kDefaultFriction;
    float restitution = PhysicsComponent::kDefaultRestitution;
    PhysicsSurfaceCatalog::applyCatalogMaterial(&catalog, water, density, friction, restitution);
    EXPECT_NEAR(density, 0.0f, 1.0e-6f);
    PhysicsSurfaceCatalog::clampMaterial(density, friction, restitution);
    EXPECT_NEAR(density, kMinDensity, 1.0e-6f);
    EXPECT_NEAR(friction, 0.0f, 1.0e-6f);
    EXPECT_NEAR(restitution, 0.0f, 1.0e-6f);

    density     = PhysicsComponent::kDefaultDensity;
    friction    = PhysicsComponent::kDefaultFriction;
    restitution = PhysicsComponent::kDefaultRestitution;
    PhysicsSurfaceCatalog::applyCatalogMaterial(&catalog, hurt, density, friction, restitution);
    PhysicsSurfaceCatalog::clampMaterial(density, friction, restitution);
    EXPECT_NEAR(density, kMinDensity, 1.0e-6f);

    // Metal is already in range; clamp must not change it.
    const uint32_t metal = catalog.idOf("metal");
    ASSERT_NE(metal, 0u);
    density     = PhysicsComponent::kDefaultDensity;
    friction    = PhysicsComponent::kDefaultFriction;
    restitution = PhysicsComponent::kDefaultRestitution;
    PhysicsSurfaceCatalog::applyCatalogMaterial(&catalog, metal, density, friction, restitution);
    PhysicsSurfaceCatalog::clampMaterial(density, friction, restitution);
    EXPECT_NEAR(density, 3.0f, 1.0e-5f);
    EXPECT_NEAR(friction, 0.4f, 1.0e-5f);
    EXPECT_NEAR(restitution, 0.2f, 1.0e-5f);

    // Out-of-range body values (no catalog override) are also clamped.
    density     = 0.0f;
    friction    = kMaxFriction + 1.0f;
    restitution = 2.0f;
    PhysicsSurfaceCatalog::clampMaterial(density, friction, restitution);
    EXPECT_NEAR(density, kMinDensity, 1.0e-6f);
    EXPECT_NEAR(friction, kMaxFriction, 1.0e-6f);
    EXPECT_NEAR(restitution, 1.0f, 1.0e-6f);
}

// A catalog file is read through one capped reader: a missing file and a file past 256 KiB fail.
TEST(PhysicsSurface, LoadFileReadsAFileAndRejectsMissingAndOversizeFiles)
{
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "darkengine-surface-cap";
    std::filesystem::remove_all(dir, ec);
    ASSERT_TRUE(std::filesystem::create_directories(dir, ec));

    auto write = [&](const char* name, const std::string& text) {
        const std::filesystem::path path = dir / name;
        std::ofstream               f(path, std::ios::binary);
        f << text;
        EXPECT_TRUE(f.good());
        f.close();
        EXPECT_TRUE(f.good());
        return path;
    };
    PhysicsSurfaceCatalog cat;
    EXPECT_TRUE(cat.loadFile(write("ok.json", kCatalogJson)));
    EXPECT_NE(cat.find("metal"), nullptr);

    PhysicsSurfaceCatalog missing;
    EXPECT_FALSE(missing.loadFile(dir / "missing.json"));

    std::vector<std::string> logs;
    LogCapture               capture(logs);
    PhysicsSurfaceCatalog    big;
    EXPECT_FALSE(big.loadFile(write("big.json", std::string(kCatalogJson) + std::string(256u * 1024u, ' '))));
    EXPECT_TRUE(logContains(logs, "unreadable or too large"));
    std::filesystem::remove_all(dir, ec);
}
