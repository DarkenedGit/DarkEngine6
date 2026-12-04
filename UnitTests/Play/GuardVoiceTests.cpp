#include "AI/AiComponents.h"
#include "AI/Motive.h"
#include "Assets/AssetManager.h"
#include "Audio/AudioSystem.h"
#include "Audio/SoundComponents.h"
#include "Audio/SpeechSynth.h"
#include "Character/HealthComponent.h"
#include "Core/ContentRoots.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Play/CharacterAudio.h"
#include "Play/GuardVoice.h"
#include "Play/Interaction.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace Dark;

TEST(GuardBarks, ParsesLinesAndChats)
{
    GuardBarks barks;
    ASSERT_TRUE(parseGuardBarks(R"({ "volume": 0.8, "lines": { "alert": ["There!", 3, ""], "idle": ["Long night."] },
                                     "chats": [ ["Quiet.", "Too quiet."], ["broken"] ] })",
                                barks));
    EXPECT_FLOAT_EQ(barks.volume, 0.8f);
    ASSERT_EQ(barks.alert.size(), 1u);
    EXPECT_EQ(barks.alert[0].text, "There!");
    ASSERT_EQ(barks.chats.size(), 1u);
    EXPECT_EQ(barks.chats[0].second, "Too quiet.");
}

TEST(GuardBarks, WrongTypeFailsWithoutCrashing)
{
    GuardBarks  barks;
    std::string error;
    EXPECT_FALSE(parseGuardBarks(R"({ "volume": "loud" })", barks, &error));
    EXPECT_NE(error.find("volume"), std::string::npos);
}

// DE6-002: loadGuardBarks reads through the shared capped reader and keeps its messages.
TEST(GuardBarks, LoadFileReportsMissingOversizedAndValidFiles)
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "de6_guard_barks_caps";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    GuardBarks  barks;
    std::string error;
    EXPECT_FALSE(loadGuardBarks(dir / "missing.json", barks, &error));
    EXPECT_NE(error.find("file not found"), std::string::npos) << error;

    {
        std::ofstream out(dir / "big.json", std::ios::binary);
        const std::string pad(256 * 1024 + 1, ' ');
        out.write(pad.data(), static_cast<std::streamsize>(pad.size()));
    }
    error.clear();
    EXPECT_FALSE(loadGuardBarks(dir / "big.json", barks, &error));
    EXPECT_NE(error.find("too large"), std::string::npos) << error;

    {
        std::ofstream out(dir / "ok.json", std::ios::binary);
        out << R"({ "volume": 0.5, "lines": { "idle": ["Long night."] } })";
    }
    error.clear();
    EXPECT_TRUE(loadGuardBarks(dir / "ok.json", barks, &error)) << error;
    ASSERT_EQ(barks.idle.size(), 1u);

    fs::remove_all(dir, ec);
}

TEST(GuardBarks, ShippedFileLoads)
{
    bool loaded = false;
    for (const std::filesystem::path& root : contentRootCandidates())
    {
        GuardBarks barks;
        if (!loadGuardBarks(root / "ai" / "barks.json", barks))
            continue;
        loaded = true;
        EXPECT_FALSE(barks.alert.empty());
        EXPECT_FALSE(barks.chats.empty());
        bool sawDuty = false;
        for (const BarkLine& line : barks.alert)
        {
            if (line.text == "Contact! I need backup!")
                sawDuty = (line.tags & static_cast<uint32_t>(AI::MotiveTag::Duty)) != 0u;
        }
        EXPECT_TRUE(sawDuty);
        const std::vector<BarkLine>* pools[] = {
            &barks.suspicious, &barks.investigate, &barks.alert, &barks.answer, &barks.lost,
            &barks.giveUp, &barks.foundBody, &barks.idle, &barks.missing,
            &barks.help, &barks.shot, &barks.hitHead, &barks.hitChest, &barks.hitArm,
            &barks.hitLeg, &barks.hitWaist, &barks.hitBody,
        };
        for (const std::vector<BarkLine>* pool : pools)
        {
            EXPECT_LE(pool->size(), static_cast<size_t>(AI::kMotiveSpeechCandidates));
            uint32_t mask = 0;
            for (const BarkLine& line : *pool)
                mask |= line.tags;
            for (uint32_t bit = 0; bit <= 24; ++bit)
            {
                const auto tag = static_cast<AI::MotiveTag>(1u << bit);
                const char* name = AI::motiveTagName(tag);
                if (name[0] == '\0')
                    continue;
                EXPECT_TRUE(AI::motiveHasTag(mask, tag)) << name;
            }
        }
        const std::vector<BarkLine>* reactions[] = {
            &barks.help, &barks.shot, &barks.hitHead, &barks.hitChest, &barks.hitArm,
            &barks.hitLeg, &barks.hitWaist, &barks.hitBody,
        };
        for (const std::vector<BarkLine>* pool : reactions)
        {
            int plain = 0;
            int perTag[25]{};
            for (const BarkLine& line : *pool)
            {
                if (line.tags == 0)
                {
                    ++plain;
                    continue;
                }
                for (int bit = 0; bit <= 24; ++bit)
                {
                    if ((line.tags & (1u << bit)) != 0u)
                        ++perTag[bit];
                }
            }
            EXPECT_GE(plain, 2);
            for (int bit = 0; bit <= 24; ++bit)
                EXPECT_GE(perTag[bit], 2) << AI::motiveTagName(static_cast<AI::MotiveTag>(1u << bit));
        }
        break;
    }
    EXPECT_TRUE(loaded);
}

TEST(GuardVoice, SuppressClearsQueuedSpeechWithoutAnotherTick)
{
    World world;
    Entity guard = world.createEntity();
    world.emplace<TransformComponent>(guard);
    world.emplace<HealthComponent>(guard);
    world.emplace<AiAgentComponent>(guard);
    setInteractable(world, guard, InteractKind::Guard, kInteractBodyRange);

    GuardBarks barks;
    barks.alert = { BarkLine{ "There!" } };
    GuardVoice voice;
    voice.start(barks);
    voice.say(guard, "Hold there.");

    Audio::AudioSystem audio;
    AssetManager assets;
    voice.tick(world, audio, assets, {}, 0.1f);
    ASSERT_FALSE(voice.subtitles().empty());

    voice.setSuppressed(guard, true, &audio);
    EXPECT_TRUE(voice.subtitles().empty());
    voice.say(guard, "Still talking.");
    voice.tick(world, audio, assets, {}, 0.1f);
    EXPECT_TRUE(voice.subtitles().empty());
}

TEST(SpeechSynth, SpeaksALineToPcmWhenVoicesExist)
{
    Audio::SpeechSynth synth;
    if (!synth.start())
        GTEST_SKIP() << "no speech on this platform";
    const uint64_t id = synth.request("Who's there?", 0, 0, 0);
    ASSERT_NE(id, 0u);
    Audio::SpeechResult result;
    bool                got = false;
    for (int i = 0; i < 200 && !got; ++i)
    {
        got = synth.poll(result);
        if (!got)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!synth.running())
        GTEST_SKIP() << "no SAPI voice installed";
    ASSERT_TRUE(got);
    EXPECT_EQ(result.id, id);
    EXPECT_TRUE(result.ok);
    EXPECT_GT(result.pcm.samples.size(), 4000u);
    EXPECT_EQ(result.pcm.sampleRate, 22050u);
}

TEST(SpeechSynth, CancelDropsAQueuedJobAndLeavesAStartedOne)
{
    Audio::SpeechSynth synth;
    if (!synth.start())
        GTEST_SKIP() << "no speech on this platform";
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    if (!synth.running())
    {
        const uint64_t queued = synth.request("queued with no voice", 0, 0, 0);
        const uint64_t other  = synth.request("also queued", 0, 0, 0);
        ASSERT_NE(queued, 0u);
        ASSERT_NE(other, 0u);
        EXPECT_TRUE(synth.cancel(queued));
        EXPECT_FALSE(synth.cancel(queued));
        EXPECT_TRUE(synth.cancel(other));
        Audio::SpeechResult result;
        EXPECT_FALSE(synth.poll(result));
        synth.stop();
        return;
    }

    const uint64_t started = synth.request("This line is long enough that Speak is still running when the next request is cancelled.", 0, 0, 0);
    ASSERT_NE(started, 0u);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (synth.cancel(started))
    {
        const uint64_t queued = synth.request("still sitting in the queue", 0, 0, 0);
        ASSERT_NE(queued, 0u);
        EXPECT_TRUE(synth.cancel(queued));
        EXPECT_FALSE(synth.cancel(queued));
        synth.stop();
        return;
    }

    const uint64_t queued = synth.request("still sitting in the queue", 0, 0, 0);
    ASSERT_NE(queued, 0u);
    EXPECT_TRUE(synth.cancel(queued));
    EXPECT_FALSE(synth.cancel(queued));

    bool                sawStarted = false;
    bool                sawQueued  = false;
    Audio::SpeechResult result;
    for (int i = 0; i < 200 && !sawStarted; ++i)
    {
        while (synth.poll(result))
        {
            if (result.id == started)
                sawStarted = true;
            if (result.id == queued)
                sawQueued = true;
        }
        if (!sawStarted)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_TRUE(sawStarted);
    EXPECT_FALSE(sawQueued);
    synth.stop();
}

namespace
{
    Entity makeVoiceGuard(World& world, AI::Alertness alert = AI::Alertness::Calm)
    {
        Entity guard = world.createEntity();
        world.emplace<TransformComponent>(guard);
        world.emplace<HealthComponent>(guard);
        world.emplace<AiAgentComponent>(guard).aware.alertness = alert;
        setInteractable(world, guard, InteractKind::Guard, kInteractBodyRange);
        return guard;
    }

    AI::MotiveComponent& motiveOn(World& world, Entity guard)
    {
        return world.emplace<AI::MotiveComponent>(guard);
    }

    void setAlert(World& world, Entity guard, AI::Alertness alert)
    {
        world.get<AiAgentComponent>(guard)->aware.alertness = alert;
    }

    bool subtitleIs(const GuardVoice& voice, const char* text)
    {
        for (const GuardSubtitle& subtitle : voice.subtitles())
        {
            if (subtitle.text == text)
                return true;
        }
        return false;
    }

    // Subtitles last 2.5s with no clip, and the same tick subtracts dt. Steps stay under that.
    // SAPI can hold the line until waited reaches 4s; those extra steps run only while nothing is showing.
    // Vector3f() leaves xyz unset. Idle and chat cull against the listener, so the origin has to be explicit.
    const Math::Vector3f kAtOrigin{ 0.0f, 0.0f, 0.0f };

    void advance(GuardVoice& voice, World& world, Audio::AudioSystem& audio, AssetManager& assets, float seconds)
    {
        while (seconds > 0.001f)
        {
            const float dt = seconds > 1.0f ? 1.0f : seconds;
            voice.tick(world, audio, assets, kAtOrigin, dt);
            seconds -= dt;
        }
    }

    void settleSpeech(GuardVoice& voice, World& world, Audio::AudioSystem& audio, AssetManager& assets)
    {
        for (int i = 0; i < 4 && voice.subtitles().empty(); ++i)
            voice.tick(world, audio, assets, kAtOrigin, 1.0f);
    }

    // dt 0 polls a finished clip without moving bark timers.
    void flushUntil(GuardVoice& voice, World& world, Audio::AudioSystem& audio, AssetManager& assets, const char* text)
    {
        for (int i = 0; i < 40 && !subtitleIs(voice, text); ++i)
        {
            voice.tick(world, audio, assets, kAtOrigin, 0.0f);
            if (!subtitleIs(voice, text))
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
}

TEST(GuardBarks, ObjectTagsParseAndUnknownNameDoesNotFail)
{
    GuardBarks barks;
    ASSERT_TRUE(parseGuardBarks(R"({ "lines": { "idle": [ {"text":"Ow","tags":["tired","nope"]}, "Plain", {"tags":["tired"]}, 4 ] } })", barks));
    ASSERT_EQ(barks.idle.size(), 2u);
    EXPECT_EQ(barks.idle[0].text, "Ow");
    EXPECT_EQ(barks.idle[0].tags, static_cast<uint32_t>(AI::MotiveTag::Tired));
    EXPECT_EQ(barks.idle[1].text, "Plain");
    EXPECT_EQ(barks.idle[1].tags, 0u);
}

TEST(GuardVoice, ApplyOffIgnoresQuietBark)
{
    World world;
    Entity guard = makeVoiceGuard(world);
    AI::MotiveComponent& motive = motiveOn(world, guard);
    motive.last.apply = false;
    motive.last.quietBark = true;
    GuardBarks barks;
    barks.suspicious = { BarkLine{ "Heard it." } };
    GuardVoice voice;
    voice.start(barks);
    Audio::AudioSystem audio;
    AssetManager assets;
    voice.tick(world, audio, assets, {}, 0.0f);
    setAlert(world, guard, AI::Alertness::Suspicious);
    advance(voice, world, audio, assets, 1.0f);
    settleSpeech(voice, world, audio, assets);
    EXPECT_TRUE(subtitleIs(voice, "Heard it."));
}

TEST(GuardVoice, TagFilterPrefersMatchThenUntaggedThenFullPool)
{
    World world;
    Entity guard = makeVoiceGuard(world);
    AI::MotiveComponent& motive = motiveOn(world, guard);
    motive.last.apply = true;
    motive.last.tags = static_cast<uint32_t>(AI::MotiveTag::Shaken);
    GuardBarks barks;
    barks.suspicious = { BarkLine{ "Plain." }, BarkLine{ "Shaken.", static_cast<uint32_t>(AI::MotiveTag::Shaken) } };
    GuardVoice voice;
    voice.start(barks);
    Audio::AudioSystem audio;
    AssetManager assets;
    voice.tick(world, audio, assets, {}, 0.0f);
    setAlert(world, guard, AI::Alertness::Suspicious);
    advance(voice, world, audio, assets, 1.0f);
    settleSpeech(voice, world, audio, assets);
    EXPECT_TRUE(subtitleIs(voice, "Shaken."));

    World plainWorld;
    Entity plainGuard = makeVoiceGuard(plainWorld);
    AI::MotiveComponent& hungry = motiveOn(plainWorld, plainGuard);
    hungry.last.apply = true;
    hungry.last.tags = static_cast<uint32_t>(AI::MotiveTag::Hungry);
    GuardBarks plainBarks;
    plainBarks.suspicious = { BarkLine{ "Plain." }, BarkLine{ "Shaken.", static_cast<uint32_t>(AI::MotiveTag::Shaken) } };
    GuardVoice plainVoice;
    plainVoice.start(plainBarks);
    plainVoice.tick(plainWorld, audio, assets, {}, 0.0f);
    setAlert(plainWorld, plainGuard, AI::Alertness::Suspicious);
    advance(plainVoice, plainWorld, audio, assets, 1.0f);
    settleSpeech(plainVoice, plainWorld, audio, assets);
    EXPECT_TRUE(subtitleIs(plainVoice, "Plain."));

    World fullWorld;
    Entity fullGuard = makeVoiceGuard(fullWorld);
    AI::MotiveComponent& none = motiveOn(fullWorld, fullGuard);
    none.last.apply = true;
    none.last.tags = static_cast<uint32_t>(AI::MotiveTag::Hungry);
    GuardBarks fullBarks;
    fullBarks.suspicious = { BarkLine{ "On duty.", static_cast<uint32_t>(AI::MotiveTag::Duty) } };
    GuardVoice fullVoice;
    fullVoice.start(fullBarks);
    fullVoice.tick(fullWorld, audio, assets, {}, 0.0f);
    setAlert(fullWorld, fullGuard, AI::Alertness::Suspicious);
    advance(fullVoice, fullWorld, audio, assets, 1.0f);
    settleSpeech(fullVoice, fullWorld, audio, assets);
    EXPECT_TRUE(subtitleIs(fullVoice, "On duty."));
}

TEST(GuardVoice, QuietAndLowExtraversionSuppressTheSoftPoolsOnly)
{
    Audio::AudioSystem audio;
    AssetManager assets;

    auto hushSuspicious = [&](bool quiet, float extraversion, bool expectLine) {
        World world;
        Entity guard = makeVoiceGuard(world);
        AI::MotiveComponent& motive = motiveOn(world, guard);
        motive.last.apply = true;
        motive.last.quietBark = quiet;
        motive.traits.v[static_cast<int>(AI::TraitId::Extraversion)] = extraversion;
        GuardBarks barks;
        barks.suspicious = { BarkLine{ "Heard it." } };
        GuardVoice voice;
        voice.start(barks);
        voice.tick(world, audio, assets, {}, 0.0f);
        setAlert(world, guard, AI::Alertness::Suspicious);
        advance(voice, world, audio, assets, 1.0f);
        settleSpeech(voice, world, audio, assets);
        EXPECT_EQ(subtitleIs(voice, "Heard it."), expectLine);
    };
    hushSuspicious(true, 0.0f, false);
    hushSuspicious(false, -0.40f, false);
    hushSuspicious(false, -0.39f, true);

    World alertWorld;
    Entity alertGuard = makeVoiceGuard(alertWorld);
    AI::MotiveComponent& alertMotive = motiveOn(alertWorld, alertGuard);
    alertMotive.last.apply = true;
    alertMotive.traits.v[static_cast<int>(AI::TraitId::Extraversion)] = -0.40f;
    GuardBarks alertBarks;
    alertBarks.alert = { BarkLine{ "ALERT" } };
    GuardVoice alertVoice;
    alertVoice.start(alertBarks);
    alertVoice.tick(alertWorld, audio, assets, {}, 0.0f);
    setAlert(alertWorld, alertGuard, AI::Alertness::Alert);
    advance(alertVoice, alertWorld, audio, assets, 1.0f);
    settleSpeech(alertVoice, alertWorld, audio, assets);
    EXPECT_TRUE(subtitleIs(alertVoice, "ALERT"));

    World quietAlert;
    Entity quietGuard = makeVoiceGuard(quietAlert);
    Entity answerGuard = makeVoiceGuard(quietAlert);
    AI::MotiveComponent& quietMotive = motiveOn(quietAlert, quietGuard);
    quietMotive.last.apply = true;
    quietMotive.last.quietBark = true;
    motiveOn(quietAlert, answerGuard).last.apply = true;
    GuardBarks answerBarks;
    answerBarks.alert = { BarkLine{ "ALERT" } };
    answerBarks.answer = { BarkLine{ "ANSWER" } };
    GuardVoice answerVoice;
    answerVoice.start(answerBarks);
    answerVoice.tick(quietAlert, audio, assets, {}, 0.1f);
    setAlert(quietAlert, quietGuard, AI::Alertness::Alert);
    answerVoice.tick(quietAlert, audio, assets, {}, 0.1f);
    EXPECT_TRUE(answerVoice.subtitles().empty());
    setAlert(quietAlert, answerGuard, AI::Alertness::Alert);
    // Clock advanced 0.2s on the hush tick. One more second stays inside the 4s alert window, so this is an answer.
    advance(answerVoice, quietAlert, audio, assets, 1.0f);
    settleSpeech(answerVoice, quietAlert, audio, assets);
    EXPECT_TRUE(subtitleIs(answerVoice, "ANSWER"));
    EXPECT_FALSE(subtitleIs(answerVoice, "ALERT"));
}

TEST(GuardVoice, FoundBodyUsesFearScoreAndMissingStillSpeaks)
{
    Audio::AudioSystem audio;
    AssetManager assets;

    auto body = [&](float fear, bool expectLine) {
        World world;
        Entity guard = makeVoiceGuard(world);
        AI::MotiveComponent& motive = motiveOn(world, guard);
        motive.last.apply = true;
        motive.last.fearScore = fear;
        motive.last.quietBark = true;
        GuardBarks barks;
        barks.foundBody = { BarkLine{ "Body." } };
        GuardVoice voice;
        voice.start(barks);
        voice.tick(world, audio, assets, {}, 0.0f);
        setAlert(world, guard, AI::Alertness::Searching);
        advance(voice, world, audio, assets, 1.0f);
        settleSpeech(voice, world, audio, assets);
        EXPECT_EQ(subtitleIs(voice, "Body."), expectLine);
    };
    body(0.89f, true);
    body(0.90f, false);

    World world;
    Entity guard = makeVoiceGuard(world, AI::Alertness::Investigating);
    AI::MotiveComponent& motive = motiveOn(world, guard);
    motive.last.apply = true;
    motive.last.quietBark = true;
    motive.last.fearScore = 1.0f;
    motive.traits.v[static_cast<int>(AI::TraitId::Extraversion)] = -1.0f;
    world.get<AiAgentComponent>(guard)->reportMissing = true;
    GuardBarks barks;
    barks.missing = { BarkLine{ "Where is Mike?" } };
    GuardVoice voice;
    voice.start(barks);
    advance(voice, world, audio, assets, 1.0f);
    settleSpeech(voice, world, audio, assets);
    EXPECT_TRUE(subtitleIs(voice, "Where is Mike?"));
}

TEST(GuardVoice, ChatIsSuppressedNotFiltered)
{
    World world;
    Entity a = makeVoiceGuard(world);
    Entity b = makeVoiceGuard(world);
    AI::MotiveComponent& motiveA = motiveOn(world, a);
    motiveA.last.apply = true;
    motiveA.last.quietBark = true;
    motiveOn(world, b).last.apply = true;
    GuardBarks barks;
    barks.chats.emplace_back("Quiet tonight.", "Too quiet.");
    GuardVoice voice;
    voice.start(std::move(barks));
    Audio::AudioSystem audio;
    AssetManager assets;
    advance(voice, world, audio, assets, 20.0f);
    settleSpeech(voice, world, audio, assets);
    EXPECT_TRUE(voice.subtitles().empty());

    World talk;
    Entity c = makeVoiceGuard(talk);
    Entity d = makeVoiceGuard(talk);
    AI::MotiveComponent& motiveC = motiveOn(talk, c);
    motiveC.last.apply = true;
    motiveC.last.tags = static_cast<uint32_t>(AI::MotiveTag::Hungry);
    motiveOn(talk, d).last.apply = true;
    GuardBarks openBarks;
    openBarks.chats.emplace_back("Quiet tonight.", "Too quiet.");
    GuardVoice open;
    open.start(std::move(openBarks));
    advance(open, talk, audio, assets, 20.0f);
    settleSpeech(open, talk, audio, assets);
    EXPECT_TRUE(subtitleIs(open, "Quiet tonight."));
    EXPECT_TRUE(subtitleIs(open, "Too quiet."));
}

TEST(GuardVoice, IdleGapScalesOnlyWhenApplyIsOn)
{
    Audio::AudioSystem audio;
    AssetManager assets;

    auto run = [&](bool apply, float fatigue, bool speakAtTen) {
        World world;
        Entity guard = makeVoiceGuard(world);
        AI::MotiveComponent& motive = motiveOn(world, guard);
        motive.last.apply = apply;
        motive.needs.fatigue = fatigue;
        GuardBarks barks;
        barks.idleMin = 10.0f;
        barks.idleMax = 10.0f;
        barks.idle = { BarkLine{ "Feet." } };
        GuardVoice voice;
        voice.start(barks);
        voice.tick(world, audio, assets, {}, 0.0f);
        advance(voice, world, audio, assets, 10.0f);
        if (speakAtTen)
            settleSpeech(voice, world, audio, assets);
        EXPECT_EQ(subtitleIs(voice, "Feet."), speakAtTen);
        if (!speakAtTen)
        {
            // Gap was 14s (1.40 fatigue scale). Four more seconds crosses it; settle only clears the SAPI hold.
            advance(voice, world, audio, assets, 4.0f);
            settleSpeech(voice, world, audio, assets);
            EXPECT_TRUE(subtitleIs(voice, "Feet."));
        }
    };
    run(false, 1.0f, true);
    run(true, 1.0f, false);
}

TEST(GuardVoice, BarkPlayDescStimulusStaysEmpty)
{
    Audio::AudioSystem audio;
    if (!audio.create() || !audio.isValid())
        GTEST_SKIP() << "no audio device";

    AssetManager assets;
    const auto probeClip = audio.createTone(assets, 440.0f, 0.05f, 0.05f);
    ASSERT_TRUE(probeClip);
    Audio::PlayDesc probe;
    probe.spatial = true;
    const Audio::VoiceId probeId = audio.play(probeClip, probe);
    if (probeId == 0)
        GTEST_SKIP() << "audio device did not start a voice";
    audio.stop(probeId);

    int reports = 0;
    audio.setStimulusReport([](void* user, const Math::Vector3f&, uint32_t, const Audio::SoundStimulus&, const Math::Vector3f&) { *static_cast<int*>(user) += 1; }, &reports);

    World world;
    Entity guard = makeVoiceGuard(world);
    GuardVoice voice;
    voice.start(GuardBarks{});
    bool synthUp = false;
    for (int i = 0; i < 40 && !synthUp; ++i)
    {
        synthUp = voice.speaking();
        if (!synthUp)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!synthUp)
        GTEST_SKIP() << "no SAPI voice";

    voice.say(guard, "Hold there.");
    bool playing = false;
    for (int i = 0; i < 40 && !playing; ++i)
    {
        // Stay under the 4s SAPI hold so the line is still queued when the clip arrives.
        voice.tick(world, audio, assets, kAtOrigin, 0.05f);
        // VoiceId is generation<<8 | (slot+1). tick does not return the id it played.
        for (uint32_t index = 0; index < Audio::AudioSystem::kMaxVoices && !playing; ++index)
        {
            for (uint32_t gen = 1; gen <= 4 && !playing; ++gen)
                playing = audio.isPlaying((gen << 8) | (index + 1u));
        }
        if (!playing)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(playing);
    EXPECT_EQ(reports, 0);
    audio.stopAll();
    voice.stop();
}

TEST(GuardVoice, CuePitchDoesNotChangeStimulusRow)
{
    const Audio::SoundStimulus before = stimulusForCue(CueOwner::Player, "pain");
    Audio::AudioSystem audio;
    AssetManager assets;
    World world;
    const auto clip = audio.createTone(assets, 440.0f, 0.05f, 0.2f);
    ASSERT_TRUE(clip);
    Entity e = world.createEntity();
    world.emplace<TransformComponent>(e);
    Audio::SoundStimulus stim;
    stim.radius = 12.0f;
    stim.loudness = 5.0f;
    stim.kind = Audio::StimulusKind::Impact;
    stim.positional = true;
    SoundBankComponent bank;
    addSoundCue(bank, "pain", clip->id, 1.0f, true, stim);
    world.emplace<SoundBankComponent>(e, std::move(bank));
    EXPECT_TRUE(playSoundCue(world, audio, assets, e, "pain", false, 1.12f));
    const Audio::SoundStimulus after = stimulusForCue(CueOwner::Player, "pain");
    EXPECT_FLOAT_EQ(before.loudness, after.loudness);
    EXPECT_FLOAT_EQ(before.radius, after.radius);
    const SoundCueDesc* cue = findSoundCue(*world.get<SoundBankComponent>(e), "pain");
    ASSERT_NE(cue, nullptr);
    EXPECT_FLOAT_EQ(cue->stimulus.loudness, 5.0f);
    EXPECT_FLOAT_EQ(cue->stimulus.radius, 12.0f);

    EXPECT_EQ(AI::offsetSapi(8, 5), 10);
    EXPECT_EQ(AI::offsetSapi(-8, -5), -10);
    EXPECT_EQ(AI::offsetSapi(1, 2), 3);
    EXPECT_FLOAT_EQ(AI::appliedCuePitch(nullptr), 1.0f);
    AI::MotiveComponent motive;
    motive.last.cuePitchMul = 1.12f;
    motive.last.apply = false;
    EXPECT_FLOAT_EQ(AI::appliedCuePitch(&motive), 1.0f);
    motive.last.apply = true;
    EXPECT_FLOAT_EQ(AI::appliedCuePitch(&motive), 1.12f);
}

TEST(GuardBark, HitOutranksAHeardShot)
{
    AiAgentComponent ai;
    requestGuardBark(ai, GuardBark::Shot);
    EXPECT_EQ(ai.pendingBark, GuardBark::Shot);
    EXPECT_FALSE(ai.barkArmed);
    requestGuardBark(ai, GuardBark::HitHead);
    EXPECT_EQ(ai.pendingBark, GuardBark::HitHead);
    EXPECT_TRUE(ai.barkArmed);
    requestGuardBark(ai, GuardBark::Shot);
    EXPECT_EQ(ai.pendingBark, GuardBark::HitHead);
    requestGuardBark(ai, GuardBark::HitArm);
    EXPECT_EQ(ai.pendingBark, GuardBark::HitArm);
    EXPECT_EQ(guardBarkForPart(Combat::HitPart::LeftArm), GuardBark::HitArm);
    EXPECT_EQ(guardBarkForPart(Combat::HitPart::RightLeg), GuardBark::HitLeg);
    EXPECT_EQ(guardBarkForPart(Combat::HitPart::Waist), GuardBark::HitWaist);
    EXPECT_EQ(guardBarkForPart(Combat::HitPart::None), GuardBark::HitBody);
}

TEST(GuardVoice, HitBarksFollowTheWound)
{
    Audio::AudioSystem audio;
    AssetManager assets;
    World world;
    Entity guard = makeVoiceGuard(world);
    motiveOn(world, guard).last.apply = true;
    GuardBarks barks;
    barks.hitChest = { BarkLine{ "Ah!" }, BarkLine{ "Still up." } };
    barks.hitHead = { BarkLine{ "My head." } };
    barks.shot = { BarkLine{ "Incoming." } };
    GuardVoice voice;
    voice.start(barks);
    voice.tick(world, audio, assets, kAtOrigin, 0.0f);

    AiAgentComponent* agent = world.get<AiAgentComponent>(guard);
    requestGuardBark(*agent, GuardBark::Shot);
    voice.tick(world, audio, assets, kAtOrigin, 0.2f);
    EXPECT_TRUE(voice.subtitles().empty());
    requestGuardBark(*agent, GuardBark::HitHead);
    voice.tick(world, audio, assets, kAtOrigin, 0.2f);
    flushUntil(voice, world, audio, assets, "My head.");
    EXPECT_TRUE(subtitleIs(voice, "My head."));
    EXPECT_FALSE(subtitleIs(voice, "Incoming."));

    requestGuardBark(*agent, GuardBark::HitChest);
    voice.tick(world, audio, assets, kAtOrigin, 0.2f);
    EXPECT_FALSE(subtitleIs(voice, "Ah!"));
    EXPECT_FALSE(subtitleIs(voice, "Still up."));
    advance(voice, world, audio, assets, 1.3f);
    flushUntil(voice, world, audio, assets, "Ah!");
    const bool firstAh = subtitleIs(voice, "Ah!");
    const bool firstUp = subtitleIs(voice, "Still up.");
    ASSERT_NE(firstAh, firstUp);
    requestGuardBark(*agent, GuardBark::HitChest);
    voice.tick(world, audio, assets, kAtOrigin, 0.2f);
    EXPECT_FALSE(subtitleIs(voice, firstAh ? "Still up." : "Ah!"));
    advance(voice, world, audio, assets, 1.5f);
    flushUntil(voice, world, audio, assets, firstAh ? "Still up." : "Ah!");
    EXPECT_TRUE(subtitleIs(voice, firstAh ? "Still up." : "Ah!"));
}

TEST(GuardVoice, DeathStopsSpeech)
{
    Audio::AudioSystem audio;
    AssetManager assets;
    World world;
    Entity guard = makeVoiceGuard(world);
    motiveOn(world, guard).last.apply = true;
    GuardBarks barks;
    barks.hitHead = { BarkLine{ "My head." } };
    barks.hitChest = { BarkLine{ "Chest." } };
    barks.help = { BarkLine{ "Backup." } };
    GuardVoice voice;
    voice.start(barks);
    voice.tick(world, audio, assets, kAtOrigin, 0.0f);

    AiAgentComponent* agent = world.get<AiAgentComponent>(guard);
    requestGuardBark(*agent, GuardBark::HitHead);
    voice.tick(world, audio, assets, kAtOrigin, 0.2f);
    flushUntil(voice, world, audio, assets, "My head.");
    EXPECT_TRUE(subtitleIs(voice, "My head."));

    // The chest line is waiting behind the one already playing.
    requestGuardBark(*agent, GuardBark::HitChest);
    world.get<HealthComponent>(guard)->health.applyDamage(1000.0f);
    voice.tick(world, audio, assets, kAtOrigin, 0.2f);
    EXPECT_TRUE(voice.subtitles().empty());
    EXPECT_EQ(agent->pendingBark, GuardBark::None);

    requestGuardBark(*agent, GuardBark::HitHead);
    advance(voice, world, audio, assets, 2.0f);
    EXPECT_FALSE(subtitleIs(voice, "My head."));
    EXPECT_FALSE(subtitleIs(voice, "Chest."));
    EXPECT_FALSE(subtitleIs(voice, "Backup."));
}

TEST(GuardVoice, DeathPlaysTheDeathCueOnce)
{
    Audio::AudioSystem audio;
    AssetManager assets;
    World world;
    Entity guard = makeVoiceGuard(world);
    const auto clip = audio.createTone(assets, 180.0f, 0.2f, 0.5f);
    ASSERT_TRUE(clip);
    Audio::SoundStimulus stim;
    stim.kind        = Audio::StimulusKind::Voice;
    stim.positional  = true;
    stim.radius      = 36.0f;
    stim.loudness    = 5.0f;
    SoundBankComponent bank;
    addSoundCue(bank, "death", clip->id, 1.0f, true, stim);
    addSoundCue(bank, "pain", clip->id, 1.0f, true, stim);
    world.emplace<SoundBankComponent>(guard, std::move(bank));

    int voices = 0;
    audio.setStimulusReport(
        [](void* user, const Math::Vector3f&, uint32_t, const Audio::SoundStimulus& stimulus, const Math::Vector3f&) {
            if (stimulus.kind == Audio::StimulusKind::Voice)
                *static_cast<int*>(user) += 1;
        },
        &voices);

    GuardVoice voice;
    voice.start(GuardBarks{});
    voice.say(guard, "Still talking.");
    voice.tick(world, audio, assets, kAtOrigin, 0.1f);
    EXPECT_EQ(voices, 0);

    world.get<HealthComponent>(guard)->health.applyDamage(1000.0f);
    voice.tick(world, audio, assets, kAtOrigin, 0.1f);
    EXPECT_EQ(voices, 1);
    EXPECT_TRUE(voice.subtitles().empty());
    voice.tick(world, audio, assets, kAtOrigin, 0.1f);
    EXPECT_EQ(voices, 1);
}

TEST(GuardVoice, HelpRepeatsWhileHeSeesYou)
{
    Audio::AudioSystem audio;
    AssetManager assets;
    World world;
    Entity guard = makeVoiceGuard(world);
    AI::MotiveComponent& motive = motiveOn(world, guard);
    motive.last.apply = true;
    GuardBarks barks;
    barks.alert = { BarkLine{ "There!" } };
    barks.help = { BarkLine{ "Backup." }, BarkLine{ "Again." } };
    GuardVoice voice;
    voice.start(barks);
    voice.tick(world, audio, assets, kAtOrigin, 0.0f);

    motive.sawPlayer = true;
    setAlert(world, guard, AI::Alertness::Alert);
    voice.tick(world, audio, assets, kAtOrigin, 1.0f);
    flushUntil(voice, world, audio, assets, "There!");
    EXPECT_TRUE(subtitleIs(voice, "There!"));
    EXPECT_FALSE(subtitleIs(voice, "Backup."));
    EXPECT_FALSE(subtitleIs(voice, "Again."));

    advance(voice, world, audio, assets, 1.3f);
    flushUntil(voice, world, audio, assets, "Backup.");
    const bool firstBackup = subtitleIs(voice, "Backup.");
    const bool firstAgain = subtitleIs(voice, "Again.");
    ASSERT_NE(firstBackup, firstAgain);

    advance(voice, world, audio, assets, 7.0f);
    flushUntil(voice, world, audio, assets, firstBackup ? "Again." : "Backup.");
    EXPECT_TRUE(subtitleIs(voice, firstBackup ? "Again." : "Backup."));
}

TEST(GuardVoice, QuietBarkSkipsTheHelpCall)
{
    Audio::AudioSystem audio;
    AssetManager assets;
    World world;
    Entity guard = makeVoiceGuard(world, AI::Alertness::Alert);
    AI::MotiveComponent& motive = motiveOn(world, guard);
    motive.last.apply = true;
    motive.last.quietBark = true;
    motive.sawPlayer = true;
    GuardBarks barks;
    barks.help = { BarkLine{ "Backup." } };
    GuardVoice voice;
    voice.start(barks);
    voice.tick(world, audio, assets, kAtOrigin, 0.0f);
    advance(voice, world, audio, assets, 3.0f);
    flushUntil(voice, world, audio, assets, "Backup.");
    EXPECT_FALSE(subtitleIs(voice, "Backup."));
}

TEST(GuardVoice, ShakenHitUsesTheShakenLine)
{
    Audio::AudioSystem audio;
    AssetManager assets;
    World world;
    Entity guard = makeVoiceGuard(world);
    AI::MotiveComponent& motive = motiveOn(world, guard);
    motive.last.apply = true;
    motive.last.tags = static_cast<uint32_t>(AI::MotiveTag::Shaken);
    GuardBarks barks;
    barks.hitHead = { BarkLine{ "Plain." }, BarkLine{ "Shaken.", static_cast<uint32_t>(AI::MotiveTag::Shaken) } };
    GuardVoice voice;
    voice.start(barks);
    voice.tick(world, audio, assets, kAtOrigin, 0.0f);
    requestGuardBark(*world.get<AiAgentComponent>(guard), GuardBark::HitHead);
    voice.tick(world, audio, assets, kAtOrigin, 0.2f);
    flushUntil(voice, world, audio, assets, "Shaken.");
    EXPECT_TRUE(subtitleIs(voice, "Shaken."));
    EXPECT_FALSE(subtitleIs(voice, "Plain."));
}
