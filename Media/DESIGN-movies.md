# DESIGN-movies.md — Movie pipeline (`MoviePlayer`)

| Field | Value |
| --- | --- |
| **Status** | Implemented (describes `Media/Movie*` as in the tree) |
| **Area** | `Media/MoviePlayer`, `MovieSource`, `MovieClock`, `MovieFrameTexture`, `MoviePresentPipeline`, `MovieAudioPack`, `MoviePath` |
| **Audience** | Anyone changing movie playback, its threading, or its audio clock |

This file records the rules the code already follows. If the code and this file disagree, the code wins; fix the file.

## Pieces

| File | Role |
| --- | --- |
| `MoviePlayer` | One movie. Main-thread API (`open`, `play`, `pause`, `stop`, `seek`, `tick`, `draw`, `close`) plus one decode thread. Does not own the host (`MovieHost`: renderer, audio, assets; filled by a callback on every call). |
| `MovieSource` | Media Foundation reader. `IMFSourceReader` calls stay on the decode thread. Reports hardware (NV12 on the GPU) or software (BGRA) frames and audio. |
| `MovieAudioPack` | Repacks decoded audio into int16 stereo packets of 960 frames. 5.1 is mixed down and the LFE channel is dropped. |
| `MovieClock` | Pure functions: `evaluateMovieClock`, `selectMovieFrame`, `movieAudioSeconds`, `movieAudioDrained`. No state, so they are unit tested. |
| `MovieFrameTexture` | The GPU texture the player draws from: BGRA upload, or NV12 planes plus a convert pass. |
| `MoviePresentPipeline` | The draw pass. The caller has already tonemapped; this pass does not. |
| `MoviePath` | `moviePathStatus`: virtual-path precheck and extension allow-list (before any mount join), then resolve to a non-empty regular file under a mount. Also the coded-size predicates. |

## Threads and the lock

The main thread calls the public API and `tick` / `draw`. One decode thread (`MovieDecode`) is created on the first `open`, joins the COM multithreaded apartment, starts Media Foundation, and runs commands from a queue. Nothing else decodes.

One `m_mutex` with one condition variable guards everything the two threads share: the three video slots, the audio packet queue, the command and event queues, the end-of-stream flags, the stream id, and the generation and epoch fields. The main thread's own state (`m_state`, the clock anchors, the presented-slot bookkeeping) is touched only on the main thread and needs no lock.

Rules that keep the lock small:

- Never call the host callback or the audio system with `m_mutex` held. Copy the pointer and stream id under the lock, release it, then call (`pull`, `drainAudio`, `submitAudio`).
- Every lock hold is short and bounded; the decode thread waits on the condition variable, never on a file read, while holding it. The reader call runs outside the lock.
- Wake with `m_cv.notify_all()` after changing a slot, the audio queue, or a flag the other side waits on.

## Commands, generations and epochs

The decode thread takes `Open`, `Seek` and `Shutdown` commands. A new `Open` drops queued seeks and is always appended, so the queue can grow past 8. A new `Seek` replaces a queued seek; if none is queued and the queue is already at 8, the seek is dropped. `Shutdown` is always appended.

- A **generation** identifies one `open`. `close()` sets the live generation to 0, so a worker result for an old generation (`publishOpen`, `postSeek`, a decode loop) sees the mismatch and stops.
- An **epoch** identifies one stretch of continuous decode. `open` and every seek bump it. Video slots and audio packets carry the epoch they were decoded in. The main thread ignores and discards packets from an older epoch, so a seek never plays stale audio or picture.
- A **seek serial** matches a `SeekDone` / `SeekFailed` event to the seek that asked for it.

## Video slots and fences

There are three slots (`kVideoSlots`). A slot is `Free`, `Queued` (decoded, waiting), or `HeldByMain` (the main thread is presenting it).

1. The decode thread fills a `Free` slot with a frame and its pts and marks it `Queued`. It reads only while a slot is free.
2. `presentFrame` (main thread, from `tick`) lets `selectMovieFrame` pick the frame for the target time, drops late frames (counted in `framesDropped`), and marks the chosen slot `HeldByMain`.
3. Software frames are uploaded as BGRA and the slot is freed at once.
4. Hardware frames carry a decode fence value. If the decode fence has not reached it, the slot goes back to `Queued` and counts as dropped for this tick. Otherwise the NV12 planes are converted into the frame texture, and the slot stays `HeldByMain` with the texture-update fence value that covers the convert. `reclaimSlots` frees it once that fence completes.
5. A fence value of `UINT64_MAX` means the device was removed: the player enters `Failed`.

## Audio

Decoded audio becomes packets in a CPU queue (cap `kAudioCap` = 8). The decode thread submits them to an XAudio2 stream voice itself (`kDecodeSubmitsPcm`), and waits 10 ms at a time (`kAudioCapWaitMs`) when the voice ring is full so it wakes without a voice callback. The main-thread `submitAudio` path is used only when the decode thread is not the submitter.

The voice is opened on the main thread (`openVoice`) when playback starts or a seek finishes. If there is no audio system or the voice cannot open, the movie plays on the wall clock and logs once. `AudioSystem` calls happen outside the lock.

## Clock

`tick(dt)` ignores `dt`.

- While the stream voice is open and its sample counter is moving, audio is the master: `audioSeconds = seekOrigin + (samplesPlayed − segmentBase) / sampleRate`, and the picture target is `audioSeconds − 30 ms` (`kMovieAudioLeadSeconds`).
- When the voice is drained (source end-of-stream submitted and no buffers left) or the stream stops, the clock switches to `steady_clock` anchored at the last audio time, minus paused time, with no lead.
- A silent movie uses the wall clock from the start.

## States and failure

`Closed → Opening → Ready → Playing ⇄ Paused`, `Seeking` (seek, stop, loop restart), `Ended`, `Failed`. `blocksWorld()` is true while Playing, Paused, Seeking, and while an Ended movie is still fading out (0.25 s).

`Failed` is entered on: device lost or removed, a texture upload or NV12 convert failure, a seek that exceeds 3 s, a seek whose source is missing or whose `setPosition` is not `Ok` (posted as `SeekFailed`, with no log line), a decode error (`PlayFailed`), or no new picture for 2 s while video is still expected. It stays until `close()`; `seek` / `play` / `stop` return without leaving `Failed`.

`open()` blocks the main thread while the decode thread opens the file and prerolls (3 video frames and 80 ms of audio, or a 0.4 s budget once one frame is decoded), with a 0.5 s cap on the wait. A timeout closes the player and returns `DecodeError`; a later `open` can retry.

`close()` sets shutdown, queues `Shutdown`, joins the decode thread, stops the stream voice, releases the NV12 resources through the renderer's deferred release, and resets all slots and counters.

## Not covered

- The loading screen and Sandbox presenters call this API; their rules are in `Render/DESIGN-loading-screen.md`.
- `MoviePlayer.cpp` is one large file around one mutex, as described above. The split into a decode worker, a frame queue, and the present side (each with its own leaf lock) is in PR #142 (`media/movieplayer-split`, DE6-042) and is not in this tree. After that lands, this file must be rewritten: the single `m_mutex` / `m_cv` rules become the three leaf locks (queue, control, present stats) and `queue.notify()`; command coalescing moves to `MovieDecodeControl`; slot handoff is `take` / `requeue` / `markConverting` / `release` / `reclaim`; `drainAudio` lives on the worker; `close()` is `requestShutdown`, `join`, and `queue.reset()`. The command coalescing and Failed causes in this file stay true after the split; only the type names change. The README Media bullet's "threads, lock" should then say "locks".
