# DE6-006 descriptor heaps

Steps B–E moved per-material, per-texture, per-terrain-tile, and the per-frame heaps that run with the frame onto the Renderer-owned `DescriptorRingHeap`. That heap is the one shader-visible CBV/SRV/UAV heap for those draws. `Renderer::descriptorRing()` and `frameDescriptorRing()` return it.

`RgExecutor::passBegin` binds it on a converted pass (`!ctx.ownBarriers()`, `Render/RgExecutor.cpp:81-84`). `Renderer::beginFrame` calls `pumpDeferredReleases` (`Render/Renderer.cpp:601`) and retires completed frame-region slots (`Render/Renderer.cpp:610-611`). It does not bind the heap. A list that was just `Reset` has no heap until something binds the ring.

Line numbers are from a `SetDescriptorHeaps` search after the migration, and from the bind and free sites read in the same pass. Step A’s old line numbers are not repeated.

`UnitTests/Particles/ParticleDepthWarpTests.cpp:352` is the only call under `UnitTests`. It was left alone.

## Remaining `SetDescriptorHeaps` outside UnitTests

11 calls.

| File | Function | Line | Status |
| --- | --- | --- | --- |
| `Render/DescriptorRingHeap.cpp` | `DescriptorRingHeap::bind` | 113 | Kept. This is the ring bind. Every other production draw uses `ring->bind`, which lands here. |
| `Render/InstanceCull.cpp` | `InstanceCull::dispatch` | 500 | Fallback only, inside `if (!ring)`. Production stores the ring in `ShadowFeature::setFrame` (`Render/ShadowFeature.cpp:377-381`) and the shadow worker binds it after `Reset` (`Render/ShadowFeature.cpp:175-176`). A null ring keeps the private shader-visible heap so a dispatch with no renderer still clears. |
| `Render/InstanceCull.cpp` | `SkinnedInstanceCull::dispatch` | 1134 | Same null-ring fallback as the static dispatch. |
| `Terrain/FoliagePipeline.cpp` | `FoliagePipeline::recordCull` | 1365 | Fallback only, in the `else` of `m_renderer->descriptorRing()`. Production culls through `frameTable` (`Terrain/FoliagePipeline.cpp:1353-1359`). A null renderer keeps the private heap so a cull recorded without a `Renderer` still runs. |
| `Ui/ImGuiHost.cpp` | `ImGuiHost::render` | 515 | Left. The host binds `m_impl->srvHeap`, then `ImGui_ImplDX12_RenderDrawData`. `SrvDescriptorAllocFn` / `SrvDescriptorFreeFn` (`Ui/ImGuiHost.cpp:416-424`) pin slot 0 of that heap. The backend in this tree does not call `SetDescriptorHeaps`. |
| `Render/GpuIbl.cpp` | `DrawCubeFaces` | 89 | Left. Load-time IBL bake on `m_pipeline.commandList()` from `resetCommands`, not the frame list. |
| `Render/MipGenerator.cpp` | `MipGenerator::record` | 159 | Left. `generateTextureMips` records on a fresh direct upload list at load. |
| `Terrain/TerrainGen.cpp` | `GpuErode` | 621 | Left. Terrain generation on `TerrainErosionPipeline::commandList()` after `resetCommands`. Binds `pipeline.heap()` to clear water, flux, and sediment. |
| `Terrain/TerrainErosionPipeline.cpp` | `TerrainErosionPipeline::bindCommon` | 175 | Left. Same erosion list. Binds that heap once per thermal and hydraulic dispatch. |
| `Media/LoadingScreen.cpp` | `LoadingScreen::draw` | 355 | Left. `pumpSplashFrame` has no graph, so the ring is not bound. This is the splash heap (`m_srvHeap`) for the logo and font. |
| `Media/LoadingScreen.cpp` | `LoadingScreen::draw` | 398 | Left. When the movie covers the logo, `m_movie->draw` binds the ring (`Media/MoviePresentPipeline.cpp:126`). This call puts `m_srvHeap` back for the splash draws that follow. |

## Former sites now on the ring

| Former site | Now |
| --- | --- |
| `GpuMaterial::bind` | Persistent range of `kSrvCount` (6): albedo, normal, orm, emissive, uv, and a shadow slot left empty until `setShadowSrv`. `GpuMaterial::bind` (`Render/GpuMaterial.cpp:48-50`) sets the root table and does not set heaps. Re-pack releases the old range through `PersistentSrvTable::allocate`. The material no longer owns a shader-visible `PackedSrvHeap`. |
| `Texture2D::bind` | One persistent slot copied from `cpuHandle()` when creation has a `Renderer`. `Texture2D::bind` (`Render/Texture2D.cpp:643`) sets the root table. A UAV bake created with only a device has no ring slot; `bind` returns without a table. The debug albedo switch patches material and terrain tables after the existing GPU drain. It does not retarget this slot. |
| `BindTerrainSrvTable` | Resident tiles pass a `PersistentSrvTable` of 14 slots. `BindTerrainSrvTable` (`Terrain/Terrain.cpp:27-34`) binds that table when it is valid, and otherwise `TerrainMaterial::bind`. |
| `TerrainMaterial::bind` | The material table is a persistent 14-slot range (`Terrain/TerrainMaterial.cpp:407` binds it). `copyLayerSampling` writes ring slots. `setLayerSamplingRaw` still drains with `waitForGpu` before that write. |
| `InstanceCull::dispatch` and `SkinnedInstanceCull::dispatch` | With a ring, the clear UAV is created in the CPU descriptor and copied with `frameTable` (`Render/InstanceCull.cpp:531` and `:1165`). A table whose `ptr` is 0 skips that view. `SetDescriptorHeaps` runs only on the null-ring fallback above. |
| `FoliagePipeline::recordCull` | With a ring, the counter and cursor CPU UAVs are each copied with `frameTable`. Either `ptr == 0` returns before the dispatch. `SetDescriptorHeaps` runs only on the null-renderer fallback above. The shadow worker has already bound the ring. |
| `MoviePresentPipeline::draw` | One persistent ring slot per present SRV. `draw` binds the ring (`Media/MoviePresentPipeline.cpp:126`) and sets that GPU handle. A missing ring or a zero `frameSrv` returns before the draw. |
| `MovieFrameTexture::convertNv12` | Records on `beginTexUpdateDirect`. Y, UV, and the slot UAV are one 3-descriptor `frameTable` (`Media/MovieFrameTexture.cpp:448-450`). A missing ring or `ptr == 0` returns before the list is used. The list then binds the ring (`Media/MovieFrameTexture.cpp:464`). |
| `RmlRender::RenderGeometry` | `RmlRender::begin` binds the ring once (`Ui/RmlUiRender.cpp:468-469`). Generated copy textures keep a CPU-only heap and one persistent ring slot. The draw sets that GPU handle. Other geometries use `Texture2D::bind`. |
| `RmlRender::drawFull` | Layer and mask SRVs stay on a `FLAG_NONE` heap and are copied with `frameTable` each draw (`Ui/RmlUiRenderLayers.cpp:894-904`). A zero `ptr` returns before the draw. The ring is already bound from `begin`. |

Callers that bind the ring once on a list `passBegin` does not own:

- Shadow worker, after a successful list `Reset` (`Render/ShadowFeature.cpp:175-176`), before cull and material draws.
- `Sandbox2DApp::onRender`, once before the sprite pipe (`Sandbox2D/Sandbox2DApp.cpp:1009-1010`).
- `Sandbox2DEditorApp::drawWorld`, once after the early-out (`Sandbox2DEditor/Sandbox2DEditorApp.cpp:820-821`).
- `MainMenu::draw`, once before the first rect or label (`Ui/MainMenu.cpp:640-641`).
- `RmlRender::begin`, once for the white texture and later Rml draws (`Ui/RmlUiRender.cpp:468-469`).

Blood splats draw in the converted Particles pass. `passBegin` has bound the ring, and material binds no longer replace it.

A full frame region makes `frameTable` return a GPU handle with `ptr == 0` and log once (`Render/DescriptorRingHeap.cpp:121-128`). Those paths skip the draw or the clear instead of binding that handle.

## Persistent frees

`PersistentSrvTable` owns a persistent range. `release` and the destructor call `Renderer::deferFreeDescriptors` (`Render/PersistentSrvTable.cpp:65-69`). That queues `{offset, count}` on the ring against `nextGraphicsSignal()` (`Render/Renderer.cpp:1104-1108`). `DescriptorRing::kInvalid` and a count of 0 are not queued (`Render/DescriptorRingHeap.cpp:71-74`).

`Renderer::pumpDeferredReleases` collects the completed graphics fence and `freePersistent`s ranges whose fence is already complete (`Render/Renderer.cpp:1116-1121`, `Render/DescriptorRingHeap.cpp:78`). `beginFrame` pumps before the frame records new work.

The same queue is used by movie present slots (`Media/MovieFrameTexture.cpp` `clear`), Rml copy textures (`Ui/RmlUiRender.cpp` `releaseTex`), and terrain tiles. `TerrainGrid::unregisterTileHeap` unregisters the shadow slot, `table.release()` defers the range, then `deferDestroyGpu` retires the tile’s `PackedSrvHeap` metadata (`Terrain/TerrainGrid.cpp:776-786`). The comment at `Terrain/TerrainGrid.h:190-191` records that the ring range waits for in-flight lists.

`GpuResourceCache::setShadowSrv` and `setAlbedoSamplingRaw` still `waitForGpu` before writing a live ring slot. A table allocated in the same pack may copy the current shadow without that drain, because it has not been submitted.

A free recorded after `waitForGpu` uses the next graphics fence value, which has not been signaled yet. Shutdown does not collect that entry. The heap is destroyed with the renderer, and the range goes with it. The GPU is already idle on that path.

## `PackedSrvHeap`

The type stays. `PackedSrvHeapTests` still construct one and call `packFromCpuHandles`, `copyShadow`, and `copySplat`. Each resident tile still stores a `PackedSrvHeap` for splat and shadow slot metadata (`splatSlot` 12, `shadowSlot` 13, `srvCount` 14) and does not create a D3D heap for it. `registerPackedHeap` stays on `GpuResourceCache`. Production materials and terrain tables no longer pack a shader-visible heap.
