#include "Sandbox2DEditorApp.h"

#include "Core/Log.h"
#include "Core/Version.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR lpCmdLine, int)
{
    Dark::AppConfig cfg{};
    cfg.title        = "DarkEngine6 Sandbox2D Editor";
    cfg.width        = 2560;
    cfg.height       = 1600;
    cfg.vsync        = true;
    cfg.netSceneMode = 1;
    // loadLoadingScreenConfig reads loading/<hostId>.json. There is no sandbox2deditor file.
    cfg.hostId       = "sandbox2d";
    cfg.hostName     = "Sandbox2DEditor";
    cfg.hostVersion  = Dark::kEngineVersion;
    cfg.showSplash   = true;
    cfg.showMainMenu = false;
    Dark::parseNetCommandLine(lpCmdLine, cfg);
    Dark::parseAppCommandLine(lpCmdLine, cfg);

    Sandbox2DEditorApp app{ cfg };
    if (!app.initOk())
    {
        DE_LOG_FATAL("Failed to start");
        return 1;
    }
    app.run();
    return app.exitCode();
}
