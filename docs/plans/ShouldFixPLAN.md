# DarkEngine6: fix plan for the Dec 28, 2026 weekly review (should-fix issues)

Self-contained brief for a local coding agent. Usual working copy: `E:\DarkDev\DarkEngine6`.

## Base revision

- The Dec 28, 2026 review covered `main` at `fbbe71b0e41dd7fbd4bfdc9119c89e61ac93f4d2`. Unless noted, every file and line number below refers to that commit.
- `main` has since moved to `4857d660baea288b538816908584b7be3adfdd93` (Dec 29, 2026, 10:41 AM PT), which adds a 2D forward-scroll camera. Both editor bugs are still present there. In `Sandbox2DEditor/Sandbox2DEditorApp.cpp` at that commit, dragging is at lines 554–560 and the grid cache check starts at line 672 (+7 from the reviewed commit for both). `Assets/GltfLoader.*` is unchanged. Preserve the forward-scroll changes.
- Before editing, run `git status` and check which commit is checked out. Do not discard local work. If line numbers differ, locate the named functions.

## Suggested order

| Order | Issue | Severity | Local branch |
|---|---|---|---|
| 1 | DE6-193: slow drags do not move snapped 2D objects | Should-fix | `fix/de6-193-2d-drag-snap` |
| 2 | DE6-194: 2D editor grid rebuilds every frame without minor lines | Should-fix | `fix/de6-194-2d-grid-cache` |
| 3 | DE6-185 remainder: glTF morph and aggregate memory limits | Should-fix, partially fixed | `fix/de6-185-gltf-aggregate-limits` |

Each issue is one PR-sized chunk. Do them one at a time. The two editor fixes touch the same files, so use separate helper headers and keep the second editor change off the first until Travis has committed or otherwise saved the first, or says to stack them. DE6-185 is independent and can be done in any order.

`UnitTests` does not link the `Sandbox2DEditor` executable (`UnitTests/CMakeLists.txt`). To unit-test the editor fixes, move only the CPU-side logic into small header-only files under `EditorCore/`, similar to the existing `EditorCore/TranslateGizmoMath.h`. Do not include ImGui, D3D12, or the editor app header there. CMake globs these folders and `UnitTests/`, so new files are picked up automatically; if a new file is missing, reconfigure the existing build directory and rebuild.

## Project rules

- Windows, D3D12, Visual Studio 2026, C++23. MSVC uses `/EHs-c-`: no exceptions. No `try`, `catch`, or `throw`; return `false` or a status and log with `DE_LOG_ERROR` / `DE_LOG_WARN`.
- Comments state constraints or invariants, not history.
- Don't reformat unrelated code. Follow `.clang-format` (Allman braces, 4 spaces) and format only changed lines.
- Don't add a library; the project is at its cap of 10.
- No hot-reload work. No CI files.
- Convert paths with `pathUtf8` / `pathFromText` (`Core/PathText.h`), never `path::string()`.
- Guard allocations sized from file data: check limits before allocating, and use 64-bit arithmetic that cannot overflow.
- Don't commit, push, or open a PR unless Travis asks. Leave the changes in the working tree and report the diff.

## Windows verification commands

Run from the repository root in PowerShell:

```powershell
cmake --build build --config Debug --target UnitTests
cmake --build build --config Debug --target Sandbox2DEditor
$env:DE_NO_ASSERT_DIALOG = "1"
.\build\bin\Debug\UnitTests.exe --gtest_filter=Drag2D.*
```

Use the filter given for each issue. Confirm that the output lists the new tests as run; a filter matching nothing is not a pass. The `Sandbox2DEditor` build is needed for the two editor fixes because `UnitTests` does not compile that app.

---

## 1. DE6-193 — Slow drags do not move objects when snapping is on

**Severity:** Should-fix (2D editor, bug)
**Branch:** `fix/de6-193-2d-drag-snap`

### What's wrong

- `Sandbox2DEditorApp::editViewport()`, `Sandbox2DEditor/Sandbox2DEditorApp.cpp:544-554`, adds each frame's mouse delta directly to `object.position.x/y` and then, if `m_snapToGrid`, snaps that position with `snapWorld()`.
- `snapToStep()` (lines 105–110) rounds to the nearest multiple of the grid size. `snapWorld()` is at lines 564–569.
- Snapping defaults to on and the grid to 1.0 (`Sandbox2DEditor/Sandbox2DEditorApp.h:131-132`). At the default orthographic height of 12 (`Sandbox2DEditorApp.cpp:1185`), one pixel is about 0.011 world units at 1080p. Any frame moving less than roughly 45 pixels is snapped back to the original cell, and the remainder is lost. Slow drags never move the object.
- The drag starts at lines 510–530 and ends on release at lines 532–537. Line 539 skips movement on the press frame and when the button is no longer down.

### Fix steps

1. Add `EditorCore/Drag2D.h` with a small CPU-only drag state, for example `Dark::Drag2D`, holding:
   - whether it is initialized, and the index of the dragged object;
   - the unsnapped `Math::Vector2f` position;
   - the last X/Y written to the object, for detecting edits made by other code.
2. Move `snapToStep()` into that header as a shared inline helper, keeping its exact formula `std::floor(value / step + 0.5f) * step` and its return of the unchanged value when `step <= 0`. Use it from `Sandbox2DEditorApp::snapWorld()`. Do not leave a duplicate copy.
3. Add a `Dark::Drag2D m_drag` member to `Sandbox2DEditorApp`. On a left press that selects an object (lines 526–529), initialize it with `m_selected` and that object's current X and Y. Reinitialize on every new drag.
4. Replace lines 544–554 so that each drag frame:
   - computes the same world-space delta: `mouseDeltaX() * scale` and `mouseDeltaY() * scale`, where `scale = m_camera.GetVisibleHeight() / viewH`;
   - checks whether the selected index differs from the stored index, or whether the object's current X/Y differ from the last written X/Y. Compare components exactly. If so, reinitialize the unsnapped position from the current object;
   - adds the delta to the unsnapped position;
   - writes either `snapWorld(unsnapped)` or the unsnapped position to `object.position.x/y`, depending on `m_snapToGrid`, and records what was written.
   Never write a snapped value back into the unsnapped position.
5. Reset the drag state wherever `m_dragging` ends: `newDocument()` (340), successful `loadDocument()` (364), `startPlay()` (405, 416), `stopPlay()` (438), UI capture/Play early return in `editViewport()` (496–501), empty-space press (526–527), release (532–536), `placeArchetype()` (657), and Delete (1038).
6. `undoEdit()` (610–622) and `redoEdit()` (624–636) restore the document without ending an active drag. After a successful undo or redo, invalidate the drag state so the next drag frame restarts from the restored object, even if the restored coordinates happen to equal the last written ones. Keep the existing undo gesture behavior.
7. Keep the Y-direction comment at line 546: `mouseDeltaY` is already Y-up.

### Edge cases

- **Click without dragging:** keep the press and release frames unchanged. A plain click must not snap an off-grid object or create an undo entry.
- **Off-grid starting object:** accumulate from its actual position. The default coin at (8, 2.2) is an example. The object should snap based on the total displacement from that start.
- **Negative coordinates:** keep the existing rounding formula for negative values.
- **Direction changes:** moving +0.6 and then -0.6 from 0 in small steps must end at 0.
- **Snap disabled:** write the accumulated position directly. If snap is toggled or the grid size changes mid-drag, the next update applies the current settings to the same unsnapped position.
- **Zoom:** keep converting each frame's delta with that frame's camera scale. Do not replace the delta-based drag with an absolute cursor position.
- **Zero delta:** preserve current behavior of applying the existing snap rule when an update runs with no movement.
- **Z coordinate:** do not change `object.position.z`.
- **Invalid selection:** keep the bounds check at lines 541–542.
- **Empty release or interrupted drag:** keep one undo entry per gesture that changed the document, and none if it returned to the start (`commitGesture()`, lines 580–589).
- **Failed load:** `loadDocument()` can return early (344–357). Leave any active drag unchanged in that case, as today.
- **Placement preview:** leave `placeArchetype()` and the drop preview snapping as they are.
- Compare vector components individually when exact equality matters. `Vector2f::operator==` is approximate (DE6-195).

### Tests to add

New file `UnitTests/Editor/Drag2DTests.cpp`, suite `Drag2D`:

- `Drag2D.SlowPositiveDragAccumulatesAndSnaps`: start at (0, 0), grid 1. After 4 steps of +0.12 X, expect still 0; after the fifth (0.60), expect 1.
- `Drag2D.SlowNegativeAndVerticalDragAccumulates`: same accumulation for negative X and both Y directions.
- `Drag2D.ReversingReturnsToStart`: many small steps forward and back return to the starting cell.
- `Drag2D.SplitsDragIndependentlyOfFrameCount`: one large delta and many small deltas with the same total (use exactly representable values such as 0.125) give the same result.
- `Drag2D.StartsFromOffGridPosition`: start at (8, 2.2), grid 1. A +0.25 Y move gives 2.45 unsnapped and snaps to 2; a further +0.125 gives 2.575 and snaps to 3.
- `Drag2D.SnapDisabledKeepsFractionalPosition`: fractional result is retained.
- `Drag2D.TogglingSnapUsesUnsnappedPosition`: drag with snap on, disable snap, and confirm the result uses the full accumulated position.
- `Drag2D.GridSizeChangeUsesCurrentStep`: change the step mid-drag and check the snapped result.
- `Drag2D.ExternalChangeAndNewDragRestart`: simulate an externally changed position or object index and confirm the next delta starts from the new position; reset and begin a second drag and confirm no state carries over.
- `Drag2D.NonPositiveStepDoesNotSnap`: preserve the existing helper behavior.

### Verification

- Run the Windows build commands above with `--gtest_filter=Drag2D.*:TranslateGizmo.*:UndoStack.*`.
- In `Sandbox2DEditor`, with **Snap to grid** on, slowly drag the coin across two or three cells in small movements. It should advance cell by cell and follow the cursor's total movement. Repeat left/down into negative coordinates, at a zoomed-in camera, and with **Snap to grid** off.
- Click an off-grid object without moving it; it must stay put. Undo and redo a drag; each drag should be a single undo step. Save and reopen to confirm the snapped position persisted.
- Use Ctrl+Z during a held drag and confirm the object continues from the restored position rather than jumping back to the old drag position.

---

## 2. DE6-194 — Grid rebuilds every frame when there are no minor lines

**Severity:** Should-fix (2D editor, performance)
**Branch:** `fix/de6-194-2d-grid-cache`

### What's wrong

- `Sandbox2DEditorApp::rebuildGridIfNeeded()`, `Sandbox2DEditor/Sandbox2DEditorApp.cpp:661-686`, decides the grid is unchanged only if `m_gridMinor.valid()` (lines 665–668).
- `buildGridLines()` (lines 155–183) puts a line in `major` when its index is a multiple of 4, otherwise in `minor` (lines 171–182). With grid size 1 and world bounds from (0, 0) to (0.25, 0.25), only the X=0 and Y=0 major lines exist. With inverted or zero-size bounds, lines 161–162 return with both meshes empty.
- In those cases every call releases any existing grid meshes with `deferRelease()` (670–673) and recreates the nonempty ones (678–681). `LineMesh::Create()` uploads GPU buffers and logs `LineMesh: ... verts, ... indices`.
- Callers are `onInit()` (1190), every edit update in `onUpdate()` (1270), and successful `undoEdit()` (618) and `redoEdit()` (632). None checks `m_showGrid`. Drawing already skips the grid when it is hidden or during Play (837).

### Fix steps

1. Add `EditorCore/Grid2D.h` with a CPU-only cache, for example `Dark::Grid2DCache`, containing a `bool built = false` and the grid size, world minimum, and world maximum used for the last build.
2. Give it operations equivalent to:
   - `needsRebuild(showGrid, size, min, max)`: false when `showGrid` is false; true when not yet built; otherwise true only if the stored key differs;
   - `record(size, min, max)`: store the key and set `built = true`;
   - `invalidate()`: set `built = false`.
3. Move `addGridLine()` and `buildGridLines()` (146–183) into this header, or into a small compiled helper if preferred, using `Assets/MeshData.h` for `LineMeshData`. Keep the algorithm unchanged so tests can use the real line builder. This move is limited to enabling tests; if you prefer a smaller change, moving only the cache decision is acceptable, but then the unit tests cannot cover line generation.
4. Replace `m_gridBuiltSize`, `m_gridBuiltMin`, and `m_gridBuiltMax` (`Sandbox2DEditor/Sandbox2DEditorApp.h:133-135`) with one `m_gridCache` member.
5. In `rebuildGridIfNeeded()`:
   - keep the minimum grid-size clamp (663–664) first, even when hidden, because snapping also uses `m_gridSize`;
   - return if the cache says no rebuild is needed;
   - keep the existing deferred release and creation;
   - call `record()` after every build, including builds that produce no minor lines, no major lines, or no lines at all.
6. In `onShutdown()` (1301–1324), invalidate the cache where the grid meshes are cleared (1318–1319).
7. Leave hidden grid meshes allocated until the grid is shown again and its key has changed, or until shutdown. Do not release and recreate them just because visibility toggled.

### Edge cases

- **First build:** `built` starts false, so the first visible call always builds.
- **Only major lines, only minor lines, or no lines:** all are valid cached results. With grid size 1 and bounds (1, 1) to (1.25, 1.25), only minor lines exist. With (4, 4) to (4.25, 4.25), only major lines exist. With inverted or equal bounds, neither exists.
- **Changing bounds or grid size:** each of the five key values must trigger exactly one rebuild. Compare each float component with `==`, as the current code does. Do not use `Vector2f::operator==`, which treats values within 0.1 as equal (DE6-195).
- **Transition between line types:** existing valid meshes must still be released through `deferRelease()`, which resets the mesh (`Render/LineMesh.cpp`). Don't release GPU buffers immediately; previous frames may still use them.
- **Hidden grid:** skip all grid work after the clamp. If bounds or grid size change while hidden, the first visible update rebuilds once. If nothing changed, showing the grid reuses the existing meshes. Don't update the cached key while hidden.
- **New or opened document:** these replace `m_doc`; the next update compares the new bounds with the cached key. No separate invalidation is required, but invalidating is harmless only if it still rebuilds once.
- **Play:** the grid is not drawn during Play. Returning to edit resumes the normal check.
- **GPU creation failure:** if a nonempty line set fails to create, log `DE_LOG_ERROR`, mark that key as attempted, and do not retry every frame. A change to the grid size or bounds, or invalidation, allows another attempt. Don't call `LineMesh::Create()` for an empty set.
- **Non-finite bounds:** existing code compares with `==`; NaN never equals itself. No change is required for this issue. If you handle it, keep the handling separate and minimal.

### Tests to add

New file `UnitTests/Editor/Grid2DTests.cpp`, suite `Grid2D`:

- `Grid2D.FirstBuildIsRequired`: a fresh cache needs a visible rebuild.
- `Grid2D.SameKeyDoesNotRebuild`: after recording a key, repeated checks return false.
- `Grid2D.EachKeyComponentInvalidates`: change grid size, min X, min Y, max X, and max Y one at a time; include a change of 0.01 to catch approximate comparison.
- `Grid2D.HiddenGridDefersRebuild`: hidden and never built returns false; hide, change the key, check while hidden, then show and expect one rebuild.
- `Grid2D.InvalidationForcesRebuild`: after `invalidate()`, the same key needs a rebuild.
- `Grid2D.CachesGridsWithoutMinorLines`: build lines for (0, 0)–(0.25, 0.25), assert major lines exist and minor lines are empty, record the key, and assert no rebuild.
- `Grid2D.CachesEmptyAndMinorOnlyGrids`: inverted bounds produce no lines; (1, 1)–(1.25, 1.25) produces only minor lines; both remain cached.
- `Grid2D.DefaultWorldHasMajorAndMinorLines`: (0, 0)–(96, 22) produces both.

If line generation is not moved out of the editor, keep the cache tests and cover line generation with the manual checks below.

### Verification

- Run the Windows build commands above with `--gtest_filter=Grid2D.*:UndoStack.*`.
- In `Sandbox2DEditor`, set **World min** to (0, 0), **World max** to (0.25, 0.25), and **Grid size** to 1. The major lines should appear and the log should show one `LineMesh:` entry for that build, with no new entries while idle.
- Repeat with **Grid size** 16, **World min** (0, 0), and **World max** (4, 4), which also produces only major lines. Then restore the default world and confirm a normal grid appears.
- Set **World max** below **World min**; no grid should draw, the old grid must disappear, and the log must stay quiet afterwards. Undo and redo those changes and confirm the correct grid returns with at most one rebuild per changed key.
- Hide the grid, change world bounds and grid size, and confirm no `LineMesh:` log appears. Show the grid and confirm one rebuild with the latest settings. Toggle visibility again without changes and confirm no rebuild.

---

## 3. DE6-185 — Remaining glTF memory amplification

**Severity:** Should-fix (Security / glTF), partially fixed in `fbbe71b`
**Branch:** `fix/de6-185-gltf-aggregate-limits`

### Limits that must not change

Keep these values from `Assets/GltfLoader.h:73-76` exactly:

- `kMaxGltfFileBytes = 64ull * 1024ull * 1024ull` (64 MiB)
- `kMaxGltfAccessorCount = 1u << 20` (1,048,576)
- `kMaxGltfNodes = 65536`
- `kMaxGltfNodeDepth = 256`; a deeper node chain fails the load.

Also keep the existing morph limits in `Assets/GltfLoader.cpp:38-41`: at most 4096 animation keys, the first 256 morph targets retained per primitive, and a morph weight channel skipped if the mesh has more than 4096 targets.

### What's wrong

- `pushMorphWeightChannel()`, `Assets/GltfLoader.cpp:739-820`, computes `expected = inAcc->count * groups * fileTargets` at line 780 and allocates `std::vector<float> raw(expected)` at line 781. The output accessor is first examined by `cgltf_accessor_unpack_floats()` at line 782. Locally, those factors allow up to 4096 × 3 × 4096 = 50,331,648 floats (192 MiB, about 201 MB). Lines 799–814 then pack the data down to 256 targets when needed.
- **Correction to the review:** the Dec 28 top-priorities list says the accessor-count cap bounds this allocation, while the status table says it does not and presents 201 MB as still reachable. In the public path, `parseGltfFile()` calls `cgltf_validate()` (`Assets/GltfLoader.cpp:1237`) and `gltfGraphWithinLimits()` (1244). `cgltf_validate()` requires the weights output count to equal input count × targets × interpolation groups (`third_party/cgltf/cgltf.h:1739-1748`), and every accessor is limited to 1,048,576 elements (`Assets/GltfLoader.cpp:1094-1101`). So a file that reaches this point allocates at most 4 MiB for one such channel. The local precheck is still missing, and many channels can each repeat that allocation.
- **No total morph-delta budget:** `loadMorphTargets()` (672–710) keeps up to 256 targets per primitive and unpacks POSITION, NORMAL, and TANGENT deltas through `readMorphVec3()` (658–670). `unpackVec3()` (234–245) allocates a temporary float array plus the output array. A sparse accessor, or an accessor with no buffer view, can declare up to 1,048,576 elements in a tiny file. 256 targets × 3 arrays × 1,048,576 × 12 bytes is 9 GiB for one primitive.
- **Repeated use of the same data:** `walkSceneNodes()` extracts every primitive of a mesh for each node that references it (1149–1186). `parseGltfFile()` has a fallback that extracts all meshes if the scene produced no primitives (1292–1305). Base positions, indices, normals, UVs, and tangents are therefore also unpacked repeatedly (`extractPrimitive()`, 983–1083; unpack helpers, 234–296).
- **Repeated animation data:** `loadClips()` (822–949) can unpack the same input and output accessors for every channel. Translation, rotation, and scale channels allocate `raw(expected)` at lines 889–892, also before examining the output accessor.

### Fix steps

Add the following per-load budgets as named constants beside the existing limits in `Assets/GltfLoader.h`. These new values are proposed defaults for this plan; they do not replace any of Travis's limits.

| Constant | Proposed value | Covers |
|---|---|---|
| `kMaxGltfMorphDeltaBytes` | 256 MiB | All morph POSITION, NORMAL, and TANGENT delta arrays across every extracted primitive |
| `kMaxGltfMeshDataBytes` | 512 MiB | Non-morph vertex attributes, indices, and skinning data across every extracted primitive |
| `kMaxGltfAnimationBytes` | 128 MiB | Animation key times and values across all clips |

1. **Validate the morph weight output before allocating.** After line 780, compute sizes in `uint64_t` after confirming the existing input bounds. Check that `outAcc` is non-null, `outAcc->type == cgltf_type_scalar`, `outAcc->count == expected`, and `expected <= kMaxGltfAccessorCount`. On failure, reuse the existing log messages at lines 784–789 (error for CUBICSPLINE, warning otherwise) and skip the channel. Only then allocate `raw`. Do the same precheck for translation, rotation, and scale channels before line 891: the output accessor must exist and `cgltf_num_components(outAcc->type) * outAcc->count` must equal `expected`, checked without overflow. Keep the existing unpack calls and finite-value checks.
2. **Add one budget object per load.** Define a small struct, for example in `Assets/GltfLoadBudget.h`, with three `uint64_t` counters and a failure flag. Create it in `parseGltfFile()` and pass it by reference through `walkSceneNodes()` (both calls: 1269 and 1284), the fallback loop (1292–1305), `extractPrimitive()`, `loadMorphTargets()`, `loadClips()`, and `pushMorphWeightChannel()`. Do not use static or global counters; models can load concurrently.
3. **Budget check helper.** Provide a method that takes a count, bytes per element, category, and limit. Check multiplication overflow, then check `bytes <= limit - used`, and only then add to `used`. Allow equality with the limit. On failure, set the failure flag, log `DE_LOG_ERROR`, and leave the counter unchanged. Charge before allocating.
4. **Morph deltas.** In `loadMorphTargets()`, for each present POSITION, NORMAL, and TANGENT accessor among the retained targets:
   - if the accessor type is not VEC3 or its count differs from `vertexCount`, preserve the existing behavior of `readMorphVec3()`, which clears that array and returns false without allocating;
   - otherwise charge `vertexCount * sizeof(Math::Vector3f)` to the morph budget, then call `readMorphVec3()`.
   - Charge every occurrence, even when several targets or nodes reference the same accessor, because each occurrence stores its own array.
5. **Base mesh data.** In `extractPrimitive()`, before each unpack, charge:
   - POSITION: count × `sizeof(Math::Vector3f)`;
   - indices: index accessor count × `sizeof(uint32_t)`, or `vertexCount × sizeof(uint32_t)` when there is no index accessor;
   - NORMAL, TEXCOORD_0, and TANGENT: the accessor's decoded size when unpacked;
   - generated normals, UVs, or tangents: the generated size, if they were not already charged as authored data;
   - joint and weight arrays when the primitive is skinned, before `unpackInfluences()` allocates them (429–430).
   To avoid paying to unpack mismatched optional attributes, check whether an optional accessor's count equals the position count before unpacking it; if not, use the existing fallback. Preserve current fallback behavior otherwise. For generated data, charging an estimate based on `vertexCount` is sufficient.
6. **Animation data.** Charge `inAcc->count * sizeof(float)` before `unpackAnimTimes()` allocates times, and charge `expected * sizeof(float)` before allocating channel values, for both morph weight channels and transform channels. Charging the full morph weight array before repacking is conservative and bounds the temporary allocation too.
7. **Failure policy.** If any aggregate budget is exceeded, fail the entire load. Make `extractPrimitive()`, `loadMorphTargets()`, and the animation functions stop as soon as the failure flag is set, without treating a budget failure as a missing optional attribute and generating a fallback. Propagate the failure to `parseGltfFile()`, free `data`, clear `out`, and return `false`, like the existing failures at 1270–1274. Do not run the fallback mesh loop after a budget failure.
8. Count every charge cumulatively, including charges for primitives that later fail for another reason. This bounds repeated decoding work as well as retained memory. Don't refund and don't reset the counters between nodes.

### Edge cases

- **Sparse and buffer-view-less accessors:** charge by the declared accessor count, not by the number of sparse entries. Valid sparse morph targets and sparse weight animations must still load when within budget.
- **Normalized integer morph weights:** keep accepting any component type cgltf currently converts to float; only require the SCALAR accessor type.
- **Non-scalar weights output:** glTF requires SCALAR for morph weights. Rejecting a non-scalar output is slightly stricter than the current unpack call, which accepted a flattened accessor if it supplied enough floats. Mismatched counts already fail the whole file in `cgltf_validate()`.
- **More than 256 morph targets:** only the first 256 delta targets are loaded; charge only those. Weight animations still unpack the full file target count before repacking, subject to the accessor cap.
- **LINEAR, STEP, and CUBICSPLINE:** cubic uses three groups per key. Keep validating against the full number of targets in the file.
- **Empty morph target:** an empty target object contributes no delta bytes.
- **Exactly at a limit:** allowed. One byte or one element over fails.
- **Instancing:** two nodes using the same mesh count twice.
- **No scene, or a scene with no primitives:** the fallback extraction uses the same budget.
- **Separate loads:** a second call to `parseGltfFile()`, including one after a failed load, starts with fresh counters.
- **Invalid optional morph data:** non-finite morph data is still skipped with the existing warning. If it was charged before reading, keeping the charge is acceptable under the cumulative rule.

### Tests to add

Put loader tests in `UnitTests/Assets/GltfLoaderTests.cpp`, reusing `writeTempGltf()`, `appendF32()`, `base64Encode()`, and the fixtures `makeMorphFaceGltf()` (1002) and `GltfLoader.SparseAccessorCountOverCapIsRejected` (1111).

- `GltfLoader.MorphWeightsWrongTypeSkipsChannel`: change accessor 5 of `makeMorphFaceGltf(true)` to VEC2. Extend the buffer and buffer view to hold two VEC2 values so `cgltf_validate()` passes. Assert the mesh loads with no weights channel.
- `GltfLoader.MorphWeightsWrongCountFailsValidation`: assert that changing accessor 5's count makes `parseGltfFile()` return false and leaves the model empty.
- `GltfLoader.SparseMorphWeightsAndCubicCurvesLoad`: load valid sparse scalar weights and a valid CUBICSPLINE channel; assert the sampled or stored values.
- `GltfLoader.MorphWeightsOver256TargetsArePacked`: 257 or more targets, valid weights; assert 256 targets and correctly packed channel values.
- `GltfLoader.SparseMorphDeltasWithinBudgetLoad`: a primitive with sparse POSITION, NORMAL, and TANGENT morph deltas under the budget loads with the right values.
- `GltfLoader.MorphDeltaBudgetAcrossInstancesFailsLoad`: make a non-indexed primitive whose POSITION and 11 morph targets use zero-filled VEC3 accessors (no `bufferView`) with 1,048,576 vertices. Each instance stores 132 MiB of morph deltas. Reference that mesh from 2 nodes (264 MiB) and assert false and an empty model. Load the same file with one node and assert success.
- `GltfLoader.MeshDataBudgetAcrossInstancesFailsLoad`: a non-indexed primitive with 1,048,576 zero-filled vertices and no morphs, repeated enough times to exceed 512 MiB. Assert failure and an empty model.
- `GltfLoader.AnimationBudgetAcrossChannelsFailsLoad`: one morph or translation animation output near the accessor cap, repeated across separate animations until the animation budget is exceeded. Assert failure and an empty model.
- `GltfLoader.BudgetResetsBetweenLoads`: after a failed over-budget load, parse a small valid morph file and assert success.

To keep the default test run lighter, add unit tests for the budget helper in a new `UnitTests/Assets/GltfLoadBudgetTests.cpp`:

- `GltfLoadBudget.AllowsExactLimitAndRejectsExcess`
- `GltfLoadBudget.RejectsMultiplicationOverflow`
- `GltfLoadBudget.CategoriesAreIndependent`

The integration tests are still needed to prove the checks are wired into every extraction path. If running all of them is too expensive, keep at least one integration test for morph deltas and one for mesh data, and include the no-scene fallback by using a file without scenes for one of them.

### Verification

- Run the Windows build commands above with `--gtest_filter=GltfLoader.*:GltfLoadBudget.*:AnimSampler.*:CpuModel.*`. The `Sandbox2DEditor` build is not required for this issue.
- Run the existing `GltfLoader.LoadsMorphTargetsAndWeightCurve`, `GltfLoader.MorphDefaultsComeFromTheMeshWhenTheNodeOmitsThem`, `GltfLoader.SparseAccessorCountOverCapIsRejected`, `GltfLoader.DeepNodeChainIsRejected`, and `GltfLoader.OversizeFileIsRejected` unchanged.
- Load `content/models/human.gltf`, `wiggle.gltf`, `wolf.gltf`, and any larger external models Travis normally uses. Confirm they still load and morphed or animated models still animate.
- Inspect `git diff -- Assets/GltfLoader.h Assets/GltfLoader.cpp` and confirm the existing caps listed at the start of this section are unchanged, and that every new allocation is preceded by its size check.

---

## Not in this plan

Older should-fix issues that the Dec 28 review still lists as open or partial. No work is requested for these here.

- **DE6-004** (partial): quest runtime remains in `SandboxApp`, which was originally a 5.9k-line god file.
- **DE6-005** (partial): the Camouflage effect still copies the screen.
- **DE6-006** (partial): per-object and per-pipeline shader-visible heaps; heaps switch on every bind.
- **DE6-009** (partial): no device-lost recovery; a failed Present ends the loop.
- **DE6-150** (open): no CI builds or tests pull requests. This plan does not add CI files.
- **DE6-163** (partial): some resources still bypass D3D12MA, and buffer helpers are duplicated.
- **DE6-164** (open, on hold by Travis): `Sandbox` and `Editor` duplicate frame assembly. Leave it on hold.
