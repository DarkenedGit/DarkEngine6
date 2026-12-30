#include "Core/Application.h"
#include "Combat/StatusDef.h"
#include "ContentDb/ContentDb.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Gameplay/Item.h"
#include "Core/MainThread.h"
#include "Core/PathText.h"
#include "Core/Version.h"
#include "Input/InputCodes.h"
#include "Render/FrameRecord.h"
#include "Render/GpuResourceCache.h"
#include "Render/Profile.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>
#include <stdlib.h>
#include <vector>

namespace Dark
{

    namespace
    {
        bool isAsciiSpace(unsigned char c)
        {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
        }

        bool tokenEq(const char* a, const char* b)
        {
            if (!a || !b)
                return false;
            while (*a && *b && *a == *b)
            {
                ++a;
                ++b;
            }
            return *a == 0 && *b == 0;
        }

        bool tokenStartsWith(const char* s, const char* prefix)
        {
            if (!s || !prefix)
                return false;
            while (*prefix)
            {
                if (*s != *prefix)
                    return false;
                ++s;
                ++prefix;
            }
            return true;
        }

        bool parsePortDigits(const char* s, uint16_t& out)
        {
            if (!s || *s == 0)
                return false;

            uint32_t v = 0;
            const char* p = s;
            while (*p)
            {
                const unsigned char c = static_cast<unsigned char>(*p);
                if (c < '0' || c > '9')
                    return false;
                const uint32_t d = static_cast<uint32_t>(c - '0');
                if (v > (65535u - d) / 10u)
                    return false;
                v = v * 10u + d;
                ++p;
            }
            out = static_cast<uint16_t>(v);
            return true;
        }

        // "2560x1440" -> 2560, 1440. Each side 64..16384.
        bool parseWindowSize(const char* s, uint32_t& w, uint32_t& h)
        {
            if (!s)
                return false;
            uint32_t    side[2]{};
            const char* q = s;
            for (int i = 0; i < 2; ++i)
            {
                uint32_t v      = 0;
                int      digits = 0;
                while (*q >= '0' && *q <= '9')
                {
                    v = v * 10u + static_cast<uint32_t>(*q - '0');
                    if (v > 16384u)
                        return false;
                    ++q;
                    ++digits;
                }
                if (digits == 0 || v < 64u)
                    return false;
                side[i] = v;
                if (i == 0)
                {
                    if (*q != 'x' && *q != 'X')
                        return false;
                    ++q;
                }
            }
            if (*q != 0)
                return false;
            w = side[0];
            h = side[1];
            return true;
        }

        bool nextToken(const char*& p, char* buf, uint32_t cap)
        {
            if (!p || !buf || cap < 2)
                return false;

            while (*p && isAsciiSpace(static_cast<unsigned char>(*p)))
                ++p;
            if (*p == 0)
                return false;

            uint32_t n = 0;
            bool overflow = false;
            while (*p && !isAsciiSpace(static_cast<unsigned char>(*p)))
            {
                if (n + 1 >= cap)
                    overflow = true;
                else
                    buf[n++] = *p;
                ++p;
            }
            if (overflow)
            {
                buf[0] = 0;
                return true;
            }
            buf[n] = 0;
            return true;
        }
    } // namespace

    bool parseNetCommandLine(const char* lpCmdLine, AppConfig& cfg)
    {
        bool     sawHost  = false;
        bool     sawJoin  = false;
        uint16_t hostPort = kNetDefaultPort;
        Address  joinAddr{};
        joinAddr.port = kNetDefaultPort;

        const char* p = lpCmdLine ? lpCmdLine : "";
        char        tok[96];

        while (nextToken(p, tok, sizeof(tok)))
        {
            if (tok[0] == 0)
                continue;

            if (tokenEq(tok, "-host"))
            {
                sawHost = true;
                const char* peek = p;
                char        next[96];
                if (nextToken(peek, next, sizeof(next)) && next[0] != 0 && parsePortDigits(next, hostPort))
                    p = peek;
                continue;
            }

            if (tokenStartsWith(tok, "-host:"))
            {
                uint16_t port = 0;
                if (!parsePortDigits(tok + 6, port))
                {
                    DE_LOG_ERROR(LogCategory::Networking, "parseNetCommandLine: invalid -host port");
                    continue;
                }
                sawHost  = true;
                hostPort = port;
                continue;
            }

            if (tokenEq(tok, "-join"))
            {
                const char* peek = p;
                char        next[96];
                if (!nextToken(peek, next, sizeof(next)) || next[0] == 0)
                {
                    DE_LOG_ERROR(LogCategory::Networking, "parseNetCommandLine: -join missing address");
                    continue;
                }
                Address addr{};
                addr.port = kNetDefaultPort;
                if (!parseIPv4(next, addr))
                {
                    DE_LOG_ERROR(LogCategory::Networking, "parseNetCommandLine: invalid -join address");
                    continue;
                }
                p        = peek;
                sawJoin  = true;
                joinAddr = addr;
                continue;
            }

            if (tokenStartsWith(tok, "-join:"))
            {
                Address addr{};
                addr.port = kNetDefaultPort;
                if (!parseIPv4(tok + 6, addr))
                {
                    DE_LOG_ERROR(LogCategory::Networking, "parseNetCommandLine: invalid -join address");
                    continue;
                }
                sawJoin  = true;
                joinAddr = addr;
                continue;
            }

            if (tokenEq(tok, "-debug"))
            {
                cfg.debugListen     = true;
                cfg.debugListenPort = kDebugDefaultPort;
                const char* peek = p;
                char        next[96];
                if (nextToken(peek, next, sizeof(next)) && next[0] != 0 && parsePortDigits(next, cfg.debugListenPort))
                    p = peek;
                continue;
            }

            if (tokenEq(tok, "-debug-lan"))
            {
                cfg.debugListen     = true;
                cfg.debugAllowLan   = true;
                cfg.debugListenPort = kDebugDefaultPort;
                const char* peek = p;
                char        next[96];
                if (nextToken(peek, next, sizeof(next)) && next[0] != 0 && parsePortDigits(next, cfg.debugListenPort))
                    p = peek;
                continue;
            }

            if (tokenStartsWith(tok, "-debug:"))
            {
                uint16_t port = 0;
                if (!parsePortDigits(tok + 7, port))
                {
                    DE_LOG_ERROR(LogCategory::Debug, "parseNetCommandLine: invalid -debug port");
                    continue;
                }
                cfg.debugListen     = true;
                cfg.debugListenPort = port;
                continue;
            }
        }

        if (sawHost && sawJoin)
        {
            DE_LOG_ERROR(LogCategory::Networking, "parseNetCommandLine: cannot use -host and -join together");
            cfg.netHost     = false;
            cfg.netHostPort = kNetDefaultPort;
            cfg.netJoin     = Address{};
            return false;
        }

        if (sawHost)
        {
            cfg.netHost     = true;
            cfg.netHostPort = hostPort;
        }
        if (sawJoin)
            cfg.netJoin = joinAddr;
        return true;
    }

    bool parseAppCommandLine(const char* lpCmdLine, AppConfig& cfg)
    {
        const char* p = lpCmdLine ? lpCmdLine : "";
        char        tok[96];

        while (nextToken(p, tok, sizeof(tok)))
        {
            if (tok[0] == 0)
                continue;
            if (tokenEq(tok, "-no-splash"))
                cfg.cliNoSplash = true;
            else if (tokenEq(tok, "-splash"))
                cfg.cliSplash = true;
            else if (tokenEq(tok, "-no-menu"))
                cfg.cliNoMenu = true;
            else if (tokenEq(tok, "-menu"))
                cfg.cliMenu = true;
            else if (tokenEq(tok, "-debug-levels"))
                cfg.cliDebugLevels = true;
            else if (tokenEq(tok, "-no-debug-levels"))
                cfg.cliNoDebugLevels = true;
            else if (tokenEq(tok, "-mods-nearby"))
                cfg.cliModsNearby = true;
            else if (tokenEq(tok, "-forward"))
                DE_LOG_WARN(LogCategory::Render, "parseAppCommandLine: -forward was removed; the 3D frame is always deferred");
            else if (tokenEq(tok, "-no-vsync"))
                cfg.vsync = false;
            else if (tokenEq(tok, "-window"))
            {
                char     size[32];
                uint32_t w = 0;
                uint32_t h = 0;
                if (nextToken(p, size, sizeof(size)) && parseWindowSize(size, w, h))
                {
                    cfg.width  = w;
                    cfg.height = h;
                }
                else
                    DE_LOG_ERROR(LogCategory::Render, "parseAppCommandLine: -window needs WIDTHxHEIGHT (e.g. 2560x1440)");
            }
        }

        // Substring match, as Sandbox always did: "-scene:" up to the next space.
        if (const char* at = std::strstr(lpCmdLine ? lpCmdLine : "", "-scene:"))
        {
            const char* start = at + 7;
            const char* end   = start;
            while (*end && !isAsciiSpace(static_cast<unsigned char>(*end)))
                ++end;
            cfg.cliScene.assign(start, end);
        }
        if (lpCmdLine)
        {
            const char* at = lpCmdLine;
            while ((at = std::strstr(at, "-mods:")) != nullptr)
            {
                const char* start = at + 6;
                const char* end   = start;
                while (*end && !isAsciiSpace(static_cast<unsigned char>(*end)))
                    ++end;
                if (start != end)
                    cfg.cliModDirs.emplace_back(std::string(start, end));
                at = end;
            }
        }

        FrameCaptureArgs capture{};
        if (!parseFrameCaptureArgs(lpCmdLine, capture))
        {
            cfg.capture = FrameCaptureArgs{};
            return false;
        }
        cfg.capture = std::move(capture);
        if (cfg.capture.enabled)
        {
            // A capture boots straight into the scene.
            cfg.cliNoSplash = true;
            cfg.cliNoMenu   = true;
        }
        return true;
    }

    bool shouldShowSplash(const AppConfig& cfg, bool jsonEnabled)
    {
        char*  env = nullptr;
        size_t len = 0;
        if (_dupenv_s(&env, &len, "DE_NO_SPLASH") == 0 && env && env[0] != '\0')
        {
            free(env);
            return false;
        }
        free(env);

        if (cfg.cliNoSplash)
            return false;
        if (cfg.cliSplash)
            return true;
        if (!cfg.showSplash)
            return false;
        if (!jsonEnabled)
            return false;
        return true;
    }

    bool shouldShowMainMenu(const AppConfig& cfg)
    {
        char*  env = nullptr;
        size_t len = 0;
        if (_dupenv_s(&env, &len, "DE_NO_MENU") == 0 && env && env[0] != '\0')
        {
            free(env);
            return false;
        }
        free(env);

        if (cfg.cliNoMenu)
            return false;
        if (cfg.cliMenu)
            return true;
        // CLI host/join should land in the session, not the picker.
        if (cfg.netHost || cfg.netJoin.ipv4 != 0 || cfg.netJoin.port != 0)
            return false;
        return cfg.showMainMenu;
    }

    bool shouldShowDebugLevelJump(const AppConfig& cfg)
    {
        char*  env = nullptr;
        size_t len = 0;
        if (_dupenv_s(&env, &len, "DE_NO_DEBUG_LEVELS") == 0 && env && env[0] != '\0')
        {
            free(env);
            return false;
        }
        free(env);

        if (cfg.cliNoDebugLevels)
            return false;
        if (cfg.cliDebugLevels)
            return true;
        return cfg.debugLevelJump;
    }

    Application::Application(const AppConfig& cfg)
        : m_logSession()
        , m_window(cfg.title, cfg.width, cfg.height)
        , m_input()
        , m_renderer(m_window, cfg.vsync)
        , m_config(cfg)
    {
        m_window.setInput(&m_input);
        if (!m_audio.create())
            DE_LOG_WARN(LogCategory::Audio, "Audio: disabled (no device or XAudio2 init failed)");
        if constexpr (kEngineHasGit)
            DE_LOG_INFO("DarkEngine6 {} ({}) — starting up (D3D12)", kEngineVersion, kEngineGit);
        else
            DE_LOG_INFO("DarkEngine6 {} — starting up (D3D12)", kEngineVersion);
        if (!initOk())
            DE_LOG_FATAL(LogCategory::Render, "Renderer init failed");
    }

    Application::~Application()
    {
        // No-op until some host calls start(). Safe to repeat.
        m_jobs.shutdown();
        if (m_loading.isReady())
            m_loading.shutdown(m_renderer);
        m_debug.shutdown();
        m_network.shutdown();
        m_window.setInput(nullptr);
        DE_LOG_INFO("DarkEngine6 — shutting down");
    }

    void Application::applyNetConfig()
    {
        m_network.setSceneMode(m_config.netSceneMode);
        if (m_config.netHost)
        {
            m_network.host(m_config.netHostPort);
            return;
        }
        if (m_config.netJoin.ipv4 != 0 || m_config.netJoin.port != 0)
            m_network.join(m_config.netJoin);
    }

    void Application::applyDebugConfig()
    {
        m_debug.setAppTitle(m_config.title);
        m_debug.setAllowLan(m_config.debugAllowLan);
        if (m_config.debugListen)
            m_debug.listen(m_config.debugListenPort);
    }

    void Application::mountDefaultContentRoots()
    {
        ContentModSearch search;
        search.nearby        = m_config.cliModsNearby;
        search.extraModsDirs = m_config.cliModDirs;
        setContentModSearch(std::move(search));
        loadContentDatabase();
        reloadItemCatalog();
        Combat::reloadStatusCatalog();
        remountAssetRoots();
        m_network.setContentHash(contentSetHash());
    }

    void Application::remountAssetRoots()
    {
        m_assets.clearMounts();
        for (const std::filesystem::path& overlay : contentOverlayRoots())
            m_assets.mountDirectory(overlay);
        m_assets.mountContentRoots();
    }

    bool Application::shouldShowSplash() const
    {
        return Dark::shouldShowSplash(m_config, m_loading.config().enabled);
    }

    bool Application::skipPressed() const
    {
        if (m_input.keyPressed(Key::Escape))
            return true;
        if (m_input.mousePressed(MouseButton::Left))
            return true;
        for (int i = 0; i < kMaxGamepads; ++i)
        {
            if (m_input.buttonPressed(GamepadButton::Start, i))
                return true;
        }
        return false;
    }

    LoadingDrawState Application::makeDrawState() const
    {
        LoadingDrawState state;
        state.phase         = m_loading.phase();
        state.timeSec       = static_cast<float>(m_window.getTime());
        state.fade          = m_bootFade;
        state.reducedMotion = m_loading.config().reducedMotion;
        return state;
    }

    void Application::presentClearOnly()
    {
        const float savedClear[4] = {
            m_renderer.clearColor()[0], m_renderer.clearColor()[1],
            m_renderer.clearColor()[2], m_renderer.clearColor()[3]
        };
        const float* bg = m_loading.config().background;
        m_renderer.setClearColor(bg[0], bg[1], bg[2], bg[3]);

        DE_LOG_INFO("LoadingScreen: first present (clear)");
        const bool began = m_renderer.beginFrame();
        const bool ended = began && m_renderer.endFrame();
        const PresentStatus presented = ended ? m_renderer.presentStatus() : PresentStatus::Failed;

        m_renderer.setClearColor(savedClear[0], savedClear[1], savedClear[2], savedClear[3]);
        if (!began || !ended)
        {
            DE_LOG_ERROR(LogCategory::Render, "Present failed; stopping");
            m_running = false;
            return;
        }
        if (presented != PresentStatus::Ok)
            failPresent(presented);
    }

    void Application::failPresent(PresentStatus status)
    {
        const bool removed = status == PresentStatus::DeviceRemoved;
        if (removed)
            DE_LOG_ERROR(LogCategory::Render, "Present failed; device removed; stopping");
        else
            DE_LOG_ERROR(LogCategory::Render, "Present failed; stopping");
        onDeviceLost(removed);
        m_running = false;
    }

    bool Application::pumpSplashFrame()
    {
        if (m_bootPresenting)
            return m_running && !m_window.shouldClose();

        m_bootPresenting = true;

        m_input.beginFrame();
        m_window.pollEvents();
        if (m_window.takeSizeChanged())
            m_renderer.resize(m_window.width(), m_window.height());
        m_input.updateDevices();
        m_audio.tick();
        m_loading.tickMovie();

        if (m_window.shouldClose())
        {
            m_running        = false;
            m_bootPresenting = false;
            return false;
        }

        if (m_window.isFocused() && skipPressed())
        {
#if defined(_DEBUG)
            m_loading.skipCurrentPhaseDwell();
#else
            if (m_loading.phase() != LoadingPhase::Engine && m_loading.config().skipOnKey)
                m_loading.skipCurrentPhaseDwell();
#endif
        }

        if (m_window.isMinimized())
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 16, QS_ALLINPUT);
            m_bootPresenting = false;
            return m_running;
        }

        const float savedClear[4] = {
            m_renderer.clearColor()[0], m_renderer.clearColor()[1],
            m_renderer.clearColor()[2], m_renderer.clearColor()[3]
        };
        const float* bg = m_loading.config().background;
        m_renderer.setClearColor(bg[0], bg[1], bg[2], bg[3]);

        if (!m_renderer.beginFrame())
        {
            DE_LOG_ERROR(LogCategory::Render, "beginFrame failed; stopping");
            m_running        = false;
            m_bootPresenting = false;
            m_renderer.setClearColor(savedClear[0], savedClear[1], savedClear[2], savedClear[3]);
            return false;
        }
        frameNoteBeginFrame(m_jobs, m_renderer.frameIndex());
        m_loading.draw(m_renderer, makeDrawState());
        const bool joined = frameJoinRender(m_jobs, m_renderer.frameIndex());
        if (!joined || !m_renderer.endFrame())
        {
            DE_LOG_ERROR(LogCategory::Render, "Present failed; stopping");
            m_running        = false;
            m_bootPresenting = false;
            m_renderer.setClearColor(savedClear[0], savedClear[1], savedClear[2], savedClear[3]);
            return false;
        }
        const PresentStatus presented = m_renderer.presentStatus();
        if (presented != PresentStatus::Ok)
        {
            failPresent(presented);
            m_bootPresenting = false;
            m_renderer.setClearColor(savedClear[0], savedClear[1], savedClear[2], savedClear[3]);
            return false;
        }
        m_renderer.setClearColor(savedClear[0], savedClear[1], savedClear[2], savedClear[3]);

        m_bootPresenting = false;
        return true;
    }

    bool Application::pumpBootFrame()
    {
        if (!splashActive())
            return m_running && !m_window.shouldClose();
        return pumpSplashFrame();
    }

    void Application::runFadeLoop()
    {
        if (m_loading.config().reducedMotion)
            return;

        m_loading.setPhase(LoadingPhase::FadeOut);
        constexpr float kFadeSeconds = 0.2f;
        const double    fadeStart    = m_window.getTime();
        while (m_running && !m_window.shouldClose())
        {
            const float t = static_cast<float>(m_window.getTime() - fadeStart);
            if (t >= kFadeSeconds)
                break;
            m_bootFade = 1.0f - (t / kFadeSeconds);
            if (m_bootFade < 0.0f)
                m_bootFade = 0.0f;
            if (!pumpSplashFrame())
                break;
        }
        m_bootFade = 1.0f;
    }

    void Application::run()
    {
        bindMainThread();
        if (!initOk())
            return;

        mountDefaultContentRoots();
        if (m_config.capture.enabled && !loadCapturePreset())
            return;
        // Scene and terrain CPU reads use the IO lane. The flag off leaves those reads on the caller.
        if (m_config.asyncSceneLoad)
            m_jobs.start();
        m_loading.tryLoadConfig(m_config);
        const bool splash  = shouldShowSplash();
        bool       onInitRan     = false;
        bool       splashCreated = false;

        if (splash)
        {
            m_splashActive = true;
            presentClearOnly();
            if (!m_running || m_window.shouldClose())
            {
                m_splashActive = false;
                return;
            }
            splashCreated = m_loading.create(m_renderer);
            if (splashCreated)
                m_loading.bindMovieServices(&m_renderer, &m_audio, &m_assets);

            DE_LOG_INFO("LoadingScreen: engine phase ({:.2f}s min)", m_loading.config().engine.minSeconds);
            m_loading.setPhase(LoadingPhase::Engine);
            while (m_running && !m_window.shouldClose() && m_loading.remainingDwell() > 0.0f)
            {
                if (!pumpSplashFrame())
                    break;
                m_loading.tryLoadAssets(m_renderer);
            }

            if (m_running && !m_window.shouldClose())
                m_loading.tryLoadAssets(m_renderer);

            if (!m_running || m_window.shouldClose())
            {
                if (splashCreated)
                    m_loading.shutdown(m_renderer);
                m_splashActive = false;
                return;
            }

            DE_LOG_INFO("LoadingScreen: host phase '{}'", m_config.hostId ? m_config.hostId : "app");
            m_loading.setPhase(LoadingPhase::Host);
            onInitRan = true;
            onInit();

            while (m_running && !m_window.shouldClose() && m_loading.remainingDwell() > 0.0f)
            {
                if (!pumpSplashFrame())
                    break;
            }

            if (m_running && !m_window.shouldClose())
                runFadeLoop();

            DE_LOG_INFO("LoadingScreen: teardown");
            if (splashCreated)
                m_loading.shutdown(m_renderer);
            m_splashActive = false;
        }
        else
        {
            onInitRan = true;
            onInit();
        }

        if (!m_running || m_window.shouldClose())
        {
            if (onInitRan)
            {
                m_jobs.shutdown();
                onShutdown();
            }
            return;
        }

        onSplashFinished();

        applyNetConfig();
        applyDebugConfig();

        double lastTime = m_window.getTime();

        while (m_running && !m_window.shouldClose())
        {
            // Edges cleared first, then OS messages fill keyboard pressed/released.
            m_input.beginFrame();
            m_window.pollEvents();
            if (m_window.shouldClose())
                break;
            if (m_window.takeSizeChanged())
            {
                if (!m_renderer.resize(m_window.width(), m_window.height()))
                {
                    DE_LOG_ERROR(LogCategory::Render, "resize failed; stopping");
                    break;
                }
            }
            m_input.updateDevices();

            const double now = m_window.getTime();
            // Subtract in double: a float clock loses milliseconds after a few hours of uptime.
            float dt = static_cast<float>(now - lastTime);
            lastTime = now;
            float frameDt = dt;
            if (frameDt < 0.0f)
                frameDt = 0.0f;

            if (dt < 0.0f || dt > 0.25f)
                dt = 1.0f / 60.0f;

            CaptureFrameAction capture{};
            if (m_config.capture.enabled && !m_captureSchedule.finished())
            {
                capture = m_captureSchedule.step(captureSceneReady(), static_cast<float>(now));
                if (capture.timedOut)
                {
                    DE_LOG_ERROR(LogCategory::Render, "Frame capture: the scene was not ready after {:.0f} s; quitting",
                                 FrameCaptureSchedule::kReadyTimeoutSeconds);
                    finishCapture(false);
                    break;
                }
                m_captureActive = m_captureSchedule.armed();
            }
            // A fixed step makes frame N land on the same simulation time on every run.
            if (m_captureActive)
                dt = 1.0f / 60.0f;

            // CPU time stops before Present so a vsync wait is not counted as CPU work.
            // frameDt is the real interval, including the previous Present.
            profileFrameBegin();
            m_debug.perf().beginFrame();

            double t0 = m_window.getTime();
            m_network.poll(m_world, dt);
            m_debug.perf().add(PerfSlot::NetPoll, static_cast<float>(m_window.getTime() - t0));

            t0 = m_window.getTime();
            m_debug.poll(dt);
            m_debug.perf().add(PerfSlot::DebugFlush, static_cast<float>(m_window.getTime() - t0));

            t0 = m_window.getTime();
            {
                CpuScope ecs("ECS Update", ProfileColor::EcsUpdate);
                // Clamped dt, the same value onUpdate receives. Not the profiler frameDt.
                m_frameTimers.tick(static_cast<double>(dt));
                onUpdate(dt);
                // -capture-stay keeps the shot's pinned view after the shot (for a PIX capture of the same frame).
                if (capture.applyPreset || (m_captureActive && m_captureSchedule.finished()))
                    applyCapturePreset(m_capturePreset, capture.firstFrame);
            }
            m_debug.perf().add(PerfSlot::Update, static_cast<float>(m_window.getTime() - t0));

            t0 = m_window.getTime();
            m_audio.tick();
            m_debug.perf().add(PerfSlot::Audio, static_cast<float>(m_window.getTime() - t0));

            t0 = m_window.getTime();
            m_network.flush(m_world, dt);
            m_debug.perf().add(PerfSlot::NetFlush, static_cast<float>(m_window.getTime() - t0));

            if (capture.shoot)
                m_renderer.requestBackBufferCapture(m_captureDir / (captureFileStem(m_config.hostId ? m_config.hostId : "app", m_capturePreset.name) + ".png"));

            t0 = m_window.getTime();
            onRender();
            m_debug.perf().add(PerfSlot::Render, static_cast<float>(m_window.getTime() - t0));
            profileFrameEnd(frameDt);

            if (!m_running)
                break;

            t0 = m_window.getTime();
            const PresentStatus presented = m_renderer.presentStatus();
            if (presented != PresentStatus::Ok)
            {
                failPresent(presented);
                break;
            }
            m_debug.perf().add(PerfSlot::Present, static_cast<float>(m_window.getTime() - t0));

            const DebugFrameStats fs{m_renderer.stats().drawCalls, m_renderer.stats().triangles};
            const float rtt = (m_network.role() == NetRole::Idle) ? 0.0f : m_network.rttMs(m_network.localClientId());
            m_debug.perf().endFrame(dt, fs, m_network.packetsIn(), m_network.packetsOut(), rtt);
            m_debug.flush(&m_world, fs, m_network.packetsIn(), m_network.packetsOut(), rtt, dt);

            if (capture.record)
            {
                // GPU columns are the newest resolved frame, one or two frames behind this one.
                const ProfileSnapshot& snap = profileSnapshot();
                CaptureFrameSample     sample;
                sample.frameMs   = snap.frameMs;
                sample.cpuMs     = snap.cpuMs;
                sample.gpuMs     = snap.gpuMs;
                sample.gpuValid  = snap.gpuValid;
                sample.drawCalls = m_renderer.stats().drawCalls;
                sample.triangles = m_renderer.stats().triangles;
                sample.ranges.reserve(snap.rangeCount);
                for (uint32_t i = 0; i < snap.rangeCount && i < kProfileMaxRanges; ++i)
                    sample.ranges.push_back(CaptureRangeSample{ snap.ranges[i].name, snap.ranges[i].depth, snap.ranges[i].cpuMs, snap.ranges[i].gpuMs });
                m_captureTimings.add(sample);
            }
            if (capture.shoot)
            {
                finishCapture(m_renderer.takeBackBufferCaptureResult());
                if (m_config.capture.stay)
                    DE_LOG_INFO(LogCategory::Render, "Frame capture: -capture-stay, holding the pinned view until the window is closed");
                else
                {
                    m_captureActive = false;
                    m_running       = false;
                }
            }
        }

        // Workers may hold pointers into the host's members. Join them while those members still exist.
        m_jobs.shutdown();
        onShutdown();
    }

    bool Application::createSceneTargets()
    {
        if (m_renderer.createSceneTargets())
        {
            // A graphics part submit (async compute) needs this slot's shadow list closed first.
            m_renderer.setRenderJoin(
                [](void* user)
                {
                    Application& app = *static_cast<Application*>(user);
                    return frameJoinRender(app.m_jobs, app.m_renderer.frameIndex());
                },
                this);
            return true;
        }
        DE_LOG_FATAL(LogCategory::Render, "Required 3D scene targets could not be created; quitting");
        MessageBoxW(nullptr, L"DarkEngine6 could not create the required 3D scene targets.\nSee DarkEngine6.log for details.",
                    L"DarkEngine6 - renderer initialization failed", MB_OK | MB_ICONERROR);
        m_exitCode = 1;
        requestQuit();
        return false;
    }

    bool Application::loadCapturePreset()
    {
        const FrameCaptureArgs& args = m_config.capture;
        const char*             host = m_config.hostId ? m_config.hostId : "app";
        std::filesystem::path   file;
        for (const std::filesystem::path& root : contentRootCandidates())
        {
            std::error_code ec;
            const std::filesystem::path candidate = root / "perf" / "capture_cameras.json";
            if (std::filesystem::is_regular_file(candidate, ec) && !ec)
            {
                file = candidate;
                break;
            }
        }
        if (file.empty())
        {
            DE_LOG_FATAL(LogCategory::Render, "Frame capture: content/perf/capture_cameras.json was not found");
            return false;
        }
        std::ifstream in(file, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<CapturePreset> presets;
        std::string                error;
        if (!in.good() && !in.eof())
        {
            DE_LOG_FATAL(LogCategory::Render, "Frame capture: cannot read '{}'", pathUtf8(file));
            return false;
        }
        if (!parseCapturePresets(text, presets, &error))
        {
            DE_LOG_FATAL(LogCategory::Render, "Frame capture: '{}': {}", pathUtf8(file), error);
            return false;
        }
        const CapturePreset* preset = findCapturePreset(presets, args.camera, host);
        if (!preset)
        {
            std::string names;
            for (const CapturePreset& p : presets)
            {
                if (!p.host.empty() && p.host != host)
                    continue;
                if (!names.empty())
                    names += ", ";
                names += p.name;
            }
            DE_LOG_FATAL(LogCategory::Render, "Frame capture: no camera preset '{}' for host '{}'. Presets for this host: {}", args.camera, host,
                         names.empty() ? std::string("(none)") : names);
            return false;
        }
        m_capturePreset = *preset;

        std::error_code ec;
        m_captureDir = args.outDir.empty() ? std::filesystem::current_path(ec) / "captures" : std::filesystem::path(args.outDir);
        std::filesystem::create_directories(m_captureDir, ec);
        if (ec)
        {
            DE_LOG_FATAL(LogCategory::Render, "Frame capture: cannot create '{}' ({})", pathUtf8(m_captureDir), ec.message());
            return false;
        }
        m_captureSchedule.configure(args.frame, args.averageCount);
        m_captureTimings.clear();
        DE_LOG_INFO(LogCategory::Render, "Frame capture: {} preset '{}', shot at ready frame {}, timings over frames {}..{}, output '{}'", host,
                    m_capturePreset.name, args.frame, m_captureSchedule.firstRecordedFrame(), args.frame - 1, pathUtf8(m_captureDir));
        return true;
    }

    void Application::finishCapture(bool shotOk)
    {
        const char*       host = m_config.hostId ? m_config.hostId : "app";
        const std::string stem = captureFileStem(host, m_capturePreset.name);

        CaptureReportInfo info;
        info.host           = host;
        info.preset         = m_capturePreset.name;
        info.png            = shotOk ? stem + ".png" : std::string{};
        info.shotOk         = shotOk;
        info.passSequenceFailures = capturePassSequenceFailures();
#if defined(_DEBUG)
        info.build = "Debug";
#else
        info.build = "Release";
#endif
        info.version        = kEngineVersion;
        info.git            = kEngineGit;
        info.shaderCompiler = "FXC";
        info.frame          = m_config.capture.frame;
        info.width          = m_renderer.width();
        info.height         = m_renderer.height();
        info.vsync          = m_config.vsync;

        const std::filesystem::path report = m_captureDir / (stem + ".json");
        std::ofstream               out(report, std::ios::binary | std::ios::trunc);
        if (out)
            out << captureReportJson(info, m_captureTimings) << '\n';
        if (!out)
        {
            DE_LOG_ERROR(LogCategory::Render, "Frame capture: cannot write '{}'", pathUtf8(report));
            return;
        }
        const CaptureStat gpu = m_captureTimings.gpuStat();
        const CaptureStat cpu = m_captureTimings.cpuStat();
        DE_LOG_INFO(LogCategory::Render, "Frame capture: {} '{}' {} — GPU {:.3f} ms, CPU {:.3f} ms (mean of {} frames) → {}", host, m_capturePreset.name,
                    shotOk ? "shot" : "NO SHOT", gpu.mean, cpu.mean, m_captureTimings.frames(), pathUtf8(report));
    }

    void Application::releaseUnreferencedAssets()
    {
        const size_t assetsBefore = m_assets.assetCount();
        uint32_t gpuTextures = 0;
        uint32_t gpuMaterials = 0;
        uint32_t gpuModels = 0;
        if (m_renderer.isValid())
        {
            const GpuResourceCache::Stats before = m_renderer.gpuResources().stats();
            gpuTextures  = before.textures;
            gpuMaterials = before.materials;
            gpuModels    = before.models;
        }

        // Stop before GC so a voice's slot ref is not the only thing keeping a
        // finished level's clips. Buffers XAudio2 has not ended stay in ClipKeep.
        m_audio.stopClipVoices();
        m_audio.tick();
        m_assets.collectGarbage();
        if (m_renderer.isValid())
            m_renderer.gpuResources().collectUnused();

        const size_t assetsAfter = m_assets.assetCount();
        uint32_t textures = 0;
        uint32_t materials = 0;
        uint32_t models = 0;
        if (m_renderer.isValid())
        {
            const GpuResourceCache::Stats after = m_renderer.gpuResources().stats();
            textures  = gpuTextures > after.textures ? gpuTextures - after.textures : 0;
            materials = gpuMaterials > after.materials ? gpuMaterials - after.materials : 0;
            models    = gpuModels > after.models ? gpuModels - after.models : 0;
        }
        const size_t assetsFreed = assetsBefore > assetsAfter ? assetsBefore - assetsAfter : 0;
        if (assetsFreed == 0 && textures == 0 && materials == 0 && models == 0)
            return;
        DE_LOG_INFO("Scene release: {} asset(s), GPU textures {}, materials {}, models {} (GPU frees over the next frames)",
            assetsFreed, textures, materials, models);
    }

} // namespace Dark
