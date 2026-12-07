# Platform layer (DE6-167)

Status: plan. No code in this change. Written against `main` at `7c6411a3`.

## Problem

Foundation and gameplay code calls Win32 directly, often with no `_WIN32` guard and no POSIX counterpart, and
one AI header pulls in D3D12. None of this affects the shipping Windows build or Proton. It blocks:

- a headless server, or native tools, on Linux;
- running more of the unit tests on Linux CI. The Linux test runner (`scripts/linux-tests/run.sh`) already
  skips anything that touches these files.

## Goal and non-goals

Goal: the engine's portable modules (Core, Save, Network, AI, Physics, Gameplay, Scene and Input state) compile without
`windows.h`. They reach the OS through a small `Platform/` module that has a Win32 implementation and a
POSIX implementation.

Not goals:

- A Linux renderer, audio or video backend. Render (D3D12), Audio (XAudio2) and Media (Media Foundation) stay
  Windows backends behind their own module interfaces.
- A Linux window or editor.
- Changing file formats or save locations on Windows.
- A new STATIC library. First-party library count is already 10 and must stay at 10.

## What calls the OS today

| Area | File | OS use |
|---|---|---|
| Random | `Core/SecureRandom.cpp` | `BCryptGenRandom` |
| Crypto | `Core/Hmac.cpp` | `BCryptHash` (HMAC-SHA256) |
| Files | `Core/AtomicFile.cpp` | `CreateFileW`, `FlushFileBuffers`, `MoveFileExW` |
| Files | `Save/AtomicFile.cpp` | `CreateFileW`, `GetFileSizeEx` (reparse-point and size checks over Core's writer) |
| Paths | `Core/Paths.cpp` | `GetModuleFileNameW`, `GetEnvironmentVariableW` |
| Paths | `Core/PathText.cpp` | `MultiByteToWideChar` / `WideCharToMultiByte` (ACP) in `pathFromText` and `pathLegacyText` |
| Paths | `Save/SavePaths.cpp` | `SHGetKnownFolderPath(FOLDERID_LocalAppData)` |
| Threads | `Core/JobSystem.cpp` | `CoInitializeEx` on the IO thread |
| Threads | `Terrain/WorldEngineMap.cpp` | `CoInitializeEx` plus WIC image decode |
| Images | `Assets/Image.cpp` | WIC decode (COM), including its own `CoInitializeEx` |
| Time | `Save/SaveSystem.cpp` | `GetSystemTime` in the file-local `utcNow()` used for `savedAtUtc` |
| Time | `Save/SavePaths.cpp` | `GetSystemTime` in `makeSaveName` (UTC stamp in the save file name) |
| Process | `Core/Log.cpp` | `OutputDebugStringA`, `IsDebuggerPresent`, `MessageBoxW`, `GetEnvironmentVariableA` (`DE_NO_ASSERT_DIALOG`), `MultiByteToWideChar` in `widenUtf8` (only to feed the box), and `TerminateProcess` in `assertFailed` |
| Process | `Core/Json.cpp` | `TerminateProcess` in `jsonThrow` (already under `_WIN32`; POSIX uses `std::abort`) |
| Process | `Core/Application.cpp` | `MessageBoxW` |
| Process | `Debug/DebugServer.cpp` | `GetProcessMemoryInfo` |
| Input | `Input/Input.cpp` | `MapVirtualKeyW`, XInput |
| Sockets | `Network/NetSockets.cpp`, `Network/TcpSocket.cpp`, `Network/UdpSocket.cpp` | Winsock (`NetSockets` already wraps start-up) |
| GPU in AI | `AI/WalkabilityDebug.h` and `.cpp` | D3D12 root signature, PSO and buffers |

Windows-only by design, out of scope: `Render/*`, `Core/Window.cpp`, `Audio/AudioSystem.cpp`, `Media/Movie*.cpp`,
`Assets/Image.cpp` (WIC), `EditorUi/EditorFileDialog.cpp`, `Editor/EditorTerrain.cpp` and `Editor/EditorModel.cpp` (shell dialogs), and
the app `main.cpp` files.

## Design

### Module

`Platform/` sits below Core in the layering. Its sources compile into `DarkFoundation`. Do not add a
`DarkPlatform` (or other) STATIC library: the first-party count is already 10 (`DarkFoundation`,
`DarkAssets`, `DarkRender`, `DarkNet`, `DarkGameplay`, `DarkEngine`, `SandboxGame`, `Sandbox2DGame`,
`DarkEditorCore`, `DarkEditor`).

- Its headers include only the standard library. No `windows.h`, no engine headers.
- Its implementations live in `Platform/Win32/*.cpp` and `Platform/Posix/*.cpp`. CMake adds the public
  headers and exactly one of those two implementation sets to `DE_FOUNDATION_SOURCES`. `DarkFoundation`
  already links `bcrypt` and `ole32`.
- Functions return a result or an error value. They do not log. Callers in Core log with context, so
  `Platform` needs no `Core/Log` dependency.

| Header | Provides |
|---|---|
| `Platform/Random.h` | `bool secureRandomBytes(void*, size_t)` (Win32: BCrypt; POSIX: `getrandom`, then `/dev/urandom`) |
| `Platform/Crypto.h` | `bool hmacSha256(key, data, out[32])` (Win32: BCrypt; POSIX: in-tree SHA-256) |
| `Platform/File.h` | write-flush-replace for one file, file size, `isReparsePoint`, open for read by path |
| `Platform/Paths.h` | executable path, environment variable (UTF-8), per-user data folder, and ACP encode/decode for legacy path text (`Core/PathText`) |
| `Platform/Thread.h` | `ThreadInitScope` (Win32: COM MTA for the thread's lifetime; POSIX: nothing), thread name |
| `Platform/Time.h` | UTC wall clock as year, month, day, hour, minute and second |
| `Platform/Process.h` | debugger present, debugger output, fatal message box, resident memory bytes, and a no-return process exit (Win32: `TerminateProcess`, so the CRT assert dialog stays suppressed; POSIX: `abort` / `_Exit`) |
| `Platform/Socket.h` | today's `Network/NetSockets` interface, moved, with a POSIX implementation |

Core keeps its public APIs (`Dark::secureRandomBytes`, `Dark::writeFileAtomic`, `Dark::Paths::*`) and
forwards to `Platform`, so callers do not change.

Text across the boundary is UTF-8 in `std::string`, or `std::filesystem::path`. On Windows, the Win32 side
converts to UTF-16 and calls the `W` functions. ACP conversion is only for reading and writing the
legacy narrow path text an older build stored.

### Rule

The layer check (`scripts/check-layering.ps1`) gains a rule: OS headers may be included only from an
allow-list. The OS headers are `windows.h`, `bcrypt.h`, `objbase.h`, `shlobj.h`, `psapi.h`, `xinput.h`,
`winsock2.h`, `ws2tcpip.h` and `wincodec.h`. The allow-list is:

- `Platform/Win32/**`
- `Render/**`
- `Core/Window.cpp`
- `Audio/**`
- `Media/**`
- `Assets/Image.cpp` and `Terrain/WorldEngineMap.cpp` (WIC)
- `EditorUi/EditorFileDialog.cpp`
- `Editor/**`
- `*/main.cpp`
- `UnitTests/**`

Existing hits go in `scripts/layering/layering-baseline.txt` and come out as each stage lands.

### WalkabilityDebug

Move `AI/WalkabilityDebug.h` and `.cpp` to `Render/WalkabilityDebug.h` and `.cpp`:

- They own a D3D12 root signature, PSO and buffers, and draw through `Renderer`, which is Render's job.
- `Debug/` is the debug server and protocol, and has no GPU code.

`AI/DebugColorMesh.h` (plain vertex and mesh types; header-only, `<cstdint>` and `<vector>`) and
`AI/WalkabilityMesh.*` (CPU mesh from a bake) stay in AI. They have no GPU dependency.

The change:

- `git mv` both files.
- Update the includes in `Sandbox/SandboxFrame.h` and `Editor/EditorApp.h`.
- The `Render/*` row in `scripts/layering/classification.csv` already covers the new path; add a
  `Render/WalkabilityDebug.*` row only if it does not.
- The existing `Render/` glob compiles the files into `DarkRender`.
- `Render/WalkabilityDebug` may include `AI/DebugColorMesh.h` only. `DarkRender` must not link the
  `DarkEngine` umbrella (`DarkRender` public-links only `DarkFoundation` and `DarkAssets`; a
  DarkRender→DarkEngine link would cycle).

The namespace stays `Dark`. The class name stays `WalkabilityDebug`.

## Stages

Each stage is one PR and leaves Windows behaviour unchanged. Every stage also runs the MSVC Debug and
Release builds (`/W4 /WX`), `UnitTests`, and `scripts/check-layering.ps1`.

### Stage 0: layer rule, baseline only

- **Steps:**
  - Add the OS-header rule and allow-list to `check-layering.ps1`.
  - Record the current hits in `scripts/layering/layering-baseline.txt`.
- **Risks:**
  - An allow-list that is too wide hides new hits. Keep it at directories that are Windows backends by
    design.
- **Windows checks:**
  - `check-layering.ps1` passes on a clean tree.
  - Adding `#include <windows.h>` to `AI/Brain.cpp` fails it.

### Stage 1: move WalkabilityDebug to Render

- **Steps:** as in the WalkabilityDebug section above. No code changes beyond the include paths.
- **Risks:**
  - Include churn in `Editor/EditorApp.h`, which DE6-164 (on hold) will also touch. Land this first, or rebase
    that work on it.
- **Windows checks:**
  - Sandbox and Editor build.
  - Toggle the walkability overlay in both. It draws the same mesh, colours and depth behaviour as before.
  - No new D3D12 debug-layer messages.

### Stage 2: Platform skeleton, random and HMAC

- **Steps:**
  - Create `Platform/` with `Random` and `Crypto`, compiled into `DarkFoundation` (no new library).
  - Point `Core/SecureRandom.cpp` and `Core/Hmac.cpp` at them.
  - Write the POSIX implementations: `getrandom(2)`, then `/dev/urandom` on `EINTR` or `ENOSYS`; SHA-256 and
    HMAC-SHA256 in-tree.
  - Add the POSIX set to the Linux test runner.
- **Risks:**
  - Hand-written SHA-256 can be subtly wrong. Test it against the FIPS 180-4 and RFC 4231 vectors, and against
    BCrypt on Windows in the same test.
  - The network connection cookie (`Network/NetworkSystemDispatch.cpp`) is an HMAC. A mismatch refuses
    every join.
- **Windows checks:**
  - `HmacTests` and `UUIDTests` pass (`UUID` construction uses `secureRandomBytes`; there is no separate
    SecureRandom test file).
  - Host and join a LAN session (connection cookie).
  - VisualDebugger connects to Sandbox (its token comes from `secureRandomBytes`).

### Stage 3: files and paths

- **Steps:**
  - Move write-flush-replace (`CreateFileW`, `FlushFileBuffers`, `MoveFileExW(REPLACE_EXISTING |
    WRITE_THROUGH)`) and the size and reparse checks into `Platform/File`.
  - `Core/AtomicFile` and `Save/AtomicFile` keep their policy (Save refuses every reparse point) and call it.
  - Move `Paths` (executable directory, environment) and the LocalAppData lookup in `Save/SavePaths.cpp` to
    `Platform/Paths`. `makeSaveName`'s clock stays until stage 4.
  - Point `Core/PathText` (`pathFromText`, `pathLegacyText`) at Platform ACP encode/decode, so that file no
    longer includes `windows.h`.
  - POSIX: `open`, `fsync` the file, `rename`, then `fsync` the directory. `XDG_DATA_HOME` or
    `~/.local/share` for user data.
- **Risks:**
  - Save location: the Win32 implementation must return exactly the same folder
    (`%LOCALAPPDATA%\DarkEngine6\Saves`). Otherwise players lose saves.
  - Replace semantics: `MoveFileExW` and `rename` differ when the target is open (Windows sharing
    violations) or is a directory.
  - Non-ASCII paths: everything stays `std::filesystem::path` and `W` calls.
- **Windows checks:**
  - Quick save and load.
  - Manual save, quit, relaunch and load: same folder as before the change.
  - Editor scene save into a folder with a non-ASCII name, such as `C:\Users\Test\Données\関\`.
  - Saves are still found when the profile folder is redirected (for example to OneDrive).
  - Kill the process during a save. The file is either the old or the new one, never torn.
  - `AtomicFileTests` pass, and path-text tests still accept UTF-8 and legacy ANSI keys.

### Stage 4: threads and time

- **Steps:**
  - Replace the `CoInitializeEx` blocks in `Core/JobSystem.cpp` and `Terrain/WorldEngineMap.cpp` with
    `Platform::ThreadInitScope`. `Assets/Image.cpp` keeps its own COM init: WIC stays a Windows-only
    backend.
  - Replace `GetSystemTime` at both call sites with `Platform::utcNow()` (or `std::chrono::utc_clock`,
    where every target compiler supports it): the file-local `utcNow()` in `Save/SaveSystem.cpp` (the
    `savedAtUtc` stamp) and `makeSaveName` in `Save/SavePaths.cpp` (the UTC timestamp in the save file
    name). After this stage, `Save/SavePaths.cpp` includes no `windows.h`.
  - Thread names through `Platform/Thread`.
- **Risks:**
  - WIC (WorldEngine map textures) and Media Foundation need COM on the calling thread. A missed scope shows up
    as failed decodes on job threads, not as a crash.
  - Keep the `RPC_E_CHANGED_MODE` handling, so a thread that is already in an STA is not uninitialized.
- **Windows checks:**
  - Load a scene with a WorldEngine map whose textures decode on the IO thread.
  - Play a movie.
  - The save list shows the same timestamps as before, and a new save file name still uses a UTC
    `YYYY-MM-DD_HH-MM-SS` stamp.
  - Thread names show in the Visual Studio Threads window and in PIX.

### Stage 5: process and diagnostics

- **Steps:**
  - Move `OutputDebugStringA`, `IsDebuggerPresent`, `MessageBoxW`, `GetProcessMemoryInfo`, and the no-return
    exit into `Platform/Process`. Win32 exit is `TerminateProcess` (the CRT assert dialog stays suppressed);
    POSIX is the existing `abort` / `_Exit` path.
  - Point `Core/Log.cpp` (`assertFailed` and log output), `Core/Json.cpp` (`jsonThrow`),
    `Core/Application.cpp`, and `Debug/DebugServer.cpp` at it.
  - The Win32 message-box implementation owns the UTF-8 to UTF-16 conversion that `Log.cpp` `widenUtf8`
    does today; that helper exists only to feed `MessageBoxW`.
  - `assertFailed` reads `DE_NO_ASSERT_DIALOG` through `Platform/Paths` (moved in stage 3). The exit still
    runs when the box is skipped (that variable is set, or the caller is a bound worker thread).
  - POSIX implementations:
    - debugger present: `TracerPid` in `/proc/self/status`;
    - debugger output: stderr;
    - fatal message box: stderr;
    - resident memory: `VmRSS` in `/proc/self/status`.
- **Risks:**
  - `Log` runs during start-up and fatal paths. The Platform calls must not allocate through engine
    allocators or log recursively.
- **Windows checks:**
  - Log lines appear in the Visual Studio Output window under the debugger.
  - A forced fatal error shows the message box, then exits with no CRT assert dialog.
  - An assertion or JSON throw with `DE_NO_ASSERT_DIALOG` set exits the same way, with no box and no CRT
    assert dialog.
  - The debug server's memory stat matches Task Manager's working set.

### Stage 6: input backend

- **Steps:**
  - Split `Input` into portable state (keys, actions, text, gamepad state) and a Win32 backend
    (`MapVirtualKeyW` left and right modifier mapping, XInput polling) in `Platform/Win32/Win32Input.cpp`, fed
    by `Core/Window`.
  - The POSIX build gets a null backend for the headless server.
- **Risks:**
  - Left and right Shift, Ctrl and Alt, and extended keys, regress easily.
  - XInput hot-plug.
  - Text input (`Input::onTextInput`) must still reach the editor and RmlUi as UTF-8.
- **Windows checks:**
  - Left and right Shift, Ctrl and Alt are distinct in the key-binding UI.
  - Numpad Enter and Enter are distinct.
  - Gamepad connect, disconnect and reconnect.
  - Non-ASCII, IME and emoji text in the editor and RmlUi fields.

### Stage 7: sockets

- **Steps:**
  - Move `Network/NetSockets` to `Platform/Socket`, and port `TcpSocket` and `UdpSocket` to it.
  - POSIX: BSD sockets, `EAGAIN` and `EWOULDBLOCK` for would-block, and `SO_REUSEADDR` off where Windows uses
    `SO_EXCLUSIVEADDRUSE`.
- **Risks:**
  - Error-code mapping (`WSAEWOULDBLOCK`, `WSAECONNRESET` on UDP).
  - The loopback-only bind for the debug server (#180) must keep `SO_EXCLUSIVEADDRUSE` on Windows.
- **Windows checks:**
  - Host and join over LAN and loopback.
  - Debug server with and without `-debug-lan`.
  - A second instance on the same port reports "in use" and does not share the port.
  - `UdpSocketTests` pass.

### Stage 8: Linux headless target (later)

- **Steps:**
  - A CMake preset that builds Core, Save, Network, AI, Physics, Gameplay and Scene with `Platform/Posix`,
    compiled into `DarkFoundation`, plus a server entry point. Do not add a library.
  - Move the Linux test runner onto it.
- **Windows checks:** none beyond the per-stage set. This stage adds a target and changes no Windows code.

## Order and dependencies

1. Stage 0.
2. Stage 1.
3. Stages 2 to 5, in any order, one at a time.
4. Stage 6.
5. Stage 7.
6. Stage 8.

Stage 1 is independent and is the cheapest win. Stage 3 has the most player-visible risk (save location), so
it gets the longest Windows check.

## Open questions

- **SHA-256 on POSIX: in-tree code or a dependency?**
  - Recommendation: in-tree, about 150 lines with the test vectors. The engine has no OpenSSL dependency today,
    and the only consumer is the network connection cookie.
- **Should `Input` move under `Platform`, or stay in Input with a backend interface?**
  - Recommendation: keep `Input` where it is and put only the Win32 translation in `Platform/Win32`.
- **Image decode (`Assets/Image.cpp`, `Terrain/WorldEngineMap.cpp`) uses WIC, which is Windows-only.**
  - Recommendation: leave it Windows-only. A headless server loads no textures. Revisit only if a Linux tool
    needs images.
