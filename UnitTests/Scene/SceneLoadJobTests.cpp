#include <gtest/gtest.h>

#include "Assets/AssetManager.h"
#include "ContentDb/ContentDb.h"
#include "ContentDb/SceneObjectSpawn.h"
#include "Core/JobSystem.h"
#include "Scene/SceneFile.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace Dark;

namespace
{

struct TempTree
{
    std::filesystem::path root;

    explicit TempTree(const char* name)
    {
        root = std::filesystem::temp_directory_path()
            / (std::string(name) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code ec;
        std::filesystem::create_directories(root / "content" / "scenes", ec);
    }

    ~TempTree()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

bool writeScene(const std::filesystem::path& path)
{
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;
    out << "{\"version\":1,\"name\":\"tiny\",\"objects\":[]}";
    return static_cast<bool>(out);
}

std::atomic<bool> gIoGate{false};

JobStatus waitForGate(void*)
{
    while (!gIoGate.load(std::memory_order_acquire))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return JobStatus::Ok;
}

} // namespace

TEST(SceneLoadJob, PollsMountedScene)
{
    TempTree tree("dark-scene-load");
    const std::filesystem::path tiny = tree.root / "content" / "scenes" / "tiny.json";
    const std::filesystem::path outside = tree.root / "outside.json";
    ASSERT_TRUE(writeScene(tiny));
    ASSERT_TRUE(writeScene(outside));

    AssetManager assets;
    ASSERT_TRUE(assets.mountDirectory(tree.root / "content"));

    EXPECT_FALSE(acceptJobPath(assets, outside));
    EXPECT_FALSE(acceptJobPath(assets, "../outside.json"));
    EXPECT_TRUE(acceptJobPath(assets, tiny));
    EXPECT_TRUE(acceptJobPath(assets, "scenes/tiny.json"));

    JobSystem jobs;
    jobs.start();

    SceneLoadRequest rejected;
    rejected.path = outside;
    rejected.generation = 1;
    EXPECT_FALSE(enqueueSceneLoad(jobs, assets, rejected));

    SceneLoadResult missing;
    EXPECT_FALSE(pollSceneLoad(jobs, 1, missing));
    EXPECT_EQ(missing.status, JobStatus::Failed);

    SceneLoadRequest zero;
    zero.path = tiny;
    zero.generation = 0;
    EXPECT_FALSE(enqueueSceneLoad(jobs, assets, zero));

    SceneLoadRequest request;
    request.path = tiny;
    request.generation = 1;
    ASSERT_TRUE(enqueueSceneLoad(jobs, assets, request));

    SceneLoadResult result;
    bool terminal = false;
    for (int i = 0; i < 200 && !terminal; ++i)
    {
        terminal = pollSceneLoad(jobs, 1, result);
        if (!terminal)
        {
            ASSERT_EQ(result.status, JobStatus::NotReady);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    ASSERT_TRUE(terminal);
    EXPECT_EQ(result.status, JobStatus::Ok);
    EXPECT_EQ(result.scene.name, "tiny");
    EXPECT_TRUE(result.scene.objects.empty());

    SceneFileData caller;
    std::string error;
    EXPECT_TRUE(loadSceneFromJson(outside, caller, &error));
    EXPECT_EQ(caller.name, "tiny");

    jobs.shutdown();
}

TEST(SceneLoadJob, DocumentGenerationRejectsAStaleOpen)
{
    EXPECT_FALSE(sceneLoadMayApply(0, 0));
    EXPECT_FALSE(sceneLoadMayApply(0, 1));
    EXPECT_TRUE(sceneLoadMayApply(1, 1));
    EXPECT_FALSE(sceneLoadMayApply(1, 2));
    EXPECT_FALSE(sceneLoadMayApply(2, 1));
}

TEST(SceneLoadJob, CancelDropsAFinishedOrInFlightOpen)
{
    TempTree tree("dark-scene-cancel");
    const std::filesystem::path tiny = tree.root / "content" / "scenes" / "tiny.json";
    ASSERT_TRUE(writeScene(tiny));

    AssetManager assets;
    ASSERT_TRUE(assets.mountDirectory(tree.root / "content"));
    ASSERT_TRUE(acceptJobPath(assets, tiny));

    JobSystem jobs;
    jobs.start();

    SceneLoadRequest request;
    request.path       = tiny;
    request.generation = 7;
    ASSERT_TRUE(enqueueSceneLoad(jobs, assets, request));
    cancelSceneLoad(7);
    cancelSceneLoad(0);

    SceneLoadResult result;
    for (int i = 0; i < 200 && result.status == JobStatus::NotReady; ++i)
    {
        pollSceneLoad(jobs, 7, result);
        if (result.status == JobStatus::NotReady)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(result.status == JobStatus::Cancelled || result.status == JobStatus::Failed);
    EXPECT_NE(result.scene.name, "tiny");

    jobs.shutdown();
}

TEST(SceneLoadJob, NotStartedEnqueueFails)
{
    TempTree tree("dark-scene-stopped");
    const std::filesystem::path tiny = tree.root / "content" / "scenes" / "tiny.json";
    ASSERT_TRUE(writeScene(tiny));

    AssetManager assets;
    ASSERT_TRUE(assets.mountDirectory(tree.root / "content"));
    ASSERT_TRUE(acceptJobPath(assets, tiny));

    JobSystem jobs;
    SceneLoadRequest request;
    request.path = tiny;
    request.generation = 1;
    EXPECT_FALSE(enqueueSceneLoad(jobs, assets, request));

    SceneLoadResult result;
    EXPECT_FALSE(pollSceneLoad(jobs, 1, result));
    EXPECT_EQ(result.status, JobStatus::Failed);
}

TEST(SceneLoadJob, WorkerParsesAgainstTheEnqueueSnapshot)
{
    if (!contentHasArchetype("core:stream"))
    {
        ASSERT_TRUE(loadContentDatabase(nullptr));
    }
    ASSERT_TRUE(contentHasArchetype("core:stream"));

    TempTree tree("dark-scene-snapshot");
    const std::filesystem::path scene = tree.root / "content" / "scenes" / "stream.json";
    {
        SceneFileData data{};
        data.version = 3;
        data.mode    = SceneMode::Scene3D;
        data.name    = "snap";
        SceneObjectData stream;
        stream.archetype = "core:stream";
        stream.position  = Math::Vector3f(9.0f, 8.0f, 7.0f);
        sceneWriteStream(stream, 4.0f, 2.0f, { Math::Vector2f(1.0f, 2.0f), Math::Vector2f(3.0f, 4.0f) });
        data.objects.push_back(stream);
        std::string error;
        ASSERT_TRUE(saveSceneToJson(scene, data, &error)) << error;
    }
    AssetManager assets;
    ASSERT_TRUE(assets.mountDirectory(tree.root / "content"));

    JobSystem jobs;
    jobs.start();
    // FIFO IO queue: with every IO thread parked on the gate, the scene load starts only after the gate opens.
    gIoGate.store(false, std::memory_order_release);
    for (int i = 0; i < 8; ++i)
    {
        JobDesc block{};
        block.name = "Gate";
        block.lane = JobLane::Io;
        block.fn   = &waitForGate;
        ASSERT_TRUE(jobs.enqueue(block));
    }
    SceneLoadRequest request;
    request.path       = scene;
    request.generation = 31;
    ASSERT_TRUE(enqueueSceneLoad(jobs, assets, request));

    // A hot reload between enqueue and parse. The worker must not see the cleared tables.
    resetContentDatabase();
    gIoGate.store(true, std::memory_order_release);

    SceneLoadResult result;
    bool terminal = false;
    for (int i = 0; i < 2000 && !terminal; ++i)
    {
        terminal = pollSceneLoad(jobs, 31, result);
        if (!terminal)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    jobs.shutdown();
    ASSERT_TRUE(loadContentDatabase(nullptr));

    ASSERT_TRUE(terminal);
    ASSERT_EQ(result.status, JobStatus::Ok) << result.error;
    ASSERT_EQ(result.scene.objects.size(), 1u);
    EXPECT_EQ(result.scene.objects[0].archetype, "core:stream");
    // A placeholder keeps position x = 9. The Stream pass, which runs only for a resolved stream archetype, moves it to the first point.
    EXPECT_NEAR(result.scene.objects[0].position.x, 1.0f, 1.0e-4f);
}

TEST(SceneLoadJob, WeatherSnapshotPicksLikeTheLiveTable)
{
    Sky::WeatherPresets table;
    Sky::WeatherState    windy;
    windy.windSpeed = 0.9f;
    Sky::WeatherState partly;
    partly.cloudCoverage = 0.45f;
    table.rows.emplace_back("windy", windy);
    table.rows.emplace_back("partly", partly);
    EXPECT_FLOAT_EQ(table.named("windy").windSpeed, 0.9f);
    EXPECT_FLOAT_EQ(table.named("unknown").cloudCoverage, 0.45f) << "an unknown name uses partly";
    EXPECT_FLOAT_EQ(table.named("").cloudCoverage, 0.45f);
    EXPECT_FLOAT_EQ(table.named(nullptr).cloudCoverage, 0.45f);
    table.rows.pop_back();
    EXPECT_FLOAT_EQ(table.named("unknown").windSpeed, 0.9f) << "no partly row uses the first row";
    EXPECT_FLOAT_EQ(Sky::WeatherPresets{}.named("storm").cloudCoverage, Sky::WeatherState{}.cloudCoverage);

    const Sky::WeatherPresets live = Sky::snapshotWeatherPresets();
    for (const char* name : { "clear", "partly", "overcast", "storm", "unknown", "" })
    {
        const Sky::WeatherState a = live.named(name);
        const Sky::WeatherState b = Sky::weatherPresetNamed(name);
        EXPECT_FLOAT_EQ(a.cloudCoverage, b.cloudCoverage) << name;
        EXPECT_FLOAT_EQ(a.turbidity, b.turbidity) << name;
        EXPECT_FLOAT_EQ(a.windSpeed, b.windSpeed) << name;
        EXPECT_FLOAT_EQ(a.rain, b.rain) << name;
    }
}

TEST(SceneLoadJob, OpensTheCanonicalMountedPath)
{
    TempTree tree("dark-scene-canonical");
    const std::filesystem::path tiny = tree.root / "content" / "scenes" / "tiny.json";
    ASSERT_TRUE(writeScene(tiny));

    const auto decoyRoot = std::filesystem::temp_directory_path() / "de6_scene_decoy_cwd";
    std::error_code ec;
    std::filesystem::remove_all(decoyRoot, ec);
    std::filesystem::create_directories(decoyRoot / "scenes", ec);
    {
        std::ofstream out(decoyRoot / "scenes" / "tiny.json");
        out << "{\"version\":1,\"name\":\"decoy\",\"objects\":[]}";
    }

    AssetManager assets;
    ASSERT_TRUE(assets.mountDirectory(tree.root / "content"));

    JobSystem jobs;
    jobs.start();

    struct CwdRestore
    {
        std::filesystem::path previous = std::filesystem::current_path();
        ~CwdRestore()
        {
            std::error_code e;
            std::filesystem::current_path(previous, e);
        }
    } cwd;
    std::filesystem::current_path(decoyRoot, ec);
    ASSERT_FALSE(ec) << ec.message();

    SceneLoadRequest request;
    request.path       = "scenes/tiny.json";
    request.generation = 3;
    ASSERT_TRUE(enqueueSceneLoad(jobs, assets, request));

    SceneLoadResult result;
    bool terminal = false;
    for (int i = 0; i < 200 && !terminal; ++i)
    {
        terminal = pollSceneLoad(jobs, 3, result);
        if (!terminal)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(terminal);
    EXPECT_EQ(result.status, JobStatus::Ok);
    EXPECT_EQ(result.scene.name, "tiny") << "the mounted file, not the working-directory decoy";

    jobs.shutdown();
    std::filesystem::remove_all(decoyRoot, ec);
}
