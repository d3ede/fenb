# CPU preparation and D3D9 presentation experiments

These are offline modes of the x86 `crowd-benchmark` target. They do not install
hooks or change FENB defaults. The market snapshot has a fixed camera, stationary
actors, recorded particle cards, shops and a light pass. It runs the FENB mover
and animation updates, but lacks live AI, event traffic, collisions and the
client's complete visibility and effect queues.

## Running a comparison

Build the CMake target separately. Use disposable local fixtures and a scratch
directory for captures. Run each mode in a new process, keeping the driver,
device, module, INI, fixture files and camera unchanged. For example, in
PowerShell with the benchmark and inputs in the current scratch directory

```powershell
$env:FENB_BENCH_QUEUED = '1'
$env:FENB_BENCH_FRAMES = '1200'
$env:FENB_BENCH_D3DX = '1'
foreach ($mode in 'full','reuse','jobs','bulk','jobs-bulk') {
    $env:FENB_BENCH_TIMINGS = "$mode.csv"
    ./crowd-benchmark.exe urban.bin FENB.dll 9 1 "$mode.bmp" players.bin $mode city.bin market
    if ($LASTEXITCODE) { throw "Replay failed for $mode" }
}
```

Rotate run order across repetitions. Keep the final GPU drain in throughput
measurements. For equal length runs, divide 1000 by the mean of
`meanMsIncludingDrain`. In queued mode `present_ms` measures successive Present
returns, starting at the end of warmup. It includes preparation and queue stalls
and does not measure scanout. Compute lows as 1000 divided by the average of
the slowest 1% or 0.1% of these intervals, rounding the count up.

| Mode | CPU work | Vertex shader palette uploads |
| --- | --- | --- |
| full | Evaluate each pass and pack each palette entry | One per entry |
| bulk | Same as full | One per nonempty palette |
| reuse | Evaluate and pack once per selected actor for this tick | One per entry |
| jobs | Same as reuse, in blocks of four across three pool submissions and the owner | One per entry |
| jobs-bulk | Same as jobs | One per nonempty palette |

`FENB_BENCH_D3DX` selects the non-blended sampler using Slerp and separate
rotation, translation and parent products. Use it for every arm of a comparison.
The default interpolation is a different implementation. All boolean switches
here are enabled by presence. Remove them to disable them.

Workers consume frozen phases and immutable motion data. They write distinct
slots, match the owner's x87 and SSE environment and finish before the first
avatar draw. Static shadow draws can proceed in parallel. Each pass still has
its own world, view and projection transforms. The cache expires every tick.
In these modes `visibility_cpu_ms` includes preparation or dispatch, and the
first consuming pass pays the wait. Zero `pose_ms` means no inline sampling.
`cpu_ms` measures wall time from frame entry through EndScene, including any
driver waits. It does not sum CPU time across threads.

## Checking equivalence

In a separate untimed run, set `FENB_BENCH_VERIFY_POSES=1` for the prepared
modes. Both passes resample serially and compare every joint and packed matrix
byte for byte. This validates the scheduler against the chosen sampler.
An independent client implementation is not bundled.

For image checks, also set `FENB_BENCH_CAPTURE_ONLY=1`,
`FENB_BENCH_COMPARE=1` and `FENB_BENCH_PHOTO_TICK` (for example 73, 156 or
223). Run `full` with the market inputs. The benchmark appends
`.<mode>.bmp` to the output path for full, repeat, reuse, jobs and jobs-bulk.
These draws share the device and a frozen simulation snapshot. Compare RGB
against the full frame and report the repeat control. Matching matrices alone
cannot establish pixel equivalence. Disable all verification and capture-only
switches for timed runs.

## Present control

Use the queued market command with `native` in place of the DLL and `9` as
the API. Keep the same pose mode for all three runs. Leave
`FENB_BENCH_PRESENT` unset for the ordinary device, use `mt` for a multithreaded
device with inline Present, then `worker` for a single outstanding Present on
the same type of device. The owner overlaps the next CPU update, selection and
pose preparation, then joins before touching D3D again. This shifts work
outside `cpu_ms`, so compare throughput and intervals. The owner services
synchronous messages while waiting. Device creation and release stay on it.

This experiment excludes mod callbacks, fullscreen transitions, Reset and
device recovery. A live implementation must preserve the window thread,
overlay and input ownership, state capture and resource lifetimes. See
[Direct3D 9 multithreading](https://learn.microsoft.com/en-us/windows/win32/direct3d9/multithreading-issues)
and [device creation flags](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dcreate).

## Live animation comparison

Use the ordinary build with a verified client after checking the diagnostics
log for pose mismatches and actual hits. Confirm the footer switch is
available. Save settings once, keep the same scene and camera, and start
`./tools/measure-animation.ps1 -ReferenceDll <path-to-normal-build>` in
PowerShell with permission to trace Windows events. Supply `-ClientId` when
multiple clients are open. The default reference is the normal dist DLL.

The script reads the saved setting, waits for the requested switch state,
then allows 15 seconds to close the panel and settle. Follow its prompts for
three A/B/B/A cycles of 60 seconds each. Leave the game focused. No input is
sent to the game. Use a single client writing its INI throughout the test.
For a separate pilot, use `-Sequence B` (on) or `-Sequence A` (off). Each
requested change times out after five minutes. Keep pilot data separate.
The collector checks whether the client's main window is in the foreground
about every 100 ms. Keep only runs with `unfocused=0` and a nonzero
`focus_samples` count. Repeat a contaminated block to preserve ordering.
Shorter interruptions can fall between samples.
The recorded state is a request, so an unavailable switch or a native fallback
invalidates the comparison. Discard runs with changed crowds, camera or combat.

Each run uses the raw ETW performance counter and the trace header frequency
to avoid local clock conversions. It writes Present start intervals and
call durations plus a row in `runs.csv` under the selected output directory
(default `artifacts/`). The CPU
column measures the Present thread relative to one logical core. Per-run
`*-threads.csv` files include CPU time percentages for threads measurable at
both endpoints. These samples cannot identify individual animation tasks.
The 1% and 0.1% lows use the slowest intervals as in the offline comparison.
ETW traces can include events from other D3D9 programs. Only the target PID's metrics
are exported, and temporary trace files are removed after decoding.

### Separating worker and cache costs

Build a separate instrumented DLL with `./build.ps1 -Tests -PoseProfile`
under `artifacts/pose-profile/`. This option is mutually exclusive with
`-Diagnostics`, which always returns native results. The profiling DLL
disables automatic updates. Keep the regular DLL for ABBA measurements.

With the switch initially off and the profile DLL already loaded, run
`./tools/start-pose-profile.ps1 -ClientId <pid>` once in the target scene.
A process-specific event activates a temporary override without writing the
INI, synthesizing input or moving focus. The collector releases the signal
on completion or timeout. After the usual 256 comparisons succeed, the profiling
DLL runs N, C, W, P, F and the reverse order. Each block has three seconds
of warmup and 20 seconds of recording. Keep the client in the foreground
for the entire sequence. The temporary override clears within 500 ms of
the signal ending while the game continues presenting frames.

| Mode | Solver | Reuse a matching pose | Cache matrix products |
|---|---|---|---|
| N | Native with measurement hooks | No | No |
| C | Serial preparation | Yes | Yes |
| W | Worker batch, consume each pose once | No | No |
| P | Worker batch | Yes | No |
| F | Worker batch | Yes | Yes |

Run `node tools/analyze-pose-profile.mjs <FENB.log> <output-directory>`.
The parser extracts only the last sequence, rejects missing blocks, focus
loss and invalid timestamps, and writes frame counters and a JSON summary.
Rows are buffered on the owner thread (8,192 per block maximum). Log writes
occur between blocks. Compare actor counts and coverage before interpreting
changes in frame times.

Owner timings separate list traversal and snapshot copies, task submission,
owner sampling, the join wait, pose lookup and validation, result copies and
native fallback. Worker and owner work overlaps. The join duration includes
scheduler delays and time waiting for outstanding computations. Palette
timings sample one call in 64 and include counter overhead. Hit counts cover
all calls. Use P versus F to isolate matrix caching and W versus P for pose
reuse. Profile timings are diagnostic and cannot replace regular ETW runs.

### Rendering experiments

These options affect only the offline benchmark. Set the desired variables
to 1 in the benchmark process and unset them for the control. Use the same
market inputs, density, sample count, camera and DLL for both variants.

* `FENB_BENCH_INSTANCES` groups adjacent particle fans with matching
  texture, blending and fog into D3D9 stream instances. Requires VS 3.0,
  stream offsets and the system D3DCompiler 47. The fixture uploads its
  static instance array every frame. Native particle simulation and the
  cost of constructing a changing array are outside this experiment.
* `FENB_BENCH_TERRAIN_BATCH` builds an ordered index buffer for each
  visibility change and draws one range per nonempty terrain layer.
  `FENB_BENCH_TERRAIN_SIMD` independently tests SSE clip coordinates.
* With `FENB_BENCH_CAPTURE_ONLY`, instancing also saves four same-device
  images in ABBA order. `FENB_BENCH_COMPARE_TERRAIN` saves two references
  (4 and 0), batching (1), SIMD (2) and both (3). Check reference variation
  before interpreting RGB differences. Keep mismatched paths out of FENB.

To isolate command submission, run
`node tools/prepare-terrain-submission.mjs frame.jsonl runs.txt 0` and set
`FENB_BENCH_TERRAIN_TRACE` to the absolute path of runs.txt. The benchmark
uses the image argument as an output prefix for four BMPs and a per-frame
CSV. Standard output contains block times including the final GPU drain.
Each of three ABBA cycles uses 20 warmup and 180 measured frames per block.
Only recorded state runs and triangle counts are retained. The geometry
and materials are substitutes. The capture cannot establish native buffer
identity, safe batch boundaries or an in-game performance gain.

### Profiling a live frame

Build `./build.ps1 -Tests -FrameProfile` for the separate x86 DLL in
`artifacts/frame-profile`. This mode disables automatic updates and is
exclusive with the pipeline and pose profilers. Only the profiling build
generates the timed COM methods under `build/`. The collector never installs
the DLL. Use an authorized launch with the profiling DLL already loaded.

Run `./tools/start-frame-profile.ps1 -ClientId <pid>` once in the target
scene. It verifies the loaded module path, timestamp and hash, then holds
a process-specific local event. No keyboard, pointer, focus or INI changes
are required. The DLL skips two seconds, then records up to 30 seconds or
4,096 frames. It writes one CSV to the FENB data directory after sampling.
The collector copies the CSV to the output directory and generates a JSON
summary. To repeat analysis, use
`node tools/analyze-frame-profile.mjs frames.csv summary.json`.

* Each row covers the interval between consecutive FENB Present boundaries
  on the presenting thread. The stage times are exclusive QPC ticks and must
  sum to the interval. The cycle counters apply to this thread only. They
  do not measure GPU time, instructions retired or time spent off CPU.
* `gap` includes the application loop and unmarked time before BeginScene.
  `move` covers the existing FPS adapter, with legacy ticks, world updates,
  movers, SFX updates, items, other objects and followers reported separately.
  Without that adapter the corresponding times stay in the enclosing stage.
* `scene` covers remaining scene work. The verified RenderObject call is
  split into pre-sort work (`gather`), sorting, post-sort work (`objects`)
  and effect dispatch. `objectCount` sums sorted list lengths across passes.
  The dialog renderer and the detected HUD phase are separate. Missing
  boundaries leave time in the parent stage. Never interpret a missing count
  as proof that the engine performed no work.
* `fenb` measures wrapper work around Present. `present` measures the
  downstream call, which may include additional mods. Time spent in the
  other FENB wrappers remains in the calling stage. Every eleventh frame
  measures those wrapper intervals, including downstream driver calls,
  by API group and enclosing stage. They overlap the stage totals. COM
  identity methods are excluded. Compare regular and detailed frames
  separately and check object and draw counts before estimating overhead.
  Detail rows also count resource cache hits and misses. Lookup time includes
  the miss path. The miss-only time up to mutex acquisition includes the
  initial cache probe. Forward time covers direct downstream draw calls,
  excluding particle upload replacements. These are nested timings, never
  additional frame costs.
* The analyzer separates focus, effects, animation and FPS unlock states,
  rejects invalid timelines and excludes panel, reset and failed frames.
  It reports the slowest 1% of regular frames and each stage's excess time.
  Compare multiple captures before attributing rare stalls to one function.
  An uninstrumented ETW recording remains necessary for baseline FPS.

For the earlier ETW collector, `interval_ms[i]` runs from the start of
Present i−1 to the start of Present i. Subtract `present_ms[i−1]` only
within a single capture. Discard its first interval when aligning the two.

### Correlating the driver queue

Run `./tools/start-frame-profile.ps1 -ClientId <pid> -WithQueue` for a
five-second D3D9 and DxgKrnl Base ETW sample inside the internal capture.
Pass `-ReferenceDll <path>` for a matching build from another revision.
ETW may require elevation. The collector starts a separate session and
decodes it after frame recording. Temporary system-wide ETL and XML files
can include other applications. Keep them local. The collector removes
them after analysis and saves only client-specific data. If ETW cannot
start, use the internal profile alone.

* `queue-cpu.csv` gives approximate CPU time per surviving client thread
  over the sampling window. Compare submission thread IDs in
  `queue-summary.json` with the Present thread. Concurrent CPU times overlap.
* `queue-packets.csv` pairs submissions and completions by context,
  sequence and packet identity. Timestamps are raw QPC ticks. Incomplete
  packets are counted separately and excluded from latency measurements.
  The parser rejects lost events, device resets and multiple Present threads.
* `queue-intervals.csv` covers each ETW Present start up to the next start.
  `profileIndex` identifies the valid FENB row containing the first Present,
  checked by PID, thread, QPC frequency and both call boundaries. Packet
  counts in this interval can include work from another frame. Offsets
  use the sole Present packet in the interval when available. Submission
  is relative to Present entry and completion is relative to return.
  `workInFlightMs` measures the union of observed type-0 work packet
  lifetimes within the interval. This includes scheduling and queue delays.
  It cannot establish GPU busy time or CPU cost per draw. Keep these
  overlapping metrics separate from the exclusive FENB stage breakdown.
