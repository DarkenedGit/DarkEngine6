#pragma once

#include "AI/Awareness.h"
#include "Assets/AssetHandle.h"
#include "Audio/AudioSystem.h"
#include "Audio/SpeechSynth.h"
#include "ECS/Entity.h"
#include "Math/Vector3f.h"

#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Dark
{

    class AssetManager;
    class World;

    // Optional motive bits. A plain string in barks.json stays tags 0.
    struct BarkLine
    {
        std::string text;
        uint32_t    tags = 0;
    };

    // content/ai/barks.json. Each list is the pool one line is drawn from.
    // chats stay string pairs. They are suppressed, not tag-filtered.
    struct GuardBarks
    {
        bool                                             enabled     = true;
        float                                            volume      = 1.0f;
        float                                            maxDistance = 40.0f;
        float                                            hearRange   = 30.0f;
        float                                            idleMin     = 25.0f;
        float                                            idleMax     = 55.0f;
        float                                            chatRange   = 8.0f;
        float                                            chatEvery   = 40.0f;
        std::vector<BarkLine>                            suspicious;
        std::vector<BarkLine>                            investigate;
        std::vector<BarkLine>                            alert;
        std::vector<BarkLine>                            answer;
        std::vector<BarkLine>                            lost;
        std::vector<BarkLine>                            giveUp;
        std::vector<BarkLine>                            foundBody;
        std::vector<BarkLine>                            idle;
        std::vector<BarkLine>                            missing;
        std::vector<std::pair<std::string, std::string>> chats;
    };

    bool parseGuardBarks(std::string_view jsonText, GuardBarks& out, std::string* error = nullptr);
    bool loadGuardBarks(const std::filesystem::path& path, GuardBarks& out, std::string* error = nullptr);

    struct GuardSubtitle
    {
        Entity      speaker{};
        std::string text;
        float       timeLeft = 0.0f;
    };

    // Shared with tick. Stimulus stays empty: hearRange culls the listener, a bark is not addNoise.
    inline Audio::PlayDesc makeGuardBarkPlayDesc(float volume, float volumeMul, float maxDistance, const Math::Vector3f& mouth, uint32_t sourceId)
    {
        Audio::PlayDesc desc;
        desc.spatial     = true;
        desc.position    = mouth;
        desc.volume      = volume * volumeMul;
        desc.minDistance = 3.0f;
        desc.maxDistance = maxDistance;
        desc.sourceId    = sourceId;
        desc.doppler     = false;
        return desc;
    }

    class GuardVoice
    {
    public:
        void start(GuardBarks barks);
        void stop();
        void reset();
        void tick(World& world, Audio::AudioSystem& audio, AssetManager& assets, const Math::Vector3f& listener, float dt);
        void say(Entity guard, const std::string& text, float delay = 0.0f, Entity after = {});
        // Stops this speaker immediately. Clearing the flag does not replay a cut line.
        void setSuppressed(Entity speaker, bool suppressed, Audio::AudioSystem* audio);

        const std::vector<GuardSubtitle>& subtitles() const { return m_subtitles; }
        bool                              speaking() const { return m_synth.running(); }

    private:
        struct Guard
        {
            AI::Alertness  last      = AI::Alertness::Calm;
            float          cooldown  = 0.0f;
            float          idleIn    = 0.0f;
            int            voice     = 0;
            int            hashPitch = 0;
            int            hashRate  = 0;
            int            pitch     = 0;
            int            rate      = 0;
            Audio::VoiceId playing   = 0;
        };
        // Neutral while apply is false, so speech matches the pre-motive path.
        struct SpeechGate
        {
            bool     apply      = false;
            bool     quiet      = false;
            bool     lowE       = false;
            bool     bodyQuiet  = false;
            bool     preferDuty = false;
            uint32_t tags       = 0;
            int      pitchAdd   = 0;
            int      rateAdd    = 0;
            float    volumeMul  = 1.0f;
            float    idleScale  = 1.0f;
        };
        struct Line
        {
            Entity      guard{};
            Entity      after{};
            std::string text;
            std::string key;
            float       delay   = 0.0f;
            float       waited  = 0.0f;
            uint64_t    request = 0;
        };

        const std::string& pickLine(const std::vector<BarkLine>& pool, uint32_t mask, bool preferDuty);
        float              random01();
        Guard&             guardFor(Entity e, float idleScale = 1.0f);
        void               applyVoice(Guard& guard, const SpeechGate& gate);
        SpeechGate         speechFor(World& world, Entity e);

        GuardBarks                                  m_barks;
        Audio::SpeechSynth                          m_synth;
        std::unordered_map<uint32_t, Guard>         m_guards;
        std::unordered_set<uint32_t>                m_suppressed;
        std::unordered_map<uint64_t, std::string>   m_requests;
        std::unordered_map<std::string, AssetRef<Audio::SoundClip>> m_ready;
        std::vector<Line>                           m_lines;
        std::vector<GuardSubtitle>                  m_subtitles;
        std::string                                 m_lastLine;
        float                                       m_chatIn = 20.0f;
        float                                       m_clock  = 0.0f;
        float                                       m_lastAlertAt = -100.0f;
        uint32_t                                    m_rng    = 0x9E3779B9u;
        float                                       m_fatigueIdleMul = 0.40f;
        bool                                        m_fatigueIdleLoaded = false;
        bool                                        m_barkFallbackWarned = false;
    };

} // namespace Dark
