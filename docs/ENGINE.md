# Engine boost

Open the panel with **Shift + Enter** and use **Optimization → Engine boost**.
The switch defaults to on. FENB applies changes at a frame boundary and saves
`engine_optimizations` under `[General]` in `FENB.ini`. Presets preserve this
setting. The effects switch, actor visibility controls and Unlock FPS remain
independent. The existing FENB clock owns simulation timing.

World time and freeze controls also work with image effects disabled or in
comparison mode. Native shop-sign limits, effect filters and actor visibility
retain their own switches when image effects or Engine boost are disabled.
Effect filters validate the device field at both render sites and the owner ID
against the client profile. Visibility checks the NPC field independently at
three sites, so a mismatch preserves animation scheduling. Peaceful NPCs
keep their native visibility, captions and attached effects.

## What runs

- **Input** caches cursor reads and coordinate conversions within a single
  supported window message. Nested messages, cursor changes and capture
  changes invalidate saved results. Mouse polling frequency stays unchanged.
- **Animation** gives the existing native pose path priority. On supported
  clients the fallback prepares copied animation data on worker threads.
  Stale or unfinished results fall back to the original calculation.
- **Geometry** batches compatible adjacent draws, instances repeated meshes
  and packs supported equipment materials. Workers prepare CPU data. The
  render thread owns D3D9 resources, submission order and state restoration.
- **Effects** share reads within a draw and track which buffers pending passes
  use. A rigid shadow map can be reused after a complete pass if the light,
  draws, transforms and resource versions still match. Animated casters stay
  dynamic.
- **Loading** reads eligible local model and terrain files in the background
  to warm the system file cache. Directional terrain reads require a recognized
  world and position. The client still loads required resources on demand.

Each adapter checks its own prerequisites. The D3D9 factory can use geometry
optimizations on a compatible hardware device even when native animation or
world bindings are unavailable. D3D9Ex skips the additional factory wrapper.
Unknown layouts and unsupported material combinations use the original path.

## Build and test

Use an x86 MSVC developer prompt with a Windows SDK, CMake 3.24+, Ninja and
Node.js. The module defaults to on for MSVC. Pass
`-DFENB_ENGINE_OPTIMIZATIONS=OFF` at configure time to build without it.
The PowerShell LLVM-MinGW build keeps the original path.

On localized MSVC installations, select UTF-8 before the first configure
and keep that code page when building. Ninja needs to recognize the compiler's
include messages to rebuild the proxies after header changes.

```powershell
chcp 65001
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --target performance-tests settings-test FENB-preview
ctest --test-dir build -R '^(performance-.*|settings|modloader-update-abi)$' --output-on-failure
```

The device tests use a hidden window, a D3D9 HAL with hardware vertex
processing and a temporary modloader directory. The history test runs when
Python 3.10+ is available. The default tests above need no game files.
To exercise native bindings, configure with `FENB_NATIVE_TEST_IMAGE` pointing
to a disposable local copy of a compatible 32-bit client executable and rebuild.
These tests map the image without launching the client. A successful static
match alone cannot establish in-game performance or full client compatibility.

## Measuring a running client

On supported devices the module exposes process-local counters and a ring of
up to 256 slow frames through a Windows shared memory mapping. The threshold
is one sixtieth of a second. The module writes no per-frame files. These
optional readers print a snapshot or interval deltas to the console.

```powershell
$clientId = (Get-Process Neuz | Select-Object -First 1).Id
python -B tools/frame_history.py $clientId 10
python -B tools/effect_history.py $clientId 10
```

With multiple clients, select the PID you want to measure. Keep the scene,
camera, resolution and graphics settings fixed for each interval. Compare
frame times as well as draw counts. The CPU and I/O counters overlap the
timed phases and should be read separately.

The frame reader also reports inclusive wall time inside the client's Draw
calls on one frame in 31. Offscreen covers all non-backbuffer targets,
including previews. Screen uses the last known pretransformed vertex format
and may include visibility probes. Fan means an XYZ/UV two-triangle fan.
These are submission costs. They can include deferred work or driver stalls
and exclude work flushed by later state changes. They overlap the scene timer.

The fan counters use all frames. With effects enabled, system and managed
count eligible stream checks, uploads counts managed copies, and mirrored
counts draws served from that copy. Reuse requires an exact match against
the last complete write. Without effects, nativeSaved counts calls eliminated
by combining adjacent unlit quads. Partial writes invalidate both paths.

A separate trailPerFrame pair counts captured refinement particles and
those which reused the current model's validated SFX state. A D3D-only
recording lacks these native model boundaries. Check the real counters or
the scoped SFX fixture when testing this path.
