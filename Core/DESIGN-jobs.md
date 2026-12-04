# DESIGN-jobs.md — JobSystem and the frame-pass contract

| Field | Value |
| --- | --- |
| **Status** | Implemented (describes `Core/JobSystem.*`, `Core/MainThread.h`, `Render/FrameRecord.*` as in the tree) |
| **Area** | `Core/JobSystem`, `Core/MainThread.h`, `Render/FrameRecord` |
| **Audience** | Anyone adding a job, a frame pass, or a call from a worker thread |

This file records the threading rules the code already follows. If the code and this file disagree, the code wins; fix the file.

## Threads

`JobSystem` owns three threads: two IO workers (`kIoThreadCount`) and one render worker. `start()` creates them and is idempotent. `Application::run` starts the scheduler whenever `asyncSceneLoad` is on (the default), including through the splash, whether or not any job is ever enqueued. Otherwise only the shadow worker starts it, on first use (`host.jobs->start()`).

`shutdown()` (also run by the destructor) refuses new work, joins all workers, and resets the queues. Join waits out a job that is still inside `fn`. Queued IO jobs that no worker has taken are dropped and never run. Queued render jobs still run before the render worker exits.

## Lanes

- **`JobLane::Io`**: file reads and parsing. One FIFO queue (`kIoQueueCap` = 64 queued; a job a worker already holds does not count) shared by both IO workers, so two IO jobs can run at once and finish in any order. Each worker joins the COM multithreaded apartment.
- **`JobLane::Render`**: off-thread command-list recording. One FIFO queue (`kRenderQueueCap` = 8, queued plus pending) and one worker, so render jobs run one at a time in order. Each render job belongs to one of two frame slots.

`enqueue()` returns `false` (and the caller must cope) when `fn` is null, the job writes a main-only bit, the scheduler is not started or is stopping, or a queue is full.

## JobDesc

| Field | Meaning |
| --- | --- |
| `name` | Logged on failure and in a stall warning. Copied into a 96-byte buffer; keep it a literal. |
| `lane` | `Io` or `Render`. |
| `stream`, `generation` | Carried for the caller. `JobSystem` does not read them. Scene load uses `generation` as its record key and `stream` to tag the work. |
| `reads`, `writes` | `JobAccess` bits (below). Only `writes` is checked. |
| `fn`, `user` | `fn(user)` runs on the worker and returns a `JobStatus`. |
| `keepAlive` | Held by the queue and the worker until `fn` returns, or until the job is dropped at shutdown. Point `user` into the object it owns. Without it, `user` must outlive the job. |

`JobStatus`: only `Failed` is logged (`Job failed: <name>`). `Ok`, `Cancelled`, `Budget` and `NotReady` are for the caller's own bookkeeping.

## Access bits

`reads` is documentation. `writes` is enforced: `enqueue()` rejects any job whose `writes` include a main-only bit, and in a frame slot two jobs may not share a write bit.

| Bit | Rule |
| --- | --- |
| `AccessWorldRead` | A worker may read snapshot bytes. It never calls a `World` method. |
| `AccessWorldWrite` | Main thread only. Rejected by `enqueue()`. |
| `AccessStreamVoice` | Not a `JobSystem` lane. Reserved for the audio stream voice. |
| `AccessClipVoices` | Main thread only. Rejected. |
| `AccessFileRead` | Allowed on the IO lane. |
| `AccessCopySubmit` | Main thread only. Rejected. |
| `AccessListMain` | Main thread only (the main command list). Rejected. |
| `AccessListShadow` | The shadow command list. The one list a render job may write. |
| `AccessListTexUpdate` | Main thread only. Rejected. |

## Main-thread token

`Application::run` calls `bindMainThread()`. After that, `World::emplace`, `remove`, `get`, and `each`, `ComponentPool::insert`, and a few audio calls run `assertMainThread()`, a `DE_ASSERT` that stays in the build unless `DE_ENABLE_ASSERTS` is turned off (it defaults to on, including in Release). `World::createEntity` and `World::destroyEntity` do not run it. Before a bind, or in tests that never bind, it stays quiet. A job's `fn` runs on a worker and must not call those. Hand the main thread a result (a record the caller polls) instead.

Scene load is the pattern: `enqueueSceneLoad` snapshots the archetype and weather tables on the main thread, the IO job parses into a record that `keepAlive` holds, and the main thread calls `pollSceneLoad(generation)` each pump until the status is terminal. `cancelSceneLoad` supersedes a generation; an in-flight load finishes as `Cancelled`.

## Frame slots

There are two slots (`kFrameSlots`), matching the renderer's frame index. Each slot counts its queued plus running render jobs and keeps a write mask.

- `publishFrame(i)` makes slot `i` current. It is refused while that slot still has outstanding jobs. It clears the slot's write mask and moves any jobs queued before the first publish into the slot.
- `enqueue()` on the render lane puts the job in the published slot. It is rejected if its `writes` overlap a job already in that slot. Before the first publish, jobs wait in a pending list with their own overlap check.
- `frameIsPublished(i)` is true only for the slot `publishFrame` last accepted. `renderBusy(i)` is true while that slot has outstanding jobs.
- `joinRender(i)` blocks until the slot has none. It logs `JobStall name=… waitMs=…` once the wait passes `jobStallWarnMs()` (default 8 ms, `setJobStallWarnMs`), at most once per second, and keeps waiting.

## Frame-pass contract (`Render/FrameRecord`)

A pass is a row in a fixed table of 16 (`PassDesc`): a name, an `order` (the `ExecuteCommandLists` order; 0 is the shadow list and the main list is last and has no row), `writes`, `recordOffThread`, and a `record(user)` hook.

1. `registerFramePass` refuses a full table, two off-thread rows that share write bits, and a row that writes a main-only bit. A row that could never be kicked must not occupy the table.
2. After `beginFrame` has waited the slot's allocator, the host calls `frameNoteBeginFrame`, which only publishes the slot. It starts no threads.
3. While the main list is still recording, `kickFramePasses` sorts the armed off-thread rows by `order`, disarms each, and enqueues it. The worker then overlaps the main list.
4. If `enqueue()` rejects a row and no job owns the slot, `kickFramePasses` records it on the caller so the list is still closed. If the slot is busy it logs an error and skips the row.
5. Before the lists execute and the frame presents, the host calls `frameJoinRender`. Idle slots return at once. A wait past the stall threshold is also drawn as a `JobStall` CPU range.

The shadow worker is the only off-thread pass today. It is off by default (`setShadowWorker`) and is ignored until the depth resource set exists, so the default is the main-thread list.

## Checklist for a new job

- Pick the lane. File or CPU parse work is `Io`; command-list recording is `Render`.
- Name the bits it writes. Anything main-only stays on the main thread.
- Do not touch `World` or the audio system from `fn`. A render-lane `fn` may record the command list it was handed (today, the shadow list) and must not touch the main list or other renderer state the main thread owns. Read a snapshot and publish a record.
- Own the data: `keepAlive` on the job, or a `user` that outlives `shutdown()`.
- Treat `enqueue() == false` as a normal outcome and fall back or retry.
- A job that can block holds `shutdown()` and `joinRender()` until it returns. Keep it bounded.
