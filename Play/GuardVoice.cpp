#include "Play/GuardVoice.h"

#include "AI/AiComponents.h"
#include "AI/Motive.h"
#include "Assets/AssetManager.h"
#include "Character/HealthComponent.h"
#include "Core/Json.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/MathHelper.h"
#include "Audio/SoundComponents.h"
#include "Play/Interaction.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>

namespace Dark
{
    namespace
    {
        using json = nlohmann::json;

        constexpr uintmax_t kMaxBarkBytes = 256 * 1024;
        // Pain and a heard shot keep their own gap. The 4s situational cooldown does not gate them.
        constexpr float kBarkReactSeconds  = 1.5f;
        // The alert line leads. The first help call waits, then they keep calling while they can see you.
        constexpr float kHelpLeadSeconds   = 2.2f;
        constexpr float kHelpRepeatSeconds = 7.0f;

        bool seesPlayer(World& world, Entity e)
        {
            if (const AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e))
                return motive->sawPlayer;
            const AiAgentComponent* ai = world.get<AiAgentComponent>(e);
            return ai && ai->aware.alertness == AI::Alertness::Alert && ai->aware.seesNow;
        }

        const std::vector<BarkLine>* reactPool(const GuardBarks& barks, GuardBark bark)
        {
            switch (bark)
            {
            case GuardBark::Shot:     return &barks.shot;
            case GuardBark::HitHead:  return &barks.hitHead;
            case GuardBark::HitChest: return &barks.hitChest;
            case GuardBark::HitArm:   return &barks.hitArm;
            case GuardBark::HitLeg:   return &barks.hitLeg;
            case GuardBark::HitWaist: return &barks.hitWaist;
            case GuardBark::HitBody:  return &barks.hitBody;
            case GuardBark::None:     break;
            }
            return nullptr;
        }

        void readLines(const json& lines, const char* key, std::vector<BarkLine>& out)
        {
            if (!lines.contains(key))
                return;
            const json& list = lines[key];
            if (!list.is_array())
            {
                DE_LOG_WARN(LogCategory::AI, "GuardBarks: \"{}\" should be a list of lines", key);
                return;
            }
            for (const json& line : list)
            {
                if (line.is_string())
                {
                    if (!line.get_ref<const std::string&>().empty())
                        out.push_back(BarkLine{ line.get<std::string>(), 0 });
                    continue;
                }
                if (!line.is_object())
                    continue;
                if (!line.contains("text") || !line["text"].is_string() || line["text"].get_ref<const std::string&>().empty())
                {
                    DE_LOG_WARN(LogCategory::AI, "GuardBarks: \"{}\" line needs a text string", key);
                    continue;
                }
                if (line.contains("tags") && !line["tags"].is_array())
                {
                    DE_LOG_WARN(LogCategory::AI, "GuardBarks: \"{}\" tags should be a list", key);
                    continue;
                }
                BarkLine bark;
                bark.text = line["text"].get<std::string>();
                if (line.contains("tags"))
                {
                    for (const json& tag : line["tags"])
                    {
                        if (!tag.is_string())
                            continue;
                        AI::MotiveTag bit{};
                        if (AI::motiveTagFromName(tag.get_ref<const std::string&>(), bit))
                            bark.tags |= static_cast<uint32_t>(bit);
                    }
                }
                out.push_back(std::move(bark));
            }
        }

        bool isGuard(World& world, Entity e)
        {
            const HealthComponent* hp = world.get<HealthComponent>(e);
            return hp && hp->health.alive() && isInteractGuard(world, e);
        }
    } // namespace

    bool parseGuardBarks(std::string_view jsonText, GuardBarks& out, std::string* error)
    {
        const json root = json::parse(jsonText, nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            if (error)
                *error = "not a JSON object";
            return false;
        }
        GuardBarks b;
        bool       ok = true;
        ok &= jsonBoolOr(root, "enabled", b.enabled, true, "GuardBarks", error);
        ok &= jsonFloatOr(root, "volume", b.volume, 1.0f, "GuardBarks", error);
        ok &= jsonFloatOr(root, "maxDistance", b.maxDistance, 40.0f, "GuardBarks", error);
        ok &= jsonFloatOr(root, "hearRange", b.hearRange, 30.0f, "GuardBarks", error);
        ok &= jsonFloatOr(root, "idleMin", b.idleMin, 25.0f, "GuardBarks", error);
        ok &= jsonFloatOr(root, "idleMax", b.idleMax, 55.0f, "GuardBarks", error);
        ok &= jsonFloatOr(root, "chatRange", b.chatRange, 8.0f, "GuardBarks", error);
        ok &= jsonFloatOr(root, "chatEvery", b.chatEvery, 40.0f, "GuardBarks", error);
        if (!ok)
            return false;
        if (root.contains("lines") && root["lines"].is_object())
        {
            const json& lines = root["lines"];
            readLines(lines, "suspicious", b.suspicious);
            readLines(lines, "investigate", b.investigate);
            readLines(lines, "alert", b.alert);
            readLines(lines, "answer", b.answer);
            readLines(lines, "lost", b.lost);
            readLines(lines, "giveUp", b.giveUp);
            readLines(lines, "foundBody", b.foundBody);
            readLines(lines, "idle", b.idle);
            readLines(lines, "missing", b.missing);
            readLines(lines, "help", b.help);
            readLines(lines, "shot", b.shot);
            readLines(lines, "hitHead", b.hitHead);
            readLines(lines, "hitChest", b.hitChest);
            readLines(lines, "hitArm", b.hitArm);
            readLines(lines, "hitLeg", b.hitLeg);
            readLines(lines, "hitWaist", b.hitWaist);
            readLines(lines, "hitBody", b.hitBody);
        }
        if (root.contains("chats") && root["chats"].is_array())
        {
            for (const json& pair : root["chats"])
            {
                if (pair.is_array() && pair.size() == 2 && pair[0].is_string() && pair[1].is_string())
                    b.chats.emplace_back(pair[0].get<std::string>(), pair[1].get<std::string>());
            }
        }
        out = std::move(b);
        return true;
    }

    bool loadGuardBarks(const std::filesystem::path& path, GuardBarks& out, std::string* error)
    {
        std::error_code ec;
        if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec)
        {
            if (error)
                *error = "file not found: " + path.string();
            return false;
        }
        const uintmax_t size = std::filesystem::file_size(path, ec);
        if (ec || size > kMaxBarkBytes)
        {
            if (error)
                *error = "unreadable or too large: " + path.string();
            return false;
        }
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        return parseGuardBarks(ss.str(), out, error);
    }

    void GuardVoice::start(GuardBarks barks)
    {
        m_barks = std::move(barks);
        m_barkFallbackWarned = false;
        // A new start can see a motives file that was missing the first time.
        m_fatigueIdleLoaded = false;
        m_fatigueIdleAttempted = false;
        reset();
        if (m_barks.enabled)
            m_synth.start();
    }

    void GuardVoice::stop()
    {
        m_synth.stop();
        reset();
    }

    void GuardVoice::reset()
    {
        m_guards.clear();
        m_lines.clear();
        m_subtitles.clear();
        m_requests.clear();
        m_deathPlayed.clear();
        // Pins every synthesized bark. Dropped here so a scene release can collect the PCM.
        m_ready.clear();
        m_chatIn = 20.0f;
    }

    float GuardVoice::random01()
    {
        m_rng = m_rng * 1664525u + 1013904223u;
        return static_cast<float>((m_rng >> 8) & 0xFFFFFF) / 16777216.0f;
    }

    const std::string& GuardVoice::pickLine(const std::vector<BarkLine>& pool, uint32_t mask, bool preferDuty)
    {
        static const std::string kNone;
        if (pool.empty())
            return kNone;

        // Mask 0 is today's full pool, including lists longer than the stack filter.
        if (mask == 0)
        {
            size_t i = static_cast<size_t>(random01() * static_cast<float>(pool.size())) % pool.size();
            if (pool.size() > 1 && pool[i].text == m_lastLine)
                i = (i + 1) % pool.size();
            m_lastLine = pool[i].text;
            return pool[i].text;
        }

        int tagged[AI::kMotiveSpeechCandidates];
        int plain[AI::kMotiveSpeechCandidates];
        int all[AI::kMotiveSpeechCandidates];
        int nTagged = 0;
        int nPlain  = 0;
        int nAll    = 0;
        const int   limit = static_cast<int>(std::min(pool.size(), static_cast<size_t>(AI::kMotiveSpeechCandidates)));
        for (int i = 0; i < limit; ++i)
        {
            all[nAll++] = i;
            if (pool[static_cast<size_t>(i)].tags == 0)
                plain[nPlain++] = i;
            else if ((pool[static_cast<size_t>(i)].tags & mask) != 0u)
                tagged[nTagged++] = i;
        }
        const int* rows = nullptr;
        int        n    = 0;
        if (nTagged > 0)
        {
            rows = tagged;
            n    = nTagged;
        }
        else if (nPlain > 0)
        {
            rows = plain;
            n    = nPlain;
        }
        else
        {
            if (!m_barkFallbackWarned)
            {
                m_barkFallbackWarned = true;
                DE_LOG_WARN(LogCategory::AI, "GuardBarks: no line matched the motive tags");
            }
            rows = all;
            n    = nAll;
        }
        if (n <= 0 || !rows)
            return kNone;
        size_t slot = static_cast<size_t>(random01() * static_cast<float>(n)) % static_cast<size_t>(n);
        if (n > 1 && pool[static_cast<size_t>(rows[slot])].text == m_lastLine)
            slot = (slot + 1) % static_cast<size_t>(n);
        if (preferDuty && n > 1)
        {
            bool hasDuty  = false;
            bool hasOther = false;
            for (int k = 0; k < n; ++k)
            {
                const bool duty = (pool[static_cast<size_t>(rows[k])].tags & static_cast<uint32_t>(AI::MotiveTag::Duty)) != 0u;
                hasDuty         = hasDuty || duty;
                hasOther        = hasOther || !duty;
            }
            const size_t picked = static_cast<size_t>(rows[slot]);
            if (hasDuty && hasOther && (pool[picked].tags & static_cast<uint32_t>(AI::MotiveTag::Duty)) == 0u)
                slot = (slot + 1) % static_cast<size_t>(n);
        }
        const size_t picked = static_cast<size_t>(rows[slot]);
        m_lastLine = pool[picked].text;
        return pool[picked].text;
    }

    GuardVoice::Guard& GuardVoice::guardFor(Entity e, float idleScale)
    {
        auto [it, added] = m_guards.try_emplace(e.id());
        if (added)
        {
            const uint32_t h = e.id() * 2654435761u;
            it->second.voice     = static_cast<int>(h >> 7);
            it->second.hashPitch = static_cast<int>((h >> 12) % 6) - 3;
            it->second.hashRate  = static_cast<int>((h >> 17) % 3) - 1;
            it->second.pitch     = it->second.hashPitch;
            it->second.rate      = it->second.hashRate;
            const float span     = m_barks.idleMax - m_barks.idleMin;
            it->second.idleIn    = idleScale * (m_barks.idleMin + random01() * span);
        }
        return it->second;
    }

    void GuardVoice::applyVoice(Guard& guard, const SpeechGate& gate)
    {
        if (!gate.apply)
        {
            guard.pitch = guard.hashPitch;
            guard.rate  = guard.hashRate;
            return;
        }
        guard.pitch = AI::offsetSapi(guard.hashPitch, gate.pitchAdd);
        guard.rate  = AI::offsetSapi(guard.hashRate, gate.rateAdd);
    }

    GuardVoice::SpeechGate GuardVoice::speechFor(World& world, Entity e)
    {
        SpeechGate gate;
        const AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e);
        if (!motive || !motive->last.apply)
            return gate;
        gate.apply      = true;
        gate.quiet      = motive->last.quietBark;
        // -0.40 is the low-E bark line. quietExtraversion (0.25) only feeds quietBark itself.
        gate.lowE       = motive->traits.v[static_cast<int>(AI::TraitId::Extraversion)] <= -0.40f;
        // foundBody uses 0.90. quietBark's 0.70 threshold must not silence a body call.
        gate.bodyQuiet  = motive->last.fearScore >= 0.90f;
        gate.preferDuty = motive->last.preferDuty;
        gate.tags       = motive->last.tags;
        gate.pitchAdd   = motive->last.pitchAdd;
        gate.rateAdd    = motive->last.rateAdd;
        const float extra = motive->traits.v[static_cast<int>(AI::TraitId::Extraversion)];
        const float extraScale = Math::Clamp(1.0f - 0.30f * extra, 0.60f, 1.40f);
        // apply is already true here, so a false switch never reads the file.
        // One try per tick: a miss must not reload once per guard, and the next tick can pick up a fixed file.
        if (!m_fatigueIdleLoaded && !m_fatigueIdleAttempted)
        {
            m_fatigueIdleAttempted = true;
            AI::MotiveTuning tuning;
            if (AI::loadMotiveTuning(tuning) && std::isfinite(tuning.fatigueIdleMul))
            {
                m_fatigueIdleMul = tuning.fatigueIdleMul;
                m_fatigueIdleLoaded = true;
            }
        }
        const float fatigueScale = Math::Clamp(1.0f + m_fatigueIdleMul * motive->needs.fatigue, 1.0f, 1.50f);
        gate.idleScale = extraScale * fatigueScale;
        return gate;
    }

    void GuardVoice::say(Entity guard, const std::string& text, float delay, Entity after)
    {
        if (!m_barks.enabled || text.empty() || !guard.valid() || m_lines.size() > 12)
            return;
        if (m_suppressed.contains(guard.id()))
            return;
        Guard&            g   = guardFor(guard);
        const std::string key = std::format("speech:{}:{}:{}:{}", g.voice, g.pitch, g.rate, text);
        bool              asked = m_ready.contains(key);
        for (const auto& [id, pending] : m_requests)
            asked = asked || pending == key;
        if (!asked && m_synth.running())
        {
            if (const uint64_t id = m_synth.request(text, g.voice, g.rate, g.pitch))
                m_requests[id] = key;
        }
        m_lines.push_back(Line{ guard, after, text, key, delay, 0.0f, 0 });
    }

    void GuardVoice::setSuppressed(Entity speaker, bool suppressed, Audio::AudioSystem* audio)
    {
        if (!speaker.valid())
            return;
        if (!suppressed)
        {
            m_suppressed.erase(speaker.id());
            return;
        }
        m_suppressed.insert(speaker.id());
        stopSpeaker(speaker, audio);
    }

    void GuardVoice::stopSpeaker(Entity speaker, Audio::AudioSystem* audio)
    {
        if (!speaker.valid())
            return;
        const auto guard = m_guards.find(speaker.id());
        if (guard != m_guards.end())
        {
            if (audio && guard->second.playing != 0)
                audio->stop(guard->second.playing);
            guard->second.playing = 0;
        }
        std::vector<std::string> dropped;
        for (const Line& line : m_lines)
        {
            if (line.guard.id() == speaker.id())
                dropped.push_back(line.key);
        }
        std::erase_if(m_lines, [&](const Line& line) { return line.guard.id() == speaker.id(); });
        std::erase_if(m_subtitles, [&](const GuardSubtitle& subtitle) { return subtitle.speaker.id() == speaker.id(); });
        for (const std::string& key : dropped)
        {
            bool stillNeeded = false;
            for (const Line& line : m_lines)
                stillNeeded = stillNeeded || line.key == key;
            if (stillNeeded)
                continue;
            for (auto it = m_requests.begin(); it != m_requests.end();)
            {
                if (it->second != key)
                {
                    ++it;
                    continue;
                }
                m_synth.cancel(it->first);
                it = m_requests.erase(it);
            }
        }
    }

    void GuardVoice::playDeaths(World& world, Audio::AudioSystem& audio, AssetManager& assets)
    {
        world.each<AiAgentComponent>([&](Entity e, AiAgentComponent&) {
            if (!isInteractGuard(world, e))
                return;
            const HealthComponent* hp = world.get<HealthComponent>(e);
            if (!hp)
                return;
            if (hp->health.alive())
            {
                m_deathPlayed.erase(e.id());
                return;
            }
            if (m_deathPlayed.contains(e.id()))
                return;
            m_deathPlayed.insert(e.id());
            stopSpeaker(e, &audio);
            audio.stopSource(e.id());
            playSoundCue(world, audio, assets, e, "death");
        });
    }

    void GuardVoice::tick(World& world, Audio::AudioSystem& audio, AssetManager& assets, const Math::Vector3f& listener, float dt)
    {
        Audio::SpeechResult result;
        while (m_synth.poll(result))
        {
            const auto it = m_requests.find(result.id);
            if (it == m_requests.end())
                continue;
            AssetRef<Audio::SoundClip> clip;
            if (result.ok)
            {
                auto made = std::make_shared<Audio::SoundClip>();
                if (made->createFromPcm(std::move(result.pcm)))
                {
                    made->setKey(it->second);
                    clip = assets.internSoundClip(std::move(made), it->second);
                }
            }
            m_ready[it->second] = clip;
            m_requests.erase(it);
        }

        if (!m_barks.enabled)
        {
            playDeaths(world, audio, assets);
            return;
        }
        m_clock += dt;
        if (!m_fatigueIdleLoaded)
            m_fatigueIdleAttempted = false;

        struct Seen
        {
            Entity         e{};
            Math::Vector3f pos{};
            AI::Alertness  now = AI::Alertness::Calm;
        };
        // Death does not finish the current line. Stop the voice and drop anything still queued.
        std::vector<uint32_t> deadSpeakers;
        for (const auto& entry : m_guards)
        {
            if (!isGuard(world, Entity{ entry.first }))
                deadSpeakers.push_back(entry.first);
        }
        for (uint32_t id : deadSpeakers)
        {
            const Entity speaker{ id };
            stopSpeaker(speaker, &audio);
            if (AiAgentComponent* ai = world.get<AiAgentComponent>(speaker))
            {
                ai->pendingBark = GuardBark::None;
                ai->barkArmed   = false;
            }
            m_guards.erase(id);
        }
        playDeaths(world, audio, assets);

        std::vector<Seen> guards;
        std::vector<Entity> reporting;
        world.each<AiAgentComponent>([&](Entity e, AiAgentComponent& ai) {
            const TransformComponent* xf = world.get<TransformComponent>(e);
            if (xf && isGuard(world, e))
                guards.push_back(Seen{ e, xf->position, ai.aware.alertness });
            if (ai.reportMissing)
            {
                ai.reportMissing = false;
                if (xf && isGuard(world, e))
                    reporting.push_back(e);
            }
        });
        for (Entity e : reporting)
        {
            const SpeechGate gate = speechFor(world, e);
            Guard&           g    = guardFor(e, gate.idleScale);
            applyVoice(g, gate);
            g.last = AI::Alertness::Investigating;
            say(e, pickLine(m_barks.missing, gate.tags, gate.preferDuty));
        }

        auto nearestBuddy = [&](const Seen& self, float range) {
            Entity best{};
            float  bestD = range * range;
            for (const Seen& other : guards)
            {
                const float d = (other.pos - self.pos).MagnitudeSqrd();
                if (other.e.id() != self.e.id() && d < bestD)
                {
                    bestD = d;
                    best  = other.e;
                }
            }
            return best;
        };

        // A shot is heard before this tick. The hit is written after it. An unarmed shot waits one look
        // so the landed hit can replace it. Pain and shots are not hushed.
        auto speakPending = [&](Entity e, Guard& g, const SpeechGate& gate) {
            if (g.reactIn > 0.0f)
                g.reactIn -= dt;
            AiAgentComponent* ai = world.get<AiAgentComponent>(e);
            if (!ai || ai->pendingBark == GuardBark::None)
                return;
            if (!ai->barkArmed)
            {
                ai->barkArmed = true;
                return;
            }
            if (g.reactIn > 0.0f)
                return;
            if (const std::vector<BarkLine>* pool = reactPool(m_barks, ai->pendingBark))
                say(e, pickLine(*pool, gate.tags, gate.preferDuty));
            ai->pendingBark = GuardBark::None;
            ai->barkArmed   = false;
            g.reactIn       = kBarkReactSeconds;
        };

        for (const Seen& s : guards)
        {
            const bool       fresh = !m_guards.contains(s.e.id());
            const SpeechGate gate  = speechFor(world, s.e);
            Guard&           g     = guardFor(s.e, gate.idleScale);
            applyVoice(g, gate);
            if (g.playing && !audio.isPlaying(g.playing))
                g.playing = 0;
            if (g.playing)
                audio.setVoicePosition(g.playing, s.pos + Math::Vector3f{ 0.0f, 1.6f, 0.0f });
            g.cooldown -= dt;
            if (fresh)
            {
                const bool sees = seesPlayer(world, s.e);
                g.sawYou        = sees;
                if (sees)
                    g.helpIn = kHelpLeadSeconds;
            }
            else
            {
                const AI::Alertness          was      = g.last;
                const bool                   ready    = g.cooldown <= 0.0f;
                const bool                   hushSoft = gate.apply && (gate.quiet || gate.lowE);
                const std::vector<BarkLine>* pool     = nullptr;
                if (s.now == AI::Alertness::Alert && was != AI::Alertness::Alert)
                {
                    const bool hushAlert = gate.apply && gate.quiet;
                    const bool first     = m_clock - m_lastAlertAt > 4.0f;
                    if (!hushAlert)
                    {
                        if (first)
                            say(s.e, pickLine(m_barks.alert, gate.tags, gate.preferDuty));
                        else if (ready)
                            say(s.e, pickLine(m_barks.answer, gate.tags, gate.preferDuty), 0.3f + 0.4f * random01());
                    }
                    m_lastAlertAt = m_clock;
                    g.cooldown    = 4.0f;
                }
                else if (s.now == AI::Alertness::Suspicious && was == AI::Alertness::Calm)
                {
                    if (!hushSoft)
                        pool = &m_barks.suspicious;
                }
                else if (s.now == AI::Alertness::Investigating && (was == AI::Alertness::Calm || was == AI::Alertness::Suspicious))
                {
                    if (!hushSoft)
                        pool = &m_barks.investigate;
                }
                else if (s.now == AI::Alertness::Searching && was == AI::Alertness::Alert)
                    pool = &m_barks.lost;
                else if (s.now == AI::Alertness::Searching && was != AI::Alertness::Searching)
                {
                    if (!(gate.apply && gate.bodyQuiet))
                        pool = &m_barks.foundBody;
                }
                else if (s.now == AI::Alertness::Calm && (was == AI::Alertness::Investigating || was == AI::Alertness::Searching))
                {
                    if (!(gate.apply && gate.quiet))
                        pool = &m_barks.giveUp;
                }
                else if (s.now == AI::Alertness::Calm && was == AI::Alertness::Calm)
                {
                    g.idleIn -= dt;
                    if (g.idleIn <= 0.0f)
                    {
                        const float span = m_barks.idleMax - m_barks.idleMin;
                        g.idleIn         = gate.idleScale * (m_barks.idleMin + random01() * span);
                        if ((s.pos - listener).MagnitudeSqrd() < m_barks.hearRange * m_barks.hearRange && !g.playing && !hushSoft)
                            pool = &m_barks.idle;
                    }
                }
                if (pool && (ready || pool == &m_barks.foundBody || pool == &m_barks.lost))
                {
                    say(s.e, pickLine(*pool, gate.tags, gate.preferDuty));
                    g.cooldown = 4.0f;
                }
                const bool sees = seesPlayer(world, s.e);
                if (sees && !g.sawYou)
                    g.helpIn = kHelpLeadSeconds;
                g.sawYou = sees;
                if (g.helpIn > 0.0f)
                    g.helpIn -= dt;
                // Help follows the alert line. quietBark is the only hush. Pain and shots are not.
                if (sees && s.now == AI::Alertness::Alert && g.helpIn <= 0.0f && !gate.quiet)
                {
                    say(s.e, pickLine(m_barks.help, gate.tags, gate.preferDuty));
                    g.helpIn = kHelpRepeatSeconds;
                }
            }
            speakPending(s.e, g, gate);
            g.last = s.now;
        }

        m_chatIn -= dt;
        if (m_chatIn <= 0.0f && !m_barks.chats.empty())
        {
            m_chatIn = m_barks.chatEvery * (0.7f + 0.6f * random01());
            auto chatHushed = [&](Entity e) {
                const SpeechGate gate = speechFor(world, e);
                return gate.apply && (gate.quiet || gate.lowE);
            };
            for (size_t a = 0; a < guards.size(); ++a)
            {
                if (guards[a].now != AI::Alertness::Calm || (guards[a].pos - listener).MagnitudeSqrd() > m_barks.hearRange * m_barks.hearRange)
                    continue;
                bool spoke = false;
                for (size_t b = a + 1; b < guards.size() && !spoke; ++b)
                {
                    if (guards[b].now != AI::Alertness::Calm || (guards[b].pos - guards[a].pos).MagnitudeSqrd() > m_barks.chatRange * m_barks.chatRange)
                        continue;
                    if (chatHushed(guards[a].e) || chatHushed(guards[b].e))
                        continue;
                    const SpeechGate gateA = speechFor(world, guards[a].e);
                    const SpeechGate gateB = speechFor(world, guards[b].e);
                    applyVoice(guardFor(guards[a].e, gateA.idleScale), gateA);
                    applyVoice(guardFor(guards[b].e, gateB.idleScale), gateB);
                    const auto& chat = m_barks.chats[static_cast<size_t>(random01() * static_cast<float>(m_barks.chats.size())) % m_barks.chats.size()];
                    say(guards[a].e, chat.first);
                    say(guards[b].e, chat.second, 0.4f, guards[a].e);
                    spoke = true;
                }
                if (spoke)
                    break;
            }
        }

        for (size_t i = 0; i < m_lines.size();)
        {
            Line& line = m_lines[i];
            line.waited += dt;
            const TransformComponent* xf = world.alive(line.guard) ? world.get<TransformComponent>(line.guard) : nullptr;
            if (!xf || !isGuard(world, line.guard) || line.waited > 14.0f)
            {
                m_lines.erase(m_lines.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            bool waiting = false;
            for (size_t k = 0; k < i; ++k)
                waiting = waiting || m_lines[k].guard.id() == line.guard.id() || (line.after.valid() && m_lines[k].guard.id() == line.after.id());
            Guard& g = guardFor(line.guard);
            if (g.playing)
                waiting = true;
            if (line.after.valid())
            {
                const auto other = m_guards.find(line.after.id());
                waiting = waiting || (other != m_guards.end() && other->second.playing != 0);
            }
            if (waiting)
            {
                ++i;
                continue;
            }
            line.delay -= dt;
            const auto readyClip = m_ready.find(line.key);
            const bool pending   = readyClip == m_ready.end() && m_synth.running() && line.waited < 4.0f;
            if (line.delay > 0.0f || pending)
            {
                ++i;
                continue;
            }
            float shown = 2.5f;
            if (readyClip != m_ready.end() && readyClip->second)
            {
                const AssetRef<Audio::SoundClip>& clip = readyClip->second;
                float volumeMul = 1.0f;
                if (const AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(line.guard))
                {
                    if (motive->last.apply)
                        volumeMul = motive->last.barkVolumeMul;
                }
                const Math::Vector3f mouth = xf->position + Math::Vector3f{ 0.0f, 1.6f, 0.0f };
                Audio::PlayDesc desc;
                desc.spatial     = true;
                desc.position    = mouth;
                desc.volume      = m_barks.volume * volumeMul;
                desc.minDistance = 3.0f;
                desc.maxDistance = m_barks.maxDistance;
                desc.sourceId    = line.guard.id();
                desc.doppler     = false;
                // Stimulus stays empty. Barks are speech, not a noise cue. hearRange in the bark file is the player-listener cull.
                g.playing = audio.play(clip, desc);
                if (clip->sampleRate() > 0)
                    shown = static_cast<float>(clip->frameCount()) / static_cast<float>(clip->sampleRate()) + 0.6f;
            }
            DE_LOG_INFO(LogCategory::AI, "Guard {} says: \"{}\"", line.guard.id(), line.text);
            m_subtitles.push_back(GuardSubtitle{ line.guard, line.text, shown });
            m_lines.erase(m_lines.begin() + static_cast<std::ptrdiff_t>(i));
        }

        for (size_t i = 0; i < m_subtitles.size();)
        {
            m_subtitles[i].timeLeft -= dt;
            if (m_subtitles[i].timeLeft <= 0.0f)
                m_subtitles.erase(m_subtitles.begin() + static_cast<std::ptrdiff_t>(i));
            else
                ++i;
        }
    }

} // namespace Dark
