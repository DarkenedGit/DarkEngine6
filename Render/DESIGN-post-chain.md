# Post chain: pass order, formats and history

| Field | Value |
|-------|-------|
| **Status** | Implemented. Describes `SceneRenderer::addPostPasses` as it is. |
| **Date** | 2026-12-04 |
| **Depends on** | Render graph histories (`Render/GraphTargets.h`, `Render/TemporalHistory.h`), `FrameView::holdTemporal`, `Render/FrameComposer.cpp`. |
| **Area** | `Render/SceneRenderer.cpp` (`addPostPasses`, `requestHistories`), `Render/TaaPipeline.*`, `Render/MotionBlurPipeline.*`, `Render/BloomPipeline.*`, `Render/TonemapPipeline.*`, `Render/AutoExposure.*`, `content/shaders/Taa.hlsl`, `content/shaders/MotionBlur.hlsl` |

This is the one place that says what runs between the lit HDR image and the back buffer, which target each step reads and writes, and who owns the temporal history. Auto-exposure has its own note (`DESIGN-auto-exposure.md`); this note does not repeat its meter maths.

## Pass order

`addPostPasses` runs while `execute()` builds the graph. Each step is its own graph pass with declared uses; the graph plans the barriers. A step whose feature is off, or whose target is missing, is simply not declared, and the steps after it still run.

| # | Graph pass | Reads | Writes | Runs when |
|---|------------|-------|--------|-----------|
| 1 | `Post.AutoExposure.*` | HDR | readback slot (compute meter: histogram, 1x1 result) | the host asks for a meter, the pass is not disabled, and `canMeter` holds |
| 2 | `Post.Bloom.Extract/Down/Up/Composite` | HDR | bloom mips, then HDR (additive composite) | bloom is valid and not disabled |
| 3 | `Post.Taa` | HDR, TAA history (prev), velocity, depth | Post, TAA history (curr) | `wantsTaa`, a history pair, a Post target and a velocity target exist |
| 4 | `Post.MotionBlur` | the colour of the chain (see below), velocity, depth | the other colour target | motion blur on, not disabled, valid, velocity and Post exist, and **not** `holdTemporal` |
| 5 | `Post.AutoExposure.Readback` | meter result, histogram | none (side effect: copy to CPU-readable slot) | compute meter only; declared just before Tonemap |
| 6 | `Post.Tonemap` | HDR or Post, depth | back buffer | always, and last |

Where the colour lives after each step:

```text
with TAA:     HDR --TAA--> Post --MotionBlur--> HDR     Tonemap reads Post when MotionBlur is off, HDR when it is on
without TAA:  HDR --MotionBlur--> Post                  Tonemap reads Post
neither:      HDR                                       Tonemap reads HDR
```

`usedPostHdr` records which one Tonemap reads and is written into `TonemapSettings::usePostHdr`. Motion blur after TAA writes back into scene HDR, so Tonemap then reads HDR; the TAA history was already written by step 3, so the blur is never accumulated into the history.

Post is imported when it is registered (no transient heap). With a transient heap, its first writer (TAA, or motion blur without TAA) creates it for the frame. With neither writer there is no Post.

## Formats

| Target | Format | Notes |
|--------|--------|-------|
| Scene HDR (`DE.HdrColor`) | `R16G16B16A16_FLOAT` | linear Rec.709, unexposed |
| Post (`kPostName`) | `R16G16B16A16_FLOAT` | same format as HDR so TAA and motion blur are interchangeable sources |
| TAA history | `R16G16B16A16_FLOAT` | `colorTargetDesc(..., TargetSize::OutputFloor, ...)` in `requestHistories`; ping-pong pair owned by the graph |
| Velocity (`DE.GBuffer.Velocity`) | `R16G16_FLOAT` | UV delta, current minus previous. Sky has no velocity written; TAA and motion blur rebuild it from `invViewProj` and `prevViewProj` when the depth is sky |
| Back buffer | the swap chain's format | Tonemap output (sRGB encode or ACES, see color management) |

## TAA

- `Post.Taa` is a full-screen pixel pass with two render targets: Post (consumed this frame) and the history (read next frame). Both get the same colour.
- Jitter: an 8-sample Halton(2,3) sequence in `[-0.5, 0.5]` pixels, applied to the camera in `beginCameraFrame` only when `wantsTaa`.
- Resolve: reproject the history with the velocity, clamp it to the min/max of the 3x3 neighbourhood of the current frame, blend `0.1` of the current frame. A reprojection that leaves `(0, 1)` in either axis takes the current frame (weight 1).
- Reset (`TaaSettings::reset`): the shader returns the current frame and ignores the history. SceneRenderer sets it when the graph reports no valid previous history (`!taaHistory.prevValid`, or `b.prev(TaaHistory)` is invalid). The descriptor table still needs a view in the history slot, so on reset it is filled with the other ping-pong slot's SRV, which is not read.

## History ownership and reset rules

The graph owns every temporal history (TAA, GTAO, SSR). `requestHistories` asks for a history only for a pass that can run this frame; a feature that is off holds no history memory, and its history is invalid the first frame it comes back.

A history's previous image is invalid (`prevValid == false`) after:

1. first use, or the feature coming back after being off;
2. a resize or format change;
3. `invalidateHistory()` (for example `SceneRenderer::m_discardHistory`);
4. a frame in which the pass that writes it did not run. Every step that skips its write calls `markHistoryUnwritten(history, name)`, so the next frame does not read stale colour. `addPostPasses` does this when HDR, depth or the swap image is missing, and when TAA is not declared.
5. `FrameView::holdTemporal`, see below.

GTAO and SSR add their own reset when the previous view-projection is missing (`!m_havePrevViewProj`) or, with TAA on, when the TAA history itself has no valid previous image, so they do not blend against a camera that jumped.

### holdTemporal

A strobe-like frame (a game pulse) must not feed any filter. `FrameComposer::begin` calls `invalidateHistory()` on a held frame **and on the frame after it** (`m_holdNext`), so every graph history is invalid for both. SceneRenderer additionally skips motion blur on the held frame itself (step 4 requires `!holdTemporal`), so the strobe is not smeared along the velocity. The frame after the hold blurs normally; its histories are reset, not its blur.

## Not covered here

Bloom's mip chain, the compute meter and exposure adaptation (`DESIGN-auto-exposure.md`), tone curves (`DESIGN-color-management.md`), and the host's choice of passes before Post (`FrameFeatures`, `docs/plans/DarkEngine6-render-graph-plan.md`).
