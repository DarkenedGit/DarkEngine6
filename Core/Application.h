#pragma once
#include "Core/Log.h"
#include "Core/FrameCapture.h"
#include "Core/JobSystem.h"
#include "Core/TimerQueue.h"
#include "Core/Window.h"
#include "ECS/World.h"
#include "Assets/AssetManager.h"
#include "Core/AssetPinTable.h"
#include "Audio/AudioSystem.h"
#include "Network/NetworkSystem.h"
#include "Debug/DebugServer.h"
#include "Render/Renderer.h"
#include "Media/LoadingScreen.h"
#include "Input/Input.h"

#include <filesystem>
#include <string>
#include <vector>

namespace Dark
{
    struct AppConfig
    {
        const char* title  = "DarkEngine6";
        uint32_t    width  = 2560;
        uint32_t    height = 1600;
        bool        vsync  = true;

        bool     netHost      = false;
        uint16_t netHostPort  = kNetDefaultPort;
        Address  netJoin{};          // ipv4==0 && port==0 → do not join
        uint8_t  netSceneMode = 0;   // 0 = 3D, 1 = 2D; apps may override

        bool     debugListen     = false;
        bool     debugAllowLan   = false; // -debug-lan: listen on every interface, token required
        uint16_t debugListenPort = kDebugDefaultPort;

        bool        showSplash    = false;
        bool        showMainMenu  = false; // host opt-in: scene picker after splash
        const char* hostId        = "app";
        const char* hostName      = nullptr;
        const char* hostVersion   = nullptr;
        const char* loadingConfig = nullptr;
        bool        cliNoSplash   = false; // -no-splash
        bool        cliSplash     = false; // -splash
        bool        cliNoMenu     = false; // -no-menu (skip picker, load default scene)
        bool        cliMenu       = false; // -menu (force picker)
        bool        debugLevelJump    = false; // Sandbox opt-in: right-side scene list on the front menu
        bool        cliDebugLevels    = false; // -debug-levels (force that list)
        bool        cliNoDebugLevels  = false; // -no-debug-levels (hide that list)
        // Off keeps loadSceneFromJson on the caller and does not start the scheduler.
        bool        asyncSceneLoad = true;
        // -scene:<file> (Sandbox and Editor open it at startup). Empty = the host default.
        std::string cliScene;
        // -mods-nearby: also scan cwd/mods and the parent-of-exe walks.
        bool cliModsNearby = false;
        // -mods:<dir> (repeatable). Extra mods/ folders to scan after the user folder and exe/mods.
        std::vector<std::filesystem::path> cliModDirs;
        // -capture-frame N -camera <preset> ... (Core/FrameCapture.h). Turns the splash and the menu off.
        FrameCaptureArgs capture{};
    };

    bool parseNetCommandLine(const char* lpCmdLine, AppConfig& cfg);
    bool parseAppCommandLine(const char* lpCmdLine, AppConfig& cfg);
    bool shouldShowSplash(const AppConfig& cfg, bool jsonEnabled);
    bool shouldShowMainMenu(const AppConfig& cfg);
    bool shouldShowDebugLevelJump(const AppConfig& cfg);

    class Application
    {
    public:
        explicit Application(const AppConfig& cfg = {});
        virtual ~Application();

        bool initOk() const { return m_window.nativeHandle() != nullptr && m_renderer.isValid(); }
        void run();
        // Process exit code for main/WinMain. Non-zero after a fatal init error such as createSceneTargets().
        int exitCode() const { return m_exitCode; }

        // Scene change, after the old entities, pins, and terrain are gone and
        // before the next scene interns replacements. Stops one-shot voices, then
        // drops interned assets nothing else references. GPU copies of those assets
        // stay alive for a few frames so the in-flight draw can finish.
        // A clip XAudio2 is still mixing stays interned until a later release.
        void releaseUnreferencedAssets();
        // After a content reload: drop mounts and remount current overlays, then content roots.
        void remountAssetRoots();
        void requestQuit() { m_running = false; }
        // Required 3D scene targets. Logs, shows an error and quits with exitCode() 1 if allocation fails; no fallback.
        bool createSceneTargets();

        bool pumpBootFrame();
        bool splashActive() const { return m_splashActive; }
        const AppConfig& config() const { return m_config; }

        virtual void onInit() {}
        virtual void onUpdate(float dt) {}
        virtual void onRender() {}
        virtual void onShutdown() {}
        // Once, after Present fails and before the loop exits. deviceRemoved distinguishes a lost
        // device from any other Present failure. The default does not touch the GPU.
        virtual void onDeviceLost(bool deviceRemoved) { (void)deviceRemoved; }
        virtual void onSplashFinished() {}

        // Frame capture (-capture-frame). Frames are counted from the first frame this returns true.
        virtual bool captureSceneReady() const { return true; }
        // Every frame of a capture, after onUpdate and before onRender. Pin the camera and any
        // per-preset state here so input and simulation cannot move it. firstFrame resets history.
        virtual void applyCapturePreset(const CapturePreset& preset, bool firstFrame)
        {
            (void)preset;
            (void)firstFrame;
        }
        // Frames whose compiled pass order failed the host's feature list, or whose frame graph did not
        // compile (Render/FrameFeatures.h).
        // The report marks the baseline invalid when this is nonzero.
        virtual uint32_t capturePassSequenceFailures() const { return 0; }
        // Hosts hide HUD and tool panels while this is true so the PNG is the 3D frame only.
        bool frameCaptureActive() const { return m_captureActive; }

        World&         world()    { return m_world; }
        AssetManager&  assets()   { return m_assets; }
        AssetPinTable&       pins() { return m_pins; }
        const AssetPinTable& pins() const { return m_pins; }
        Audio::AudioSystem&   audio()    { return m_audio; }
        NetworkSystem& network()  { return m_network; }
        DebugServer&   debug()    { return m_debug; }
        Renderer&      renderer() { return m_renderer; }
        Input&         input()    { return m_input; }
        const Input&   input() const { return m_input; }
        Window&        window()   { return m_window; }
        JobSystem&            jobs() { return m_jobs; }
        TimerQueue&           frameTimers() { return m_frameTimers; }
        const TimerQueue&     frameTimers() const { return m_frameTimers; }

    private:
        void applyNetConfig();
        void applyDebugConfig();
        void mountDefaultContentRoots();
        bool shouldShowSplash() const;
        bool pumpSplashFrame();
        void presentClearOnly();
        void failPresent(PresentStatus status);
        void runFadeLoop();
        bool skipPressed() const;
        LoadingDrawState makeDrawState() const;
        bool loadCapturePreset();
        void finishCapture(bool shotOk);

        LogSession m_logSession;

    protected:
        Window        m_window;
        Input         m_input;
        World         m_world;
        AssetManager  m_assets;
        AssetPinTable m_pins; // after assets: extra refs drop before AssetManager
        Renderer      m_renderer;
        Audio::AudioSystem m_audio;
        NetworkSystem m_network; // after audio: sockets destroyed before HWND
        DebugServer   m_debug;   // after network: debug TCP dies before game sockets / HWND

    private:
        JobSystem     m_jobs;
        TimerQueue    m_frameTimers;
        LoadingScreen m_loading;
        AppConfig     m_config;
        bool          m_running        = true;
        int           m_exitCode       = 0;
        bool          m_bootPresenting = false;
        bool          m_splashActive   = false;
        float         m_bootFade       = 1.0f;

        FrameCaptureSchedule     m_captureSchedule;
        CaptureTimingAccumulator m_captureTimings;
        CapturePreset            m_capturePreset;
        std::filesystem::path    m_captureDir;
        bool                     m_captureActive = false;
    };

} // namespace Dark
