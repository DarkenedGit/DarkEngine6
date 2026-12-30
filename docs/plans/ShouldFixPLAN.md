# DarkEngine6: plan for the older should-fix issues (Dec 28, 2026 weekly review)

Self-contained brief for a local coding agent (Grok Heavy). Work in the checked-out repo on this PC.

## Base revision and working tree

- GitHub `main` is `4857d660baea288b538816908584b7be3adfdd93` ("Merge pull request #243", Dec 29, 2026, 10:41 AM PT). The Dec 28 review itself was at `fbbe71b`. None of the files behind the issues below changed between `fbbe71b` and `4857d66`, so the line numbers here are the same at both commits.
- On the MSI PC the working copy is `D:\DarkDev\DarkEngine6`. On Dec 29 at about 2:30 PM PT it was on `main` at `4857d66` with **uncommitted** fixes for DE6-193, DE6-194 and the DE6-185 remainder: modified `Assets/GltfLoader.cpp`, `Assets/GltfLoader.h`, `Sandbox2DEditor/Sandbox2DEditorApp.cpp`, `Sandbox2DEditor/Sandbox2DEditorApp.h` and `UnitTests/Assets/GltfLoaderTests.cpp`, plus new `Assets/GltfLoadBudget.h`, `EditorCore/Drag2D.h`, `EditorCore/Grid2D.h`, three new test files and `docs/plans/ShouldFixPLAN.md`. Those fixes are **not** on GitHub.
- Before editing, run `git status` and `git log -3 --oneline`. Do not discard, stash, reset or reformat that uncommitted work. Start each branch below from the current state Travis tells you to use. If those fixes are still uncommitted, do not include them in a branch for these issues. If line numbers differ, find the named function.

## Issues covered

| Order | Issue | Status in the Dec 28 review | What is actually left at `4857d66` |
|---|---|---|---|
| 1 | DE6-009 | Should-fix, partial | DRED and hex/name logging are done. Left: a failed Present ends the loop with no chance for the Editor to keep unsaved work, and nothing tells the host the device was removed. |
| 2 | DE6-004 | Should-fix, partial | The quest runtime already lives in `Gameplay/QuestRuntime.*`. Left: three thin quest wrappers and the banner timer in `SandboxApp`, and `SandboxApp.cpp` is still 2,438 lines. |
| 3 | DE6-005 | Should-fix, partial (Camouflage copy remains) | Echo and Underwater ping-pong. Camouflage copies only the body rectangle for static bodies, but copies the **whole** HDR target whenever the body is skinned. |
| 4 | DE6-163 | Should-fix, partial | No direct `CreateCommittedResource` calls are left outside `GpuAllocator` and the barrier helper. Left: the factories `createCommittedBuffer` (55 calls in 34 files) and `createCommittedTexture` (13 calls in 9 files) still bypass D3D12MA, and four files keep thin wrappers around the buffer factory. |
| 5 | DE6-006 | Should-fix, partial | A shared descriptor ring exists and converted graph passes bind it. Left: 19 `SetDescriptorHeaps` calls in 19 files, including per-material, per-terrain-tile and per-texture heaps. |
| 6 | DE6-150 | Should-fix, open | No `.github/` directory. `docs/ci/windows-ci-proposal.md` holds the proposed workflow. **Prerequisite: Travis registers the self-hosted runner first.** |
| 7 | DE6-164 | Should-fix, open, **on hold by Travis** | `SandboxFrame::render` and `EditorApp::renderScene3D` still assemble the same frame. Optional; do not start it unless Travis lifts the hold. |

## Recommended order and branches

Do one branch at a time. Each row is one PR-sized chunk that must leave the build green. Do not start the next chunk of the same issue until Travis has committed or saved the previous one, or tells you to stack them.

| # | Branch | Issue | Size |
|---|---|---|---|
| 1 | `fix/de6-009-device-lost-host-hook` | DE6-009 | S–M |
| 2 | `refactor/de6-004a-quest-banner-queue` | DE6-004 step A | XS |
| 3 | `refactor/de6-004b-sandbox-commands` | DE6-004 step B | S |
| 4 | `refactor/de6-004c-sandbox-net` | DE6-004 step C | M |
| 5 | `refactor/de6-004d-sandbox-physics-rml` | DE6-004 step D | M |
| 6 | `fix/de6-005-skinned-camouflage-copy` | DE6-005 | M |
| 7 | `refactor/de6-163a-d3d12ma-buffer-api` | DE6-163 step A | S |
| 8 | `refactor/de6-163b-upload-wrappers` | DE6-163 step B | S |
| 9 | `refactor/de6-163c-buffers-by-area` | DE6-163 step C (split per area if large) | M–L |
| 10 | `refactor/de6-163d-textures` | DE6-163 step D | M |
| 11 | `refactor/de6-006a-heap-inventory` | DE6-006 step A | XS |
| 12 | `refactor/de6-006b-material-tables` | DE6-006 step B | M |
| 13 | `refactor/de6-006c-texture2d-tables` | DE6-006 step C | M |
| 14 | `refactor/de6-006d-terrain-tables` | DE6-006 step D | M |
| 15 | `refactor/de6-006e-remaining-heaps` | DE6-006 step E | M |
| 16 | `ci/de6-150-windows-ci` | DE6-150, only after the runner is registered | S |
| 17 | `refactor/de6-164-shared-frame` | DE6-164, on hold | L |

## Project rules

- Windows, D3D12, Visual Studio 2026, C++23. MSVC uses `/EHs-c-`: no exceptions. No `try`, `catch` or `throw`; return `false` or a status and log with `DE_LOG_ERROR` / `DE_LOG_WARN`.
- Comments state constraints or invariants, not history.
- Don't reformat unrelated code. Follow `.clang-format` (Allman braces, 4 spaces, column limit 200) and format only changed lines.
- Don't add a library; the project is at its cap of 10. D3D12MA is already in the tree.
- No hot-reload work.
- No CI files, except `.github/workflows/ci.yml` for DE6-150, and only after Travis has registered the runner and asked for it.
- Convert paths with `pathUtf8` / `pathFromText` (`Core/PathText.h`), never `path::string()`.
- Guard allocations sized from file or scene data.
- Editor and Sandbox are wrappers: behavior both apps run lives once in the engine (`AGENTS.md`). When you change one app, check the other for the same behavior.
- Don't commit, push, or open a PR unless Travis asks. Leave changes in the working tree and report the diff.

## Windows verification commands

Run from the repository root in PowerShell:

~~~powershell
cmake --build build --config Debug --target UnitTests
$env:DE_NO_ASSERT_DIALOG = "1"
.\build\bin\Debug\UnitTests.exe --gtest_filter=<filter for the issue>
~~~

Confirm the output lists the new tests as run; a filter that matches nothing is not a pass. CMake globs sources (`cmake/DarkEngineTargets.cmake`, `UnitTests/CMakeLists.txt`), so new files are picked up; if a new file is missing, reconfigure and rebuild.

For GPU changes also build and run the apps that draw the affected passes:

~~~powershell
cmake --build build --config Debug --target Sandbox
cmake --build build --config Debug --target SandboxEditor
.\build\bin\Debug\Sandbox.exe
~~~

Run GPU checks with the D3D12 debug layer on (the Debug default) and look for errors or warnings in the log. Use PIX where a capture helps confirm a copy size, a heap binding or memory placement.

---

## 1. DE6-009: device-lost handling

**Branch:** `fix/de6-009-device-lost-host-hook` · **Size:** S–M

### What's left

Already done, do not redo:
- DRED auto-breadcrumbs and page-fault reporting are enabled at device creation (`Render/RendererDiagnostics.cpp:143-196`). DRED is on by default and off only with `DE_D3D12_DRED=0` or when PIX/Nsight is attached (`dredWanted`, `Render/Renderer.h:103-106`).
- The removed reason is logged by name and in hex (`Render/RendererDiagnostics.cpp:241-253`), and DRED breadcrumbs and allocations are dumped after it.
- Fence waits treat a removed device as a failure (`fenceIndicatesDeviceRemoved`, `Render/Renderer.h:57-66`), and `waitForGpu` gives up once the GPU is unreachable (`Render/Renderer.cpp:1019-1021`). The `Renderer` destructor does not release deferred resources when the drain fails (`Render/Renderer.cpp:71-100`).

Still open:
- `Application::run` stops on a failed Present: `Core/Application.cpp:831-834` logs "Present failed; stopping" and breaks. The splash paths do the same at `Core/Application.cpp:542-545` and `606-609`.
- `Renderer::present` (`Render/Renderer.cpp:953-976`) returns only `false`, so the loop cannot tell a removed device from another Present failure.
- After the break, `onShutdown()` runs (`Core/Application.cpp:874`). The Editor gets no chance to keep unsaved scene changes (`EditorApp::sceneDirty`, `Editor/EditorUnsaved.cpp:44`).
- Full device recreation is not realistic here: every GPU resource in every subsystem would have to be rebuilt. Treat "handling" as: detect, log DRED once, stop GPU work safely, let the host save what it can on the CPU, then exit cleanly.

### Fix steps

1. Add a small status instead of a bare bool for the frame end, for example `enum class PresentStatus { Ok, Failed, DeviceRemoved }`, and a `Renderer::presentStatus()` (or make `present()` fill an out-parameter). Keep `present()` working for existing callers, or update them all in the same change.
2. Add a query such as `Renderer::deviceRemoved()` that returns true when `GetDeviceRemovedReason()` fails or the unreachable flag is set.
3. In `Core/Application`, add a virtual hook, for example `virtual void onDeviceLost(bool deviceRemoved) {}`, called once before the loop exits on a failed Present, including the two splash paths. Default does nothing, so Sandbox behavior is unchanged apart from the log.
4. Override it in the Editor: if `sceneDirty()`, write the scene to a recovery file next to the scene (or in the Saves folder) with the existing scene writer, and log the path with `pathUtf8`. Do not open a modal that needs the GPU to present. Do not overwrite the user's scene file.
5. Make sure the exit path does not wait forever on the lost device. `waitForGpu` already returns false when unreachable; check that shutdown after a removal reaches `onShutdown` and returns.
6. Log one clear line that says whether the device was removed and where the recovery file went.

### Risks and edge cases

- A Present can fail without device removal (for example an invalid call). Keep the two cases separate in the log and in the hook argument.
- `logDeviceRemoved` logs once (`m_removedLogged`). Do not add a second dump.
- Saving on the CPU must not touch GPU resources or wait on fences.
- The window close path and the unsaved-changes prompt (`Editor/EditorUnsaved.cpp`) must keep working as before.

### Tests

- Add a CPU test for the classification if you put it in a pure helper, for example `PresentStatus classifyPresent(HRESULT presentHr, HRESULT removedReason)`, in `UnitTests/Render/`. Cover success, failure without removal, and failure with `DXGI_ERROR_DEVICE_REMOVED`, `DEVICE_HUNG` and `DEVICE_RESET`.
- Manual: there is no safe built-in way to force removal. Check the normal exit path still works, and check the Editor recovery save by calling the hook path from a debug-only trigger only if Travis agrees to add one.

### Verification

- Build `UnitTests`, `Sandbox` and `SandboxEditor` Debug; run `--gtest_filter=PresentStatus.*` (or the name you chose) and the full suite.
- Run Sandbox and the Editor, open a scene, make an edit, close normally, and confirm nothing changed in normal shutdown.

---

## 2. DE6-004: quest leftovers and the SandboxApp god file

**Branches:** `refactor/de6-004a-quest-banner-queue`, then `...004b-sandbox-commands`, `...004c-sandbox-net`, `...004d-sandbox-physics-rml`

### What's left

The original finding (quest runtime in `SandboxApp`) is mostly done. `Gameplay/QuestRuntime.h:14-53` owns the tracker, start, tick, `objectiveTarget`, rewards and save import, and `PlaySession` holds it. What remains in `SandboxApp`:

- `SandboxApp::startQuest` (`Sandbox/SandboxApp.cpp:532-535`) only forwards to `m_play.startQuest(id)`. Its one caller is `Sandbox/SandboxBoot.cpp:1503`. The Editor calls `m_play.startQuest` directly (`Editor/EditorPlay.cpp:687`).
- `SandboxApp::questTarget` (`Sandbox/SandboxApp.cpp:1312-1315`) only forwards to `m_play.quest().objectiveTarget(world(), possessedBody(), out)`. Its one caller is `Sandbox/SandboxHud.cpp:298`.
- `SandboxApp::updateQuest` (`Sandbox/SandboxApp.cpp:537-545`, called at `Sandbox/SandboxApp.cpp:2267`) is not quest logic. It counts down the front quest banner. The Editor has the same countdown at `Editor/EditorUi.cpp:1366-1370`.
- The banner push rule is also duplicated: `SandboxApp::onPlayQuestNote` (`Sandbox/SandboxApp.cpp:467-474`) and `EditorApp::onPlayQuestNote` (`Editor/EditorPlay.cpp:556-563`) both append `makeQuestBanner(note)` unless the note is `NewObjective` and 4 banners are already queued.
- `SandboxApp.cpp` is 2,438 lines. The largest pieces are `handleRuntimeCommands` (326 lines, `:610-935`), `onInit` (112, `:1884`), `onUpdate` (108, `:2213`), `syncRmlFront` (99, `:2026`), `fillPlayHost` (87, `:352`), the network callbacks (about `:1528-1776`), and physics binding (`:1777-1883`). `SandboxApp.h` is 275 lines.

### Step A — shared quest banner queue (XS)

1. In `Play/QuestBanner.h`, which already holds `QuestBanner` and `makeQuestBanner`, add two inline functions on `std::vector<QuestBanner>`:
   - `pushQuestBanner(queue, note)`: appends `makeQuestBanner(note)` unless `note.kind == QuestNote::NewObjective` and the queue already has 4 banners.
   - `tickQuestBanners(queue, dt)`: subtracts `dt` from the front banner and removes it when `timeLeft <= 0`.
2. Use them in `SandboxApp::onPlayQuestNote`, `EditorApp::onPlayQuestNote`, `SandboxApp::updateQuest` and the Editor countdown in `Editor/EditorUi.cpp`. Keep the pause gating that surrounds the Editor countdown where it is.
3. Replace the `startQuest` wrapper with a direct `m_play.startQuest(...)` at `SandboxBoot.cpp:1503`, and the `questTarget` wrapper with the direct `m_play.quest().objectiveTarget(...)` call at `SandboxHud.cpp:298`. Remove the three declarations from `SandboxApp.h` once nothing calls them. `SandboxHud` and `SandboxBoot` are friends or members of the Sandbox shell, so check access.
4. Keep `updateQuest` only if something outside still calls it; otherwise inline the shared tick at its call site and remove it.

Edge cases: the 4-banner cap applies only to `NewObjective` notes; other notes always append. The front banner is removed only when its timer reaches zero, one per tick, as today. Keep the 3.5 s default.

Tests: extend `UnitTests/Gameplay/QuestBannerTests.cpp` with the cap rule (a fifth `NewObjective` is dropped, other kinds are not), and the tick (front expires and is removed, empty queue is a no-op, a second banner starts only after the first is removed).

Verification: `--gtest_filter=QuestBanner.*:QuestRuntime.*:Quest.*`. Run Sandbox and Editor Play through a quest and confirm banners appear, stack and expire as before.

### Step B — split runtime commands (S)

1. Move `SandboxApp::handleRuntimeCommands` and the helpers only it uses (`applyRmlFrontInput`, `applyRmlSettingsInput`, `applyRmlCreditsInput`, `applyRmlPauseInput`, `updateFlyCamera`) into a new `Sandbox/SandboxCommands.cpp`. Same class, same members, no logic change.
2. Move any file-local helpers those functions need into `Sandbox/SandboxInternal.h` rather than copying them.

### Step C — split networking (M)

1. Move the network methods (`devNetHost`, `devNetJoin`, `devNetDisconnect`, `devNetBrowse`, `devToggleListen`, `handleNetHotkeys`, `applyNetRole`, `onNetSpawn`, `onNetDespawn`, `bindReplicaPropBody`, `onNetPhysicsRead`, `onNetPhysicsApply`, `onNetPawnDamage`, `onForwardPawnDamage`, `onPlayRemoteAttack`, `onPlayActorHit`, `onNetAttackRequest`, `onNetAttackReject`, `onNetHostTick`, `onNetPawnVital`, `onPlayPawnVital`, `onNetHitEvent`, `onNetPeer`, `spawnOwnedPawn`, `findPawn`, `attachReplicaCombat`, `attachReplicaActor`) into `Sandbox/SandboxNet.cpp`, matching the Editor's `Editor/EditorNet.cpp`.

### Step D — split physics and Rml menu sync (M)

1. Move physics binding (`createPhysicsWorld`, `addChaseObstaclesToPhysics`, `bindEntityPhysics`, `bindCharacterPhysics`, `playerGroundHeight`, `groundContactAt`, `syncTerrainLod`) into `Sandbox/SandboxPhysics.cpp`, matching `Editor/EditorPhysics.cpp`.
2. Move `syncRmlFront` and `tickLeaves` into `Sandbox/SandboxMenus.cpp` or beside the other menu code if that fits better.
3. Report the new line count of `SandboxApp.cpp`. Do not chase a specific number; the goal is that each file has one job.

Rules for B–D: pure moves. Do not rename functions, change signatures, reorder statements or change behavior. Check each moved function's includes: the new `.cpp` needs the headers for every type it names, and `SandboxApp.cpp` may lose includes it no longer needs. Anonymous-namespace helpers used by both files move to `SandboxInternal.h`.

Risks: static helpers with internal linkage used across files; initialization order is not affected by file splits, but keep member definitions exactly as they were.

Tests: no new unit tests for pure moves. Build `Sandbox` and `UnitTests`, run the full suite, then run Sandbox through the main menu, pause, dev tools, quick save/load, dialogue, a movie (F8), host/join networking if available, and a level with physics props.

---

## 3. DE6-005: Camouflage copies the whole HDR target for a skinned body

**Branch:** `fix/de6-005-skinned-camouflage-copy` · **Size:** M

### What's left

- Echo ping-pongs onto a second target (`Sandbox/SandboxFrame.cpp:1090-1096`), and Underwater uses `addUnderwaterPingPongPass` (`Water/WaterRendering.h:79`, `Render/HdrDrawInputs.h:268-273`). Neither copies.
- Camouflage draws the body mesh into HDR with depth test and depth write (`Game/CamouflagePipeline.cpp:45-46`) while sampling a copy of HDR. Because it does not write every pixel, it cannot simply ping-pong; it needs the copy.
- The copy is a graph transient (`Game/CamouflageFeature.cpp:43-48`). `copyExec` (`Game/CamouflageFeature.cpp:49-69`) copies a region with `copyHdrRegion` or the whole target with `copyHdr` (`Render/HdrPassViews.cpp:54-86`).
- Static bodies already copy only the padded projected rectangle (`camouflageCopyRect`, `Game/CamouflageCopyRect.cpp:27-117`).
- A skinned body always copies everything: `camouflageBodyCopyRect` returns Full when `skinned` is true (`Game/CamouflageCopyRect.cpp:119-129`), and both hosts force Full for a skinned model: `Sandbox/SandboxFrame.cpp:888-892` and `Editor/EditorRender3D.cpp:724-728`. The comment says a skinned pose may leave the inflated bind-pose AABB.

### Fix steps

1. Compute a conservative posed bound for the skinned body on the CPU. The CPU mesh data is kept on `Model::Part::mesh` (`Assets/Model.h:26-35`), including `positions`, `jointPacked` and `weights`. The current pose is `AnimPose::palette` (`Animation/Pose.h:16`). The camouflage vertex shader skins with `palette` and then applies `part.localToRoot * world` (`content/game/shaders/Camouflage.hlsl:50-72`). It does not apply morph targets.
2. Preferred: at model load or first use, build one bind-pose AABB per joint from the vertices that reference that joint. Each frame, transform each joint's AABB by that joint's palette matrix and union the results. A vertex blended across joints lies inside the union of its joints' transformed boxes, so the result is conservative. Cache the per-joint boxes on the model or in a small cache keyed by model, so the per-frame cost is joints × 8 corners, not vertices.
3. Alternative if per-joint boxes are awkward: skin every vertex on the CPU once per camouflage frame and take the AABB. Use this only if profiling shows it is cheap for the player model.
4. Add `camouflageSkinnedBounds(...)` in `Game/CamouflageCopyRect.*` or a new `Game/CamouflageSkinnedBounds.*`, returning a `CamouflageBodyBounds` in the same space `camouflageCopyRect` expects.
5. In both hosts, for a skinned body with a valid pose and bounds, call `setFrameCopyBodies(&camoBody, 1, &viewProj, width, height, false)` with the posed bounds, so the existing projection, padding, clamping, Empty and near-plane fallbacks apply. If the pose is missing, the joint data is missing, or the bounds are invalid, keep Full.
6. Keep `camouflageBodyCopyRect`'s skinned fallback for callers that cannot compute posed bounds, or remove the `skinned` path if nothing uses it afterwards.

### Risks and edge cases

- The refraction offset samples outside the body silhouette. The existing pad (`camouflageSamplePadPixels`) already covers the shader's maximum offset plus one texel; keep it.
- Joint indices out of range, zero weights, or a palette with fewer bones than the mesh references: fall back to Full.
- A body crossing the near plane already falls back to Full inside `camouflageCopyRect`. Keep that.
- Parts with `localToRoot` other than identity: include it, as the draw does.
- The copy rectangle is computed when the copy pass records, after the G-buffer writes this frame's camera. Posed bounds must be ready before that and live until `execute()` ends, like `camoBody` today.
- Both hosts must change together.

### Tests

- Extend `UnitTests/Game/CamouflageCopyRectTests.cpp`: identity palette gives the bind-pose box; a translated joint moves the box; a vertex weighted across two joints stays inside the union; missing pose or bad joint index reports "cannot compute" so the caller uses Full.
- Keep `CamouflageCopyRect.ASkinnedBodyFallsBackToAFullCopy` if the fallback stays.

### Verification

- `--gtest_filter=Camouflage*`.
- Run Sandbox and Editor Play with camouflage on and a skinned player. Compare the image with the previous build (a frame capture before and after) to confirm no clipped refraction at the body edge, including crouched, jumping and near-camera poses.
- In PIX, check the `Camouflage.Copy` pass copies a region, not the full target, when the player is on screen. Check the debug layer log is clean.

---

## 4. DE6-163: resources that bypass D3D12MA

**Branches:** `refactor/de6-163a-d3d12ma-buffer-api`, `...163b-upload-wrappers`, `...163c-buffers-by-area`, `...163d-textures`

### What's left

- Direct `ID3D12Device::CreateCommittedResource` calls remain only in `Render/GpuAllocator.cpp:216` and `Render/EnhancedBarrierEmitter.cpp:197,205`. `scripts/check-committed-resource.ps1` enforces that.
- `GpuAllocator::createCommittedBuffer` (`Render/GpuAllocator.cpp:204-224`) and `createCommittedTexture` (`:226-244`) are static factories that still call `CreateCommittedResource` outside D3D12MA. Their comments say so (`Render/GpuAllocator.h`: "outside D3D12MA, so it is not in stats() or the budget").
- At `4857d66`: 55 `createCommittedBuffer` calls in 34 files, and 13 `createCommittedTexture` calls in 9 files, outside `UnitTests` and `GpuAllocator.cpp`.
- D3D12MA paths that already exist: `GpuAllocator::createBuffer` (`Render/GpuAllocator.cpp:246`) and `createTexture` (`:144`), returning a move-only `GpuResource` (`Render/GpuAllocator.h:20-50`). `Renderer::gpuAllocator()` (`Render/Renderer.cpp:1083`) gives access. `Renderer::deferRelease(GpuResource&&)` (`Render/Renderer.h:272`) and `GpuRetireQueue::retire(GpuResource&&, fence)` retire allocations safely.
- Thin wrappers around the buffer factory: `Render/DrawList.cpp:46-54` (`createUpload`, `createDefault`), `Render/SkinnedInstanceBuffer.cpp:60-63` (`CreateUpload`) and `:417-421` (`createMappedUpload`), `Render/SkinningUploadRing.cpp:15-18` (`CreateUpload`), `Render/InstanceCull.cpp:52-55` (`createUpload`) and its `createUavBuffer`.

Buffer factory callers by file: `AI/WalkabilityDebug.cpp` (4), `Game/VisionModesPipeline.cpp`, `Media/MovieFrameTexture.cpp`, `Particles/BloodSplatPool.cpp`, `Particles/GpuParticleSystem.cpp` (2), `Particles/LeafRenderer.cpp`, `Particles/ParticleRenderer.cpp`, `Render/ColorRemapCb.cpp`, `Render/DecalGpuList.cpp`, `Render/DecalPipeline.cpp`, `Render/DrawList.cpp` (2), `Render/GpuIbl.cpp`, `Render/GtaoPipeline.cpp`, `Render/InstanceCull.cpp` (2), `Render/LineMesh.cpp` (4), `Render/LocalLightGpuList.cpp` (3), `Render/LocalShadowSystem.cpp` (2), `Render/Mesh.cpp` (4), `Render/Profile.cpp` (2), `Render/RendererCapture.cpp`, `Render/ShadowSystem.cpp`, `Render/SkinnedInstanceBuffer.cpp`, `Render/SkinningUploadRing.cpp`, `Render/SsrPipeline.cpp`, `Render/Texture2D.cpp`, `Sandbox/PathChase.cpp`, `Sandbox/SandboxDemo.cpp` (2), `Sky/CloudVolumeGpuList.cpp` (2), `Sky/SkyPipeline.cpp`, `Terrain/FoliagePipeline.cpp` (2), `Terrain/GrassPipeline.cpp` (2), `Terrain/TerrainGen.cpp`, `Ui/RmlUiRender.cpp`, `Water/WaterPipeline.cpp` (2).

Texture factory callers: `Media/MovieFrameTexture.cpp:236`, `Particles/GpuParticleSystem.cpp:159`, `Render/GpuIbl.cpp:74`, `Render/LocalShadowSystem.cpp:167,354`, `Render/ShadowSystem.cpp:68`, `Render/Texture2D.cpp:394,536`, `Ui/RmlUiRender.cpp:992`, `Ui/RmlUiRenderLayers.cpp:639,988`, `Water/WaterPipeline.cpp:379,386`.

### Step A — allocator-backed API that keeps ownership simple (S)

1. Add instance methods on `GpuAllocator`, for example `createBufferResource(...)` and `createTextureResource(...)`, that allocate through D3D12MA like `createBuffer`/`createTexture` but hand back the resource in a form callers can store. Two acceptable designs:
   - store `GpuResource` in the owning class (preferred, keeps the allocation visible and retires correctly), or
   - return a `ComPtr<ID3D12Resource>` plus the owning `GpuResource` kept beside it.
2. Keep names on both the resource and the allocation, as `createBuffer` does.
3. Keep initial states identical to the committed factories. Upload buffers are `GENERIC_READ`; default-heap buffers are `COMMON`; textures keep the enhanced-layout rule in `createTexture`.
4. Add tests in `UnitTests/Render/GpuBufferFactoryTests.cpp`: an allocator buffer has the requested size, a null or invalid allocator fails cleanly, and the allocation is non-null (so it is tracked by D3D12MA).

### Step B — fold the thin wrappers (S)

1. Change `DrawList`, `SkinnedInstanceBuffer`, `SkinningUploadRing` and `InstanceCull` wrappers to call the Step A API, passing the allocator from their `Renderer`.
2. Keep each wrapper's mapping behavior (`createMappedUpload` maps and returns the pointer) unchanged.

### Step C — migrate buffer callers by area (M–L)

1. One area per commit-sized change: Render mesh/skinning, Render lighting/shadows/post, Particles, Terrain/Sky/Water, Media/UI, Sandbox/AI.
2. For each caller, store `GpuResource` instead of `ComPtr<ID3D12Resource>`, and replace `Get()` uses with `.get()`. Where the GPU may still read the resource, retire it with `deferRelease(GpuResource&&)` instead of `deferRelease(IUnknown*)`.
3. If a caller only has an `ID3D12Device*` and cannot reach the allocator, thread the `Renderer` or `GpuAllocator` through its create function. Do not add a global allocator.
4. Persistently mapped upload buffers must stay mapped the same way.

### Step D — migrate textures (M)

1. Move the 13 texture factory calls to the allocator texture path, keeping formats, flags, clear values and initial layouts.
2. `Texture2D` owns its resource; check its deferred release path (`Render/Texture2D.cpp:152`) retires the allocation too.
3. When no caller remains, remove `createCommittedBuffer` and `createCommittedTexture`, or leave them only if a test needs them, and update `Render/GpuAllocator.h` comments.

### Risks and edge cases

- Lifetime: a `GpuResource` releases its allocation when dropped. Any resource the GPU may still use must go through deferred release. Watch resize and shutdown paths.
- Destruction order: `GpuResource` keeps the allocator alive, so order is safe, but a raw `ComPtr` copy of the resource does not keep the allocation alive.
- Upload and readback heaps: confirm D3D12MA places them on the right heap type.
- Memory: committed resources are not in D3D12MA stats today. After migration, stats and budgets change; that is intended.
- Tests that create resources with only a device (for example WARP tests) need an allocator in the test fixture.

### Tests

- Extend `UnitTests/Render/GpuBufferFactoryTests.cpp` as in Step A.
- Keep `GpuResourceRetire.*` passing.
- After each step run the full suite; GPU tests use WARP and skip if it is missing.

### Verification

- Build `UnitTests`, `Sandbox`, `SandboxEditor`, `Sandbox2D` and `Sandbox2DEditor` Debug. Run the full `UnitTests`.
- Run `scripts/check-committed-resource.ps1`.
- Run Sandbox and the Editor with the debug layer; check for state or layout warnings on first use of migrated resources.
- Count remaining factory calls: `rg -n "createCommittedBuffer\\(|createCommittedTexture\\(" --glob "!UnitTests/**"` should shrink after each step.

---

## 5. DE6-006: per-object and per-pipeline shader-visible heaps

**Branches:** `refactor/de6-006a-heap-inventory` through `...006e-remaining-heaps`

### What's left

- The shared ring exists: `DescriptorRingHeap` (`Render/DescriptorRingHeap.h:9-14`) is one shader-visible CBV/SRV/UAV heap with a persistent region and per-frame tables. `Renderer` owns it (`Render/Renderer.h:338,444`). The graph executor binds it at the start of each converted pass (`Render/RgExecutor.cpp:83-86`) and builds tables with `frameTable` (`Render/RgExecutor.cpp:92-98`).
- 19 `SetDescriptorHeaps` calls in 19 files outside `UnitTests`:
  - Per material: `GpuMaterial::bind` (`Render/GpuMaterial.cpp:45-52`), called through `GpuResourceCache::bindMaterial` from `Render/ModelDraw.cpp` and the instanced paths (`Render/DrawList.cpp:680,718`, `Render/SkinnedInstanceBuffer.cpp:1324`).
  - Per terrain tile / terrain material: `Terrain/Terrain.cpp:32` (`BindTerrainSrvTable`) and `Terrain/TerrainMaterial.cpp:417`.
  - Per texture: `Texture2D::bind` (`Render/Texture2D.cpp:658-666`), used by `Particles/BloodSplatPool.cpp:247`, `Sandbox2D/Sandbox2DApp.cpp:978`, `Sandbox2DEditor/Sandbox2DEditorApp.cpp:767`, `Ui/MainMenu.cpp:586,624` and `Ui/RmlUiRenderLayers.cpp:592`.
  - Per pipeline: `Render/GpuIbl.cpp:89`, `Render/MipGenerator.cpp:159`, `Render/InstanceCull.cpp:491,1110`, `Media/MoviePresentPipeline.cpp:126`, `Media/MovieFrameTexture.cpp:450`, `Media/LoadingScreen.cpp:355,398`, `Terrain/TerrainErosionPipeline.cpp:175`, `Terrain/FoliagePipeline.cpp:1351`, `Terrain/TerrainGen.cpp:621`, `Ui/RmlUiRender.cpp:611`, `Ui/ImGuiHost.cpp:515`, `Ui/RmlUiRenderLayers.cpp:883`.
  - The ring's own bind: `Render/DescriptorRingHeap.cpp:64`.
- `PackedSrvHeap` (`Render/PackedSrvHeap.h`) creates one shader-visible heap per pack (`Render/PackedSrvHeap.cpp:27-54`). `copyShadow` and `copySplat` write into it in place, which is only safe when no submitted work reads it; `GpuResourceCache::setShadowSrv` drains the GPU first (`Render/GpuResourceCache.cpp:520-541`).

### Step A — inventory (XS)

1. Write `docs/plans/de6-006-descriptor-heaps.md` listing each `SetDescriptorHeaps` call, whether it runs per draw, per pass, at load or only in the loading screen, whether the ring is bound on that command list at that point, and the planned step. No code change.

### Step B — material tables in the persistent ring (M)

1. When a `GpuMaterial` is packed, allocate `kSrvCount` (6) persistent descriptors in the ring and copy the same CPU sources there. Keep the CPU source handles so the table can be rebuilt.
2. `GpuMaterial::bind` sets the root table to the ring handle and does not call `SetDescriptorHeaps`. It requires the ring to be bound on that list. For draws recorded outside converted passes, bind the ring once before the pass's draws.
3. `copyShadow` updates: write the new shadow SRV into the ring slot. Keep the existing GPU drain before patching live tables.
4. Re-packing or destroying a material frees its persistent range only after the GPU is done with it (defer through the retire path).
5. Keep the old private heap until step E only if a fallback is needed; otherwise remove it for materials in this step.

### Step C — Texture2D tables (M)

1. Give each `Texture2D` one persistent ring descriptor copied from its CPU SRV. `Texture2D` does not store a `Renderer*`, so either store the ring pointer and offset at creation (creation takes `Renderer&` except the UAV bake creators) or pass the ring to `bind`.
2. Typeless color textures have two CPU SRVs (UNORM and sRGB). Store the one `cpuHandle()` returns, and handle the debug sampling switch if it changes which SRV is used.
3. Make sure the 2D apps, MainMenu, RmlUi layers and blood splats bind the ring on their command list before calling `Texture2D::bind`.

### Step D — terrain tables (M)

1. Move the terrain material table and each resident tile's 14-slot table into persistent ring ranges. `copySplat` writes the ring slot.
2. Tile eviction must free the range only after in-flight lists finish, as `deferDestroyGpu` does for tile heaps today (`Terrain/TerrainGrid.h:188-190`).

### Step E — remaining pipeline heaps (M)

1. Move per-pass pipeline heaps that run every frame (instance cull, foliage cull, movie present, movie NV12 convert, RmlUi, ImGui) onto ring tables, using frame tables when descriptors change every frame.
2. Load-time or bake-only work (IBL bake, mip generation, terrain generation, erosion, loading screen) can move too, but it matters less. List anything intentionally left and why.
3. ImGui uses its own backend heap through `ImGui_ImplDX12_RenderDrawData`. Moving it means supplying descriptors from the ring through the backend's allocator callbacks. Do this last, or leave it and say so.

### Risks and edge cases

- `SetDescriptorHeaps` clears descriptor tables. Any code that binds tables and then switches heaps must set its tables again. After migration, the ring stays bound, which removes that hazard.
- Copying into a shader-visible descriptor that the GPU is reading is undefined. Update persistent slots only after a drain, or write a new range and retire the old one.
- Persistent region capacity is 65,536 by default (`DescriptorRingHeap::kDefaultPersistent`). Count materials × 6, textures, and terrain tiles × 14, and log if allocation fails.
- Frame tables are limited to 32 descriptors per table in `RgExecutor::descriptorTable`.
- GPU handles from the ring are valid only while the ring heap is bound.

### Tests

- `UnitTests/Render/DescriptorRingTests.cpp` already covers the bookkeeping. Add tests for freeing persistent ranges and for allocation failure reporting if you add helpers.
- `PackedSrvHeapTests` must keep passing while `PackedSrvHeap` is still used.

### Verification

- Build all apps and `UnitTests` Debug; run the full suite.
- Run Sandbox, SandboxEditor, Sandbox2D and Sandbox2DEditor with the debug layer. Look for "descriptor heap" errors, unbound descriptor tables, or wrong textures.
- In PIX, check that draws in the G-buffer and forward passes use the ring heap, and count `SetDescriptorHeaps` calls per frame before and after.
- `rg -n "SetDescriptorHeaps" --glob "!UnitTests/**"` should shrink after each step.

---

## 6. DE6-150: no CI

**Branch:** `ci/de6-150-windows-ci` · **Size:** S · **Prerequisite: Travis registers the self-hosted runner.**

### What's left

- There is no `.github/` directory at `4857d66`.
- `docs/ci/windows-ci-proposal.md` holds the proposed workflow and the steps to turn it on.

### Prerequisite (Travis, not the agent)

1. Register the PC as a self-hosted runner for `DarkenedGit/DarkEngine6` with labels `self-hosted`, `windows`, `x64`, running under a normal user account.
2. If the repo is public, set fork pull request workflows to require approval.

Do not add the workflow until Travis confirms the runner is registered and online. Until then the Windows job would queue forever.

### Fix steps (after the prerequisite)

1. Copy the YAML from `docs/ci/windows-ci-proposal.md` to `.github/workflows/ci.yml`.
2. Keep the triggers as in the proposal: `push` to `main`, `pull_request` to `main`, and `workflow_dispatch`. The `pull_request` trigger is for the GitHub-hosted Linux job. The Windows job keeps `if: github.event_name == 'push' || github.event_name == 'workflow_dispatch'`, so no pull request code, including fork pull requests, runs on the self-hosted machine.
3. Replace both `actions/checkout@v4` placeholders with full commit SHAs for the release Travis chooses, with the version in a comment.
4. Keep `permissions: contents: read`, `persist-credentials: false`, and `DE_NO_ASSERT_DIALOG=1`.
5. Update the proposal's status line to say the workflow is active, and note the runner requirement.

### Risks and edge cases

- The first configure downloads the Agility SDK, DXC and D3D12MA and needs network access.
- GPU tests use WARP and skip when it is missing; check the skip count on the first run.
- `ubuntu-latest` must provide g++ 13 or newer and GoogleTest libraries for `scripts/linux-tests/run.sh`.
- The runner service account needs Visual Studio 2026, CMake and PowerShell.

### Verification

- Do not push. If Travis asks to run it, he pushes or dispatches it himself.
- Locally, run the same steps: `scripts/check-no-exceptions.ps1`, `scripts/check-layering.ps1`, configure, build `UnitTests` Debug, run `UnitTests.exe`.

---

## 7. DE6-164: Sandbox and Editor duplicate frame assembly (optional, on hold)

**Branch:** `refactor/de6-164-shared-frame` · **Size:** L · **On hold by Travis. Do not start unless he lifts the hold.**

- `SandboxFrame::render` (`Sandbox/SandboxFrame.cpp:233-1219`, 987 lines) and `EditorApp::renderScene3D` (`Editor/EditorRender3D.cpp:223-1083`, 861 lines) assemble the same frame. Of the distinct call names in the Editor function, 157 also appear in the Sandbox one.
- Short plan: introduce one engine-side world-frame builder that both hosts call, with a host struct of non-owning pointers and callbacks for host-only work (editor gizmos, grid, selection outlines, Sandbox HUD and demo content). Move shared steps one at a time, each step keeping both frames identical, and delete the old copy in the same change. Verify with frame captures from both apps before and after each step.
