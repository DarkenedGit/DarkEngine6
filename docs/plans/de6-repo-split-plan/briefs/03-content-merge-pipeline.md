# Brief 03 — Engine + Game Content Merge Pipeline

- **Repo:** `DarkenedGit/DarkEngine6`
- **Branch:** `split/03-content-merge-pipeline` (stacked on `split/02-engine-decouple-code` or `main`)
- **Goal:** Add a CMake content-merge script (`cmake/MergeContent.cmake`) and helper (`de_merge_content()`) that merges engine `content/` and game `content/` into `build/bin/<Config>/content/` for the future `Crisper` and `F2142` repositories, with deterministic game-wins precedence, conflict reporting, incremental updates, and stale-file pruning.

## Files to Add / Modify
- Add `cmake/MergeContent.cmake`
- Modify `cmake/HostExe.cmake`
- Modify `CMakeLists.txt` (standardize `VS_DEBUGGER_WORKING_DIRECTORY` on `Sandbox`, `SandboxEditor`, `VisualDebugger` to match `Sandbox2D`, `Sandbox2DEditor`, `UnitTests`)

## Required Behavior
1. **`cmake/MergeContent.cmake` (invoked via `cmake -P`):**
   - Inputs: `-DENGINE_SRC=<dir>`, `-DGAME_SRC=<dir>` (optional; when omitted, mirrors `ENGINE_SRC` only), `-DDST=<dir>`, optional `-DALLOWLIST=<file>` (default `${GAME_SRC}/override-allowlist.txt` if present).
   - Walks `ENGINE_SRC` first, then overlays `GAME_SRC` (case-insensitive relative-path comparison matching Windows NTFS).
   - **Precedence:** Game overrides engine on conflict. Emit `message(WARNING "MergeContent: game overrides engine file: <rel>")` for every override not listed in `ALLOWLIST` (one relative path per line, `#` comments ignored).
   - **Incremental copy:** Compare file size + mtime (or `copy_if_different`) so unchanged assets are not rewritten on every build. Do not fail the build if a running exe locks a file (preserve existing best-effort warning behavior).
   - **Manifest & stale pruning:** Write `${DST}/content.manifest.json` listing each merged relative path and its owner (`"engine"` or `"game"`). Remove files under `${DST}` that are no longer in either root, preserving `env/brdf_lut_<size>_<samples>.bin` and `content.manifest.json`.
2. **`de_merge_content(<target> [ENGINE_CONTENT <dir>] [GAME_CONTENT <dir>])` in `cmake/HostExe.cmake`:**
   - Defaults `ENGINE_CONTENT` to `${DE_SOURCE_DIR}/content`.
   - Creates one shared custom target per output directory (same deduplication key pattern as `_de_exe_folder_copy`) so multiple exes in `build/bin/<Config>` never race when copying into `build/bin/<Config>/content/`.
   - Keep `de_copy_content(<target>)` as a thin wrapper calling `de_merge_content(<target> ENGINE_CONTENT "${DE_SOURCE_DIR}/content")`.
3. **Debugger working directory:** Set `VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"` inside `de_host_exe()` (or on all host exe targets) so F5 in VS 2026 always launches from `build/bin/<Config>`, and `authoringContentRoot()` resolves `../../../content` to the repo's `content/` folder.

4. **Consumer layout:** Each future game has `content/` and the engine submodule at `darkengine6/`, both lowercase. The game passes `GAME_CONTENT "${CMAKE_CURRENT_SOURCE_DIR}/content"`; engine content comes from the same selected engine root as `DE6_SOURCE_DIR` (default `darkengine6/`). One shared copy runs for each game and its editor: `Crisper`/`CrisperEditor` or `F2142`/`F2142Editor`. `build/` contains only generated output.

## Constraints
- Copy, never symlinks (Windows symlinks require Admin / Developer Mode and break on CI runners).
- No C++ exceptions, no hot-reload.

## Verification
- **Box (Linux):**
  - Run `cmake -DENGINE_SRC=/tmp/mc_eng -DGAME_SRC=/tmp/mc_game -DDST=/tmp/mc_dst -P cmake/MergeContent.cmake` with synthetic test dirs verifying: (a) engine-only files copy, (b) game-only files copy, (c) conflicting file uses game version and prints warning unless allowlisted, (d) deleting a source file prunes it from `/tmp/mc_dst` while keeping `env/brdf_lut_128_1024.bin`, (e) `content.manifest.json` is valid JSON with accurate owners.
- **Windows / MSVC (VS 2026, required before merge):**
  - Build Debug `UnitTests`, `Sandbox`, `SandboxEditor`; verify `build/bin/Debug/content/content.manifest.json` is generated and `UnitTests.exe` passes.
