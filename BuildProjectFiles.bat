@echo off
setlocal EnableExtensions EnableDelayedExpansion

rem Configure DarkEngine6 with whatever Visual Studio 2026 edition is installed
rem (Community, Professional, Enterprise, or Build Tools). A previous CMake cache
rem may pin CMAKE_GENERATOR_INSTANCE to a different edition path; if that install
rem is missing or is not the VS 2026 found on this machine, rebuild the cache.

set "ROOT=%~dp0"
set "BUILD_DIR=%ROOT%build"
set "CACHE=%BUILD_DIR%\CMakeCache.txt"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSINSTALL_FILE=%TEMP%\de6-vsinstall-%RANDOM%.txt"

if not exist "%VSWHERE%" (
    echo ERROR: vswhere.exe was not found. Install Visual Studio 2026 with the C++ workload.
    exit /b 1
)

"%VSWHERE%" -latest -products * -version "[18.0,19.0)" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%VSINSTALL_FILE%"
set "VSINSTALL="
if exist "%VSINSTALL_FILE%" (
    set /p VSINSTALL=<"%VSINSTALL_FILE%"
    del /q "%VSINSTALL_FILE%" >nul 2>&1
)

if not defined VSINSTALL (
    echo ERROR: Visual Studio 2026 with MSVC C++ tools was not found.
    echo Install Community, Professional, Enterprise, or Build Tools.
    exit /b 1
)

echo Using Visual Studio 2026: %VSINSTALL%

if exist "%CACHE%" (
    set "CACHED_INSTANCE="
    for /f "tokens=1,* delims==" %%A in ('findstr /B /C:"CMAKE_GENERATOR_INSTANCE:INTERNAL=" "%CACHE%"') do (
        set "CACHED_INSTANCE=%%B"
    )
    if defined CACHED_INSTANCE (
        set "CACHED_NORM=!CACHED_INSTANCE:/=\!"
        if /I not "!CACHED_NORM!"=="%VSINSTALL%" (
            echo Cached Visual Studio instance does not match this machine:
            echo   cache: !CACHED_INSTANCE!
            echo   found: %VSINSTALL%
            echo Removing stale build\ directory...
            rmdir /s /q "%BUILD_DIR%"
            if exist "%CACHE%" (
                echo ERROR: failed to remove the stale CMake cache. Close Visual Studio or other tools using build\.
                exit /b 1
            )
            if exist "%BUILD_DIR%" (
                echo NOTE: some files in build\ are still locked, likely by Visual Studio. Continuing with a fresh CMake cache.
            )
        )
    )
)

cmake -S "%ROOT%." -B "%BUILD_DIR%" -G "Visual Studio 18 2026" -A x64 -DCMAKE_GENERATOR_INSTANCE="%VSINSTALL%"
exit /b %ERRORLEVEL%
