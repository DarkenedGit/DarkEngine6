#include "DebuggerApp.h"
#include "VisualDebugger/DebugJoinArgs.h"
#include "Core/Log.h"
#include "Core/Version.h"
#include "Network/NetTypes.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR lpCmdLine, int)
{
    Dark::AppConfig cfg{};
    cfg.title       = "DarkEngine6 Visual Debugger";
    cfg.width       = 1600;
    cfg.height      = 900;
    cfg.vsync       = true;
    cfg.hostId      = "debugger";
    cfg.hostName    = "Visual Debugger";
    cfg.hostVersion = Dark::kEngineVersion;
    cfg.showSplash  = false;
    Dark::parseAppCommandLine(lpCmdLine, cfg);

    const Dark::DebugJoinArgs join = Dark::parseDebugJoinArgs(lpCmdLine);
    if (!join.ok)
        DE_LOG_ERROR(Dark::LogCategory::Debug, "VisualDebugger: invalid -join address or -token");

    // A malformed -token after a valid -join must not auto-connect with an empty token.
    DebuggerApp app{cfg, join.ok ? join.address : Dark::Address{}, join.ok ? join.token : ""};
    if (!app.initOk())
    {
        DE_LOG_FATAL("Failed to start");
        return 1;
    }
    app.run();
    return app.exitCode();
}
