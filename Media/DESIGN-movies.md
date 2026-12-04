# DESIGN-movies.md — Movie pipeline (`MoviePlayer`)

| Field | Value |
| --- | --- |
| **Status** | Implemented (describes `Media/Movie*` as in the tree) |
| **Area** | `Media/MoviePlayer`, `MovieDecodeWorker`, `MovieDecodeControl`, `MovieFrameQueue`, `MovieSource`, `MovieClock`, `MovieFrameTexture`, `MoviePresentPipeline`, `MovieAudioPack`, `MoviePath` |
| **Audience** | Anyone changing movie playback, its threading, or its audio clock |

This file records the rules the code already follows. If the code and this file disagree, the code wins; fix the file.

## Pieces

| File | Role |
| --- | --- |
| `MoviePlayer` | Present side. Main-thread API (`open`, `play`, `pause`, `stop`, `seek`, `tick`, `draw`, `close`). Does not own the host (`MovieHost`: renderer, audio, assets; filled by a callback on every call). Owns the queue, the control, and the worker. |
| `MovieDecodeWorker` | The `MovieDecode` thread. Joins the COM multithreaded apartment, starts Media Foundation, and is the only caller of `IMFSourceReader`. Takes commands from `MovieDecodeControl` and fills `MovieFrameQueue`. Never touches the renderer. Calls the audio system only with no lock held. |
| `MovieDecodeControl` | Commands from the present side, the open handshake, and seek / play events. |
| `MovieFrameQueue` | The three video slots, the audio packet queue, the epoch, the end-of-stream flags, and the stream sink the worker submits PCM to. |
| `MovieSource` | Media Foundation reader. Reports hardware (NV12 on the GPU) or software (BGRA) frames and audio. |
| `MovieAudioPack` | Repacks decoded audio into int16 stereo packets of 960 frames. 5.1 is mixed down and the LFE channel is dropped. |
| `MovieClock` | Pure functions: `evaluateMovieClock`, `selectMovieFrame`, `movieAudioSeconds`, `movieAudioDrained`. No state, so they are unit tested. |
| `MovieFrameTexture` | The GPU texture the player draws from: BGRA upload, or NV12 planes plus a convert pass. |
| `MoviePresentPipeline` | The draw pass. The caller has already tonemapped; this pass does not. |
| `MoviePath` | `moviePathStatus`: virtual-path precheck and extension allow-list (before any mount join), then resolve to a non-empty regular file under a mount. Also the coded-size predicates. |

## Threads and the locks

The main thread calls the public API and `tick` / `draw`. One decode thread (`MovieDecode`) is created on the first `open`, joins the COM multithreaded apartment, starts Media Foundation, and runs commands from `MovieDecodeControl`. Nothing else decodes.

Three leaf locks, never nested, and never held while calling the audio system, the renderer, or the host:

- **`MovieFrameQueue`** (queue lock and condition variable): the three video slots, the audio packets, the epoch, the end-of-stream flags, `hasAudio`, `streamDropped`, the sink and stream id, and the decode counters. A fill for an older epoch is refused.
- **`MovieDecodeControl`** (control lock and condition variable): the command queue, the open handshake, and events. Shutdown, `dropReader`, the live generation, the seek serial, and the command count are atomics, so the pump's queue-wait predicate can read them without this lock. After a change the decode thread may wait on, `queue.notify()` runs with the control lock already released, so no wakeup is lost.
- **`MoviePlayer` stats lock**: present counters (`framesPresented`, `framesDropped`, `audioUnderruns`, `audioBuffersQueued`, `clockSeconds`, `lastPresentPts`). Main-thread state (`m_state`, the clock anchors, the presented-slot bookkeeping) is touched only on the main thread and needs no lock.

Rules that keep the locks small:

- Never call the host callback, the audio system, or the renderer with any of these locks held. Copy the pointer and stream id, release the lock, then call (`pull`, `drainAudio`, `submitAudio`).
- Every lock hold is short and bounded; the decode thread waits on the queue condition variable, never on a file read, while holding a lock. The reader call runs outside the locks.
- Wake the decode thread with `queue.notify()` after changing a slot, the audio queue, the stream, or a control flag it waits on.

## Commands, generations and epochs

`MovieDecodeControl` takes `Open`, `Seek` and `Shutdown` commands (`startOpen`, `startSeek`, `requestShutdown`). A new `Open` drops queued seeks and is always appended, so the queue can grow past 8. A new `Seek` replaces a queued seek; if none is queued and the queue is already at 8, the seek is dropped. `Shutdown` is always appended.

- A **generation** identifies one `open`. `close()` retires the live generation, so a worker result for an old generation (`publishOpen`, `postSeekResult`, a decode loop) sees the mismatch and stops.
- An **epoch** identifies one stretch of continuous decode. `open` and every seek bump it (`queue.beginEpoch`). Video slots and audio packets carry the epoch they were decoded in. The main thread ignores and discards packets from an older epoch, so a seek never plays stale audio or picture.
- A **seek serial** matches a `SeekDone` / `SeekFailed` event to the seek that asked for it. `postSeekResult` drops a result for an older generation or serial.

## Video slots and fences

There are three slots (`kVideoSlots`). A slot is `Free`, `Queued` (decoded, waiting), or `HeldByMain` (the main thread is presenting it). The queue owns the states.

1. The decode thread fills a `Free` slot (`fillVideo`) with a frame and its pts and marks it `Queued`. It reads only while a slot is free, and only for the current epoch.
2. `presentFrame` (main thread, from `tick`) calls `take`, which lets `selectMovieFrame` pick the frame for the target time, drops late frames (counted in `framesDropped`), and marks the chosen slot `HeldByMain`.
3. Software frames are uploaded as BGRA and the slot is `release`d at once.
4. Hardware frames carry a decode fence value. If the decode fence has not reached it, `requeue` returns the slot to `Queued` and the frame counts as dropped for this tick. Otherwise the NV12 planes are converted into the frame texture, and `markConverting` keeps the slot `HeldByMain` with the texture-update fence value that covers the convert. `reclaim` frees it once that fence completes.
5. A fence value of `UINT64_MAX` means the device was removed: the player enters `Failed`.

## Audio

Decoded audio becomes packets in the frame queue (cap `kAudioCap` = 8). The decode thread submits them to an XAudio2 stream voice itself (`drainAudio`, `kDecodeSubmitsPcm`), and waits 10 ms at a time (`kAudioCapWaitMs`) when the voice ring is full so it wakes without a voice callback. The main-thread `submitAudio` path is used only when the decode thread is not the submitter.

The voice is opened on the main thread (`openVoice`) when playback starts or a seek finishes, and the stream id is published with `queue.setStream`. If there is no audio system or the voice cannot open, the movie plays on the wall clock and logs once. `AudioSystem` calls happen outside every lock.

`runOpen` publishes `hasAudio` onto the queue before the open ack. After the ack, only the decode thread changes it (a dropped audio track sets it false). The present side must not restore it from the snapshot taken at `publishOpen`.

## Clock

`tick(dt)` ignores `dt`.

- While the stream voice is open and its sample counter is moving, audio is the master: `audioSeconds = seekOrigin + (samplesPlayed − segmentBase) / sampleRate`, and the picture target is `audioSeconds − 30 ms` (`kMovieAudioLeadSeconds`).
- When the voice is drained (source end-of-stream submitted and no buffers left) or the stream stops, the clock switches to `steady_clock` anchored at the last audio time, minus paused time, with no lead.
- A silent movie uses the wall clock from the start.

## States and failure

`Closed → Opening → Ready → Playing ⇄ Paused`, `Seeking` (seek, stop, loop restart), `Ended`, `Failed`. `blocksWorld()` is true while Playing, Paused, Seeking, and while an Ended movie is still fading out (0.25 s).

`Failed` is entered on: device lost or removed, a texture upload or NV12 convert failure, a seek that exceeds 3 s, a seek whose source is missing or whose `setPosition` is not `Ok` (posted as `SeekFailed`, with no log line), a decode error (`PlayFailed`), or no new picture for 2 s while video is still expected. It stays until `close()`; `seek` / `play` / `stop` return without leaving `Failed`.

`open()` blocks the main thread while the decode thread opens the file and prerolls (3 video frames and 80 ms of audio, or a 0.4 s budget once one frame is decoded), with a 0.5 s cap on the wait (`waitOpen`). A timeout retires the generation, clears queued frames, and returns `DecodeError`; a later `open` can retry. If the present side cannot adopt the GPU resources, it calls `dropReader` so the worker closes the reader.

`close()` calls `requestShutdown`, joins the decode thread, then `resetAfterJoin`, stops the stream voice, releases the NV12 resources through the renderer's deferred release, and resets the queue and present counters.

## Not covered

- The loading screen and Sandbox presenters call this API; their rules are in `Render/DESIGN-loading-screen.md`.
