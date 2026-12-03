#include "Content/ContentDb.h"
#include "Content/ContentId.h"
#include "Core/Paths.h"
#include "Gameplay/Item.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>

using namespace Dark;

namespace
{

    std::filesystem::path tempRoot(const char* name)
    {
        const auto path = std::filesystem::temp_directory_path() / name;
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
        return path;
    }

    void writeFile(const std::filesystem::path& path, const std::string& text)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(static_cast<bool>(out));
        out << text;
    }

    void setEnv(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value);
#else
        if (value == nullptr || value[0] == '\0')
            unsetenv(name);
        else
            setenv(name, value, 1);
#endif
    }

    struct EnvRestore
    {
        std::string name;
        std::string oldValue;
        bool        had = false;

        explicit EnvRestore(const char* varName) : name(varName)
        {
            char*  env = nullptr;
            size_t len = 0;
            if (_dupenv_s(&env, &len, varName) == 0 && env)
            {
                had      = true;
                oldValue = env;
                free(env);
            }
        }
        ~EnvRestore()
        {
            setEnv(name.c_str(), had ? oldValue.c_str() : "");
        }
        EnvRestore(const EnvRestore&)            = delete;
        EnvRestore& operator=(const EnvRestore&) = delete;
    };

} // namespace

TEST(ContentId, HashCollisionRefusesTheSecondName)
{
    std::unordered_map<uint64_t, std::string> taken;
    ContentError err;
    EXPECT_TRUE(claimContentHash(taken, 11, "core:alpha", err));
    EXPECT_TRUE(claimContentHash(taken, 11, "core:alpha", err));
    EXPECT_FALSE(claimContentHash(taken, 11, "core:beta", err));
    EXPECT_NE(err.message.find("collision"), std::string::npos);
}

TEST(ContentDb, OverrideOrderNamespacingBaseAndBadComponent)
{
    const auto first  = tempRoot("darkengine6_content_a");
    const auto second = tempRoot("darkengine6_content_b");
    writeFile(first / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(second / "package.json", R"({ "id": "better", "version": "1.0.0", "engine": ">=6.0", "loadAfter": ["core"] })");
    writeFile(first / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 10 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");
    writeFile(second / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 60 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");
    writeFile(second / "archetypes" / "named.archetype.json", R"({
        "id": "better:howler",
        "base": "core:wolf",
        "components": { "Health": { "max": 80 } },
        "behaviors": []
    })");
    writeFile(second / "archetypes" / "orphan.archetype.json", R"({
        "id": "better:orphan",
        "base": "core:missing",
        "components": {},
        "behaviors": []
    })");
    writeFile(second / "archetypes" / "loop_a.archetype.json", R"({
        "id": "better:loop_a",
        "base": "better:loop_b",
        "components": {},
        "behaviors": []
    })");
    writeFile(second / "archetypes" / "loop_b.archetype.json", R"({
        "id": "better:loop_b",
        "base": "better:loop_a",
        "components": {},
        "behaviors": []
    })");
    writeFile(second / "archetypes" / "bad.archetype.json", R"({
        "id": "better:bad",
        "components": { "NotAComponent": {} },
        "behaviors": []
    })");

    ContentError err;
    ASSERT_TRUE(loadContentPackagesForTest({ first, second }, &err));
    const Archetype* wolf = findArchetype("wolf");
    ASSERT_NE(wolf, nullptr);
    ASSERT_EQ(wolf->components.size(), 1u);
    EXPECT_NE(wolf->components[0].paramsJson.find("60"), std::string::npos);
    EXPECT_EQ(wolf->packageId, "better");

    const Archetype* named = findArchetype("better:howler");
    ASSERT_NE(named, nullptr);
    EXPECT_TRUE(named->baseName.empty());
    ASSERT_FALSE(named->components.empty());
    EXPECT_NE(named->components[0].paramsJson.find("80"), std::string::npos);

    EXPECT_EQ(findArchetype("better:orphan"), nullptr);
    EXPECT_EQ(findArchetype("better:loop_a"), nullptr);
    EXPECT_EQ(findArchetype("better:loop_b"), nullptr);
    EXPECT_EQ(findArchetype("better:bad"), nullptr);
    EXPECT_FALSE(contentIssues().empty());

    resetContentDatabase();
    std::error_code ec;
    std::filesystem::remove_all(first, ec);
    std::filesystem::remove_all(second, ec);
}

TEST(ContentDb, ShippedLegacyTypesAreNotSynthesizedAsAnimals)
{
    ContentError err;
    ASSERT_TRUE(loadContentDatabase(&err)) << err.message;
    const Archetype* wolf = findArchetype("core:wolf");
    ASSERT_NE(wolf, nullptr);
    bool wolfBehavior = false;
    bool animal = false;
    for (const ArchetypeBehavior& behavior : wolf->behaviors)
    {
        if (behavior.name == "ai.wolf")
            wolfBehavior = true;
        if (behavior.name == "ai.animal")
            animal = true;
    }
    EXPECT_TRUE(wolfBehavior);
    EXPECT_FALSE(animal);

    const Archetype* player = findArchetype("player");
    ASSERT_NE(player, nullptr);
    bool controller = false;
    for (const ArchetypeBehavior& behavior : player->behaviors)
    {
        if (behavior.name == "player.controller")
            controller = true;
        if (behavior.name == "ai.animal")
            animal = true;
    }
    EXPECT_TRUE(controller);
    EXPECT_FALSE(animal);

    const Archetype* deer = findArchetype("deer");
    ASSERT_NE(deer, nullptr);
    bool deerAnimal = false;
    for (const ArchetypeBehavior& behavior : deer->behaviors)
    {
        if (behavior.name == "ai.animal")
            deerAnimal = true;
    }
    EXPECT_TRUE(deerAnimal);
    resetContentDatabase();
}

TEST(ItemCatalog, JsonMatchesTheCompiledRows)
{
    reloadItemCatalog();
    const ItemDef* sword = findItemDef("sword");
    const ItemDef* med   = findItemDef("medkit");
    const ItemDef* chest = findItemDef("chest");
    const ItemDef* file  = findItemDef("research");
    ASSERT_NE(sword, nullptr);
    ASSERT_NE(med, nullptr);
    ASSERT_NE(chest, nullptr);
    ASSERT_NE(file, nullptr);
    EXPECT_EQ(sword->type, ItemType::Weapon);
    EXPECT_EQ(sword->maxStack, 1);
    EXPECT_FLOAT_EQ(med->heal, 50.0f);
    EXPECT_EQ(med->type, ItemType::Consumable);
    EXPECT_EQ(med->maxStack, 5);
    EXPECT_FLOAT_EQ(chest->armor, 40.0f);
    EXPECT_EQ(chest->slot, EquipSlot::Chest);
    EXPECT_EQ(file->maxStack, 99);
    EXPECT_EQ(findItemDef("does_not_exist"), nullptr);

    std::vector<LoadoutGrant> grants;
    ASSERT_TRUE(loadStartingLoadout(grants));
    ASSERT_GE(grants.size(), 3u);
    EXPECT_EQ(grants[0].id, "sword");
    EXPECT_EQ(grants[0].count, 1);
    EXPECT_EQ(grants[2].id, "medkit");
    EXPECT_EQ(grants[2].count, 2);
}

TEST(ContentDb, LaterPackageReplacesAndOmitsAliases)
{
    const auto core = tempRoot("darkengine6_alias_core");
    const auto mod  = tempRoot("darkengine6_alias_mod");
    writeFile(core / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(mod / "package.json", R"({ "id": "mod", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(core / "archetypes" / "hunter.archetype.json", R"({
        "id": "core:hunter",
        "components": { "Tag": {} },
        "behaviors": []
    })");
    writeFile(core / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Tag": {} },
        "behaviors": []
    })");
    writeFile(core / "archetypes" / "legacy_aliases.json", R"({
        "aliases": {
            "enemy": "core:hunter",
            "ghost": "core:wolf"
        }
    })");
    writeFile(mod / "archetypes" / "legacy_aliases.json", R"({
        "aliases": {
            "enemy": "core:wolf",
            "ghost": null
        }
    })");

    ContentError err;
    ASSERT_TRUE(loadContentPackagesForTest({ core, mod }, &err)) << err.message;
    const Archetype* enemy = findArchetype("enemy");
    ASSERT_NE(enemy, nullptr);
    EXPECT_EQ(enemy->name, "core:wolf");
    EXPECT_EQ(findArchetype("ghost"), nullptr);
    EXPECT_NE(findArchetype("core:wolf"), nullptr);

    resetContentDatabase();
    std::error_code ec;
    std::filesystem::remove_all(core, ec);
    std::filesystem::remove_all(mod, ec);
}

TEST(ContentDb, PollWatchesTheMotiveTables)
{
    const auto root = tempRoot("darkengine6_content_motive_watch");
    writeFile(root / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(root / "combat" / "statuses.json", R"({ "statuses": [] })");
    writeFile(root / "ai" / "motives.json", R"({ "applyOutputs": false })");
    writeFile(root / "ai" / "personalities.json", R"({ "archetypes": { "guard": {} } })");
    writeFile(root / "ai" / "sound-stimuli.json", R"({ "version": 1, "cues": [] })");
    ASSERT_TRUE(loadContentPackagesForTest({ root }, nullptr));
    EXPECT_FALSE(pollContentChanges()) << "nothing changed yet";

    for (const char* file : { "motives.json", "personalities.json", "sound-stimuli.json" })
    {
        ASSERT_TRUE(loadContentPackagesForTest({ root }, nullptr));
        const auto path = root / "ai" / file;
        std::error_code ec;
        std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(5), ec);
        ASSERT_FALSE(ec) << ec.message();
        EXPECT_TRUE(pollContentChanges()) << "an edit to ai/" << file << " must trigger the content reload";
    }

    resetContentDatabase();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST(ContentDb, ArchetypeSnapshotAnswersLikeTheLiveTables)
{
    const auto root = tempRoot("darkengine6_archetype_snapshot");
    writeFile(root / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(root / "archetypes" / "hunter.archetype.json", R"({ "id": "core:hunter", "components": { "Tag": {} }, "behaviors": [] })");
    writeFile(root / "archetypes" / "stream.archetype.json", R"({ "id": "core:stream", "components": { "Stream": {} }, "behaviors": [] })");
    writeFile(root / "archetypes" / "loop_a.archetype.json", R"({ "id": "core:loop_a", "base": "core:loop_b", "components": {}, "behaviors": [] })");
    writeFile(root / "archetypes" / "loop_b.archetype.json", R"({ "id": "core:loop_b", "base": "core:loop_a", "components": {}, "behaviors": [] })");
    writeFile(root / "archetypes" / "legacy_aliases.json", R"({ "aliases": { "enemy": "core:hunter", "lost": "core:loop_a" } })");

    resetContentDatabase();
    EXPECT_EQ(snapshotArchetypes().size(), 0u) << "nothing resolves before the database loads";

    ContentError err;
    ASSERT_TRUE(loadContentPackagesForTest({ root }, &err)) << err.message;
    const ArchetypeSnapshot snapshot = snapshotArchetypes();
    for (const char* id : { "core:hunter", "hunter", "enemy", "core:stream", "stream", "core:loop_a", "lost", "core:nobody", "" })
        EXPECT_EQ(snapshot.has(id), findArchetype(id) != nullptr) << id;
    EXPECT_TRUE(snapshot.has("enemy"));
    EXPECT_FALSE(snapshot.has("core:loop_a")) << "a disabled archetype does not resolve";
    EXPECT_TRUE(snapshot.hasComponent("stream", "Stream"));
    EXPECT_FALSE(snapshot.hasComponent("core:hunter", "Stream"));
    EXPECT_TRUE(snapshot.hasComponent("enemy", "Tag"));
    EXPECT_FALSE(snapshot.hasComponent("core:nobody", "Tag"));

    resetContentDatabase();
    EXPECT_EQ(findArchetype("core:hunter"), nullptr);
    EXPECT_TRUE(snapshot.has("core:hunter")) << "the copy outlives a reset of the live tables";
    EXPECT_TRUE(snapshot.hasComponent("core:stream", "Stream"));

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST(ContentDb, CoreLoadsFirstSoAModOverrideSticks)
{
    // Discovery lists the mod before core, and the mod does not declare loadAfter. core must
    // still load first, so the later adopt keeps the override (DE6-044).
    const auto core = tempRoot("de6_pkg_core_first");
    const auto mod  = tempRoot("de6_pkg_mod_override");
    writeFile(core / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(mod / "package.json", R"({ "id": "better", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(core / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 10 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");
    writeFile(mod / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 60 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");

    ContentError err;
    ASSERT_TRUE(loadDiscoveredContentPackagesForTest({ mod, core }, &err)) << err.message;
    ASSERT_FALSE(contentPackages().empty());
    EXPECT_EQ(contentPackages().front().id, "core");
    const Archetype* wolf = findArchetype("core:wolf");
    ASSERT_NE(wolf, nullptr);
    EXPECT_EQ(wolf->packageId, "better");
    ASSERT_FALSE(wolf->components.empty());
    EXPECT_NE(wolf->components[0].paramsJson.find("60"), std::string::npos);

    resetContentDatabase();
    std::error_code ec;
    std::filesystem::remove_all(core, ec);
    std::filesystem::remove_all(mod, ec);
}


TEST(ContentDb, DiscoveredFixturePackagesIgnoreHostModsJson)
{
    const auto core = tempRoot("de6_pkg_enable_core");
    const auto mod  = tempRoot("de6_pkg_enable_mod");
    const auto home = tempRoot("de6_pkg_enable_home");
    writeFile(core / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(mod / "package.json", R"({ "id": "better", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(core / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 10 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");
    writeFile(mod / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 60 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");
    writeFile(home / "DarkEngine6" / "mods.json", R"({ "enable": ["unrelated"] })");

    EnvRestore local("LOCALAPPDATA");
    setEnv("LOCALAPPDATA", home.string().c_str());
    setContentModSearch({});

    ContentError err;
    ASSERT_TRUE(loadDiscoveredContentPackagesForTest({ mod, core }, &err)) << err.message;
    const Archetype* wolf = findArchetype("core:wolf");
    ASSERT_NE(wolf, nullptr);
    EXPECT_EQ(wolf->packageId, "better");
    ASSERT_FALSE(wolf->components.empty());
    EXPECT_NE(wolf->components[0].paramsJson.find("60"), std::string::npos);
    bool betterEnabled = false;
    for (const ContentPackage& package : contentPackages())
    {
        if (package.id == "better")
            betterEnabled = package.enabled;
    }
    EXPECT_TRUE(betterEnabled) << "a host mods.json must not disable fixture packages";

    resetContentDatabase();
    std::error_code ec;
    std::filesystem::remove_all(core, ec);
    std::filesystem::remove_all(mod, ec);
    std::filesystem::remove_all(home, ec);
}

TEST(ContentDb, ReadyModsLoadInLexicographicIdOrder)
{
    const auto core  = tempRoot("de6_pkg_order_core");
    const auto zebra = tempRoot("de6_pkg_order_zebra");
    const auto alpha = tempRoot("de6_pkg_order_alpha");
    writeFile(core / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(zebra / "package.json", R"({ "id": "zebra", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(alpha / "package.json", R"({ "id": "alpha", "version": "1.0.0", "engine": ">=6.0" })");

    ASSERT_TRUE(loadDiscoveredContentPackagesForTest({ zebra, core, alpha }, nullptr));
    ASSERT_EQ(contentPackages().size(), 3u);
    EXPECT_EQ(contentPackages()[0].id, "core");
    EXPECT_EQ(contentPackages()[1].id, "alpha");
    EXPECT_EQ(contentPackages()[2].id, "zebra");

    resetContentDatabase();
    std::error_code ec;
    std::filesystem::remove_all(core, ec);
    std::filesystem::remove_all(zebra, ec);
    std::filesystem::remove_all(alpha, ec);
}

TEST(ContentDb, ModCannotClaimCoreIdAndDuplicateKeepsTheFirst)
{
    const auto core  = tempRoot("de6_pkg_real_core");
    const auto fake  = tempRoot("de6_pkg_fake_core");
    const auto first = tempRoot("de6_pkg_dup_first");
    const auto second = tempRoot("de6_pkg_dup_second");
    writeFile(core / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(fake / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(first / "package.json", R"({ "id": "frost", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(second / "package.json", R"({ "id": "frost", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(core / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 10 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");
    writeFile(fake / "archetypes" / "wolf.archetype.json", R"({
        "id": "core:wolf",
        "components": { "Health": { "max": 99 } },
        "behaviors": [ { "name": "ai.wolf" } ]
    })");

    ContentError err;
    ASSERT_TRUE(loadDiscoveredContentPackagesForTest({ core, fake, first, second }, &err)) << err.message;
    const Archetype* wolf = findArchetype("core:wolf");
    ASSERT_NE(wolf, nullptr);
    EXPECT_EQ(wolf->packageId, "core");
    ASSERT_FALSE(wolf->components.empty());
    EXPECT_NE(wolf->components[0].paramsJson.find("10"), std::string::npos);
    EXPECT_EQ(wolf->components[0].paramsJson.find("99"), std::string::npos);

    int cores = 0;
    int frosts = 0;
    std::filesystem::path frostRoot;
    for (const ContentPackage& package : contentPackages())
    {
        if (package.id == "core")
        {
            ++cores;
            EXPECT_EQ(package.root, core);
        }
        if (package.id == "frost")
        {
            ++frosts;
            frostRoot = package.root;
        }
    }
    EXPECT_EQ(cores, 1);
    EXPECT_EQ(frosts, 1);
    EXPECT_EQ(frostRoot, first);
    bool sawCoreClaim = false;
    bool sawDuplicate = false;
    for (const ContentIssue& issue : contentIssues())
    {
        if (issue.message.find("cannot claim the core") != std::string::npos)
            sawCoreClaim = true;
        if (issue.message.find("duplicate package id") != std::string::npos)
            sawDuplicate = true;
    }
    EXPECT_TRUE(sawCoreClaim);
    EXPECT_TRUE(sawDuplicate);

    resetContentDatabase();
    std::error_code ec;
    std::filesystem::remove_all(core, ec);
    std::filesystem::remove_all(fake, ec);
    std::filesystem::remove_all(first, ec);
    std::filesystem::remove_all(second, ec);
}

TEST(ContentDb, DefaultScanIncludesExeModsNotCwdMods)
{
    const std::filesystem::path exeDir = executableDirectory();
    ASSERT_FALSE(exeDir.empty());
    const std::filesystem::path exeMod = exeDir / "mods" / "de6_exe_shipped";
    const std::filesystem::path work   = tempRoot("de6_modscan_cwd");
    const std::filesystem::path cwdMod = work / "mods" / "de6_cwd_only";
    writeFile(exeMod / "package.json", R"({ "id": "de6_exe_shipped", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(cwdMod / "package.json", R"({ "id": "de6_cwd_only", "version": "1.0.0", "engine": ">=6.0" })");

    struct Restore
    {
        std::filesystem::path previous = std::filesystem::current_path();
        std::filesystem::path exeMod;
        std::filesystem::path work;
        ~Restore()
        {
            std::error_code ec;
            setContentModSearch({});
            std::filesystem::current_path(previous, ec);
            std::filesystem::remove_all(exeMod, ec);
            std::filesystem::remove(exeMod.parent_path(), ec);
            std::filesystem::remove_all(work, ec);
        }
    } restore;
    restore.exeMod = exeMod;
    restore.work   = work;

    std::error_code ec;
    std::filesystem::current_path(work, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto hasId = [](const std::vector<ContentPackage>& packages, const char* id) {
        for (const ContentPackage& package : packages)
        {
            if (package.id == id)
                return true;
        }
        return false;
    };

    setContentModSearch({});
    const std::vector<ContentPackage> byDefault = discoverContentPackagesForTest();
    EXPECT_TRUE(hasId(byDefault, "de6_exe_shipped"));
    EXPECT_FALSE(hasId(byDefault, "de6_cwd_only"));

    setContentModSearch({ true, {} });
    const std::vector<ContentPackage> nearby = discoverContentPackagesForTest();
    EXPECT_TRUE(hasId(nearby, "de6_exe_shipped"));
    EXPECT_TRUE(hasId(nearby, "de6_cwd_only"));
}

TEST(ContentDb, DefaultScanIncludesUserDataMods)
{
    const std::filesystem::path home = tempRoot("de6_modscan_home");
    writeFile(home / "DarkEngine6" / "mods" / "de6_user_mod" / "package.json",
              R"({ "id": "de6_user_mod", "version": "1.0.0", "engine": ">=6.0" })");

    EnvRestore local("LOCALAPPDATA");
    setEnv("LOCALAPPDATA", home.string().c_str());
    setContentModSearch({});

    bool found = false;
    for (const ContentPackage& package : discoverContentPackagesForTest())
        found = found || package.id == "de6_user_mod";
    EXPECT_TRUE(found);

    std::error_code ec;
    std::filesystem::remove_all(home, ec);
}
