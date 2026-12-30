# DarkEngine6 — Agent / AI rules

These rules apply to **all** work under this repository (engine, Sandbox, Editor, UnitTests helpers you write). Follow them without being asked again.

## Editor and Sandbox are wrappers

The Editor and Sandbox are shells around DarkEngine. The engine owns the behavior. The apps start it, fill a host, and present it.

Anything both apps do is implemented once, in the engine, and called from both. That includes play, combat, dialogue, AI, physics, scene load, and scene-object setup. `PlaySession` and `DialogueController` are the pattern: a host struct of non-owning pointers, filled by the app, with copy and move deleted. The engine does not own the world.

When the same function, tick, query, load path, or rule shows up in `Sandbox/` and `Editor/`, move that body into the engine in the same change. Leave a call in each app. Do not add another copy, and do not leave the old copy beside the new one.

| Kind of code | Where it lives |
|--------------|----------------|
| Simulation and rules both apps run | Engine (`Play/`, `Scene/`, `Gameplay/`, and the other engine folders) |
| Window, input bindings, and that app's presented frame | The app |
| ImGui panels and HUD drawing | The exes. DarkEngine and UnitTests do not link Dear ImGui. A shared HUD is a header included only by the exes, as `Play/DialogueHud.h` is. The state it shows stays in the engine |
| Authoring: gizmos, inspectors, asset browsers, graph editors, file dialogs | `Editor/` |
| Sandbox demo content: the demo cube, the glTF demo, health packs placed at Sandbox boot | `Sandbox/SandboxDemo` |

Sandbox's shell is split. `SandboxApp` schedules the host. `SandboxDemo` owns demo content. `SandboxFrame` owns the 3D frame, and `SandboxApp::onRender` calls `render()`. `SandboxHud` owns the dev HUD. `DevToolsPanel.cpp` is gone. Each app owns one `SceneWorld` and one `PlaySession`. GPU pipelines stay on the frame that submits them. The README layout section is the file map.

Each app still submits its own render frame. Shared simulation is an input to that frame. Do not write a second simulation so the frames can differ.

Before finishing a task that touches either app, check the other app for the same behavior. One implementation.

## Error handling: no C++ exceptions

**Do not use C++ exceptions in DarkEngine, Sandbox, or Editor.**

### Forbidden in engine, Sandbox, and Editor code

- `try` / `catch` / `throw`
- `std::exception`, `std::runtime_error`, `std::invalid_argument`, or any exception type
- Designing APIs that “fail by throwing”
- Catch-all handlers in `main` / `WinMain` as the primary error path

`noexcept` on copy/move/assignment is **allowed** (it is not exception-based control flow).

### Required style instead

Prefer explicit, return-based failure:

| Situation | Prefer |
|-----------|--------|
| Operation can fail | `bool` return, or a small result/status type |
| Need a reason | out-param error string / enum, or log + `false` |
| D3D12 / Win32 HRESULT | check `FAILED(hr)`, log with `DE_LOG_ERROR(LogCategory::Render, ...)`, return `false` / abort init |
| Programmer bug | `DE_ASSERT` (debug break), not throw |
| Unrecoverable startup | log `DE_LOG_FATAL`, return non-zero from `WinMain` / skip frame / early `return` |

Examples:

```cpp
// Good
bool Renderer::initD3D12(Window& window)
{
    if (!window.nativeHandle())
    {
        DE_LOG_ERROR(LogCategory::Render, "Renderer: window has no HWND");
        return false;
    }
    // ...
    return true;
}

// Bad — do not write
throw std::runtime_error("Renderer: window has no HWND");
```

```cpp
// Good — Sandbox / WinMain
int WINAPI WinMain(...)
{
    DE::AppConfig cfg{};
    SandboxApp app{cfg};
    if (!app.initOk())  // or whatever success flag you use
    {
        DE_LOG_FATAL("Failed to start");
        return 1;
    }
    app.run();
    return 0;
}

// Bad — do not write
try { ... } catch (const std::exception& e) { ... }
```

### Formatting
- Prefer compact function signatures that fit on one line (see project `.clang-format`).

### Scope

| Area | Policy |
|------|--------|
| `AI/`, `Assets/`, `Audio/`, `Collision/`, `Core/`, `ECS/`, `Gameplay/`, `Geometry/`, `Math/`, `Network/`, `Render/`, `Shaders/`, `Play/`, `Sandbox/`, `Editor/`, `Weapons/` | **No exceptions** |
| `UnitTests/` | Prefer no exceptions in *our* test code; GoogleTest may use them internally — do not wrap production APIs in try/catch to “make tests work” |
| `build/_deps/` (GoogleTest, etc.) | Third-party; do not edit to remove exceptions |

### When refactoring existing code

If you touch a function that currently `throw`s, convert it to return-based errors in the same change when practical. Do not introduce **new** throws or try/catch blocks.

### Code review self-check (before finishing a task)

Search your diff for: `\btry\b`, `\bcatch\b`, `\bthrow\b`, `std::runtime_error`, `std::exception`.  
If any appear under engine, Sandbox, or Editor paths, remove them.

## Includes follow the types

When a refactor moves or deletes a member, a method, or a nested type, check that class header's `#include`s in the same change. Remove an include when the header no longer names a type from it: no base, member, parameter, or return type.

A by-value member needs the complete type. A pointer or reference needs the type declared. Keep the header that defines the type the class still names. An umbrella header that only used to supply a moved type goes too.

A `.cpp` that was compiling because the class header included that file gets its own `#include`. Rebuild the target that includes the header.

## Before adding a function or type

Before adding a class, struct, enum, free function, method, or file-local helper (anonymous namespace or `static`), search first-party source with `rg` for the name and close variants, and search `docs/api-index`. File-local helpers count. `Core/Json.h` already provides `jsonFloatOr`, `jsonStringOr`, `jsonIntOr`, `jsonBoolOr`, and `jsonDoubleOr`.

Reuse an existing symbol when it does what is needed. Do not copy method bodies between classes. Engine and game code cannot include editor code. `DarkEditorCore` cannot use ImGui or `DarkEditor`. Engine libraries cannot link game libraries. Move shared code down instead of copying it.

The PR description includes, for each new type, function, or method: `Searched for <X>: reusing <Y>` or `Searched for <X>: nothing existing fits because <reason>`.

A new exact copy of at least 150 tokens that touches a changed file fails `python scripts/check-clones.py`. Do not add a duplicate-check allowlist entry or enlarge a baseline without Travis's approval.

When a change adds, removes, moves, or renames an indexed symbol, run `python scripts/api-index.py` and `python scripts/api-index.py --check`. Before finishing, also run `python scripts/check-duplicates.py` and `python scripts/check-clones.py`. Universal Ctags 5.9+ is required for the catalog and the symbol check.

## Other standing conventions

- C++23, MSVC-friendly; project uses `.clang-format` (Allman braces, 4-space indent).
- On Windows, `std::filesystem::path::string()` is lossy ANSI and can end the process. Write new path text with `pathUtf8`, read stored text with `pathFromText`, and read old keys with `pathLegacyText` (`Core/PathText.h`). `scripts/check-path-string.ps1` fails on new `path::string()` sites.
- Engine library target: `DarkEngine`. Shells: `Sandbox` and `SandboxEditor`. Tests: `UnitTests`. Shared behavior goes in the engine, not into both shells.
- Logging: `DE_LOG_INFO` / `WARN` / `ERROR` / `FATAL` from `Core/Log.h`. Pass `LogCategory` as the first argument (`Render`, `Audio`, `Collision`, `AI`, `Input`, `Networking`) so subsystems can be filtered with `Log::setCategoryEnabled`. Omit the category to log under `Core`. Error/Fatal still emit when a category is disabled.
- Do not reformat the whole tree unless asked; keep diffs focused.
- Build (Debug): `cmake --build build --config Debug`
- Tests: `cmake --build build --config Debug --target UnitTests` then `build\bin\Debug\UnitTests.exe`
