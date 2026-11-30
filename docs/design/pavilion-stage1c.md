# Pavilion Stage 1C — single-shading production reconstruction

## Decision criteria

Preserve the Stage 1A four-sample spatial oracle, the finer independent
captures, and the Stage 1B rejection record at `71262ae`. The interactive
candidate must render one shaded sample per internal raster pixel with
the existing lights, probes, shadows, AO, SSR and authored camera.
Temporal reconstruction owns final scene-linear HDR. Center depth and
picking are exact on the output grid. Evaluate a native-internal control
and a 7/8-per-axis alternative at the same 1080p output. A lower internal
grid needs evidence of comparable thin contacts, material detail and
highlight energy.

Prefer a stable 33.3 ms presentation cadence on M4. Ultra can occupy the
33.3–50 ms range if the moving image justifies it. 16.7 ms remains a
higher-tier engineering goal. Measure median, p95, p99, deadline misses,
refresh-step distribution, queue delay and render-to-present latency.
Compare deterministic poses separately from uninterrupted wall-clock
playback. No production default or scene archive migration is part of
the first experiment.

For coverage, use the fixed five-clip 960×540 metric against the published
16-sample motion reference and separately check the 64/256-sample peaks.
Retain at least half of the dense Arrival and Exhibit improvement
against ordinary TAA. Helmet must meet ordinary TAA bright-motion and
whole-region error. The other clips may regress no more than 5% in the
bright-motion measure. Independently compare contour changes, detail,
peak and integrated HDR, moving-object trails, disocclusions and resets.
Keep the authored-effects 80-second tour and the separate fixed grade
capture. A statistical result does not establish owner visual acceptance.

## Frame ownership

```mermaid
flowchart LR
  C["Main thread: jobs posted to main queue, camera/script/simulation, scene collection"] --> P["Scene submits framebuffer packets and draw records"]
  P --> A["Main thread: GLFW events, retire, nextDrawable"]
  A --> E["Main thread: uniforms, argument tables, residency, encode, commit"]
  E --> Q["Single Metal 4 queue, 3 reusable frame slots"]
  Q --> G["GPU executes shadow/AO/forward/SSR/temporal/camera/display"]
  G --> D["Drawable presentation callback"]
  G --> S["Shared completion event and feedback"]
  S --> A
```

The application loop and Renderer3D share the main thread. Scene and
RuntimeSession enforce thread ownership. Rendering flattens visible work
on that thread. The Metal device uses a reusable command buffer and three
allocators. Its prepared scene packet retains resource and argument
ownership through completion, and its allocator resets only after slot
retirement. Resource creation and uploads happen on the submitting
thread. GPU feedback and drawable handlers update observer state and
deliver notification; they do not collect scenes. Background file
watching and selected CPU parsing have workers. The scene renderer has
no independent render thread or general-purpose job system. CPU
simulation of the next frame can run while previous GPU work executes.
Metal drops a built scene packet when its next slot is still busy.
Normal presentation acquires a drawable synchronously.
A shutdown drain is a separate blocking path.

OpenGL uses its current main-thread context and GLFW swap. It has no
Hazel render-frame ring or portable driver-queue maximum. The context,
swap interval and driver determine outstanding work. The elapsed
instrumentation query ring is not a GPU scheduling limit. Some explicit
inspection/readback and dedicated camera qualification paths call
`glFinish`; inspect those separately from steady-state desktop rendering.

Before adding workers, measure collection, preparation, encoding,
acquisition and queue delay on the same clock as GPU feedback and
presentation. A Metal 4 parallel path would require separate allocators
and command buffers, immutable frame packets and a deliberate resource
dependency schedule. A refresh-aware limiter should follow measured
display timing and cap prebuilt work, with no forced 60 Hz assumption.
A display callback can pace acquisition; it cannot supply missing GPU
capacity.
[Apple Metal 4 core API](https://developer.apple.com/documentation/metal/understanding-the-metal-4-core-api),
[Apple resource synchronization](https://developer.apple.com/documentation/metal/resource-synchronization)

## Reconstruction experiment

The existing TAA reconstructs HDR using jittered taps from several
surfaces, assigns the mixed color to a nearby closest depth and ID,
and recursively reprojects that history. The experiment keeps the
current lighting and optical pipeline. It integrates visible contributions
from the current footprint after independent validation and never uses
a blended value as if it belonged to one surface.

```mermaid
flowchart TD
  R["One jittered internal raster with AO, Forward+ and SSR/probe composition"] --> O["Positive sample support and visible contributions by owner"]
  M["Exact output center depth, ID, rigid and camera motion"] --> O
  H["History with one owner and scene-linear radiance per stored sample"] --> V["Reproject and match each current owner independently"]
  O --> V
  V --> W["Recombine by current coverage; never publish integrated color as owner history"]
  W --> P["Full-output camera passes and presentation"]
  M --> P
  V --> H
```

Collapse the history footprint only when its depth support, identity and
scene-linear radiance permit reuse. Current luminance/chroma response
provides shading validation for the initial experiment. Normal,
roughness and per-material validity are follow-on contracts only when
current and previous guides can be aligned. A visible contributor
without a valid motion anchor gets independent current radiance. The
existing center producer owns the exact display depth/IDs and assists
validation. Mixed pixels may use multiple histories from neighboring
pixels. A subpixel contributor wholly missing from the current
footprint cannot be inferred by this design. A persistent dual-owner
confidence buffer could recover that case at an added bandwidth and
allocation cost. Test the smaller ownership contract first.

A visibility-buffer redesign could classify materials before expensive
lighting. It would need triangle interpolation, derivative reconstruction,
masked materials, conservative depth detection and different cross-pass
storage. Stage 1B ruled out owner/depth-only shade sharing. Today the
compact alternative uses actual current Forward+ shading as its material
signal and applies reuse only during temporal reconstruction. It needs no
shader authoring or scene archive changes. Unreal TSR uses thin-geometry
coverage and separately controls shading rejection. Filament's public
TAA and light culling provide references for bounded reconstruction and
keeping light work local. Both systems have different history formats and
baseline cost.
[Unreal TSR thin geometry](https://dev.epicgames.com/documentation/en-us/unreal-engine/thin-geometry-detection-with-temporal-super-resolution),
[Filament source](https://github.com/google/filament)

## Measured audit and further decisions

The synchronized player-style smoke run shows that ordinary rendering is
GPU-bound at 1080p. This is the native window workload using the Pavilion
scene and its authored effects, four texture slots, and real drawable
presented times. The controlled clips use fixed 30 Hz camera sampling.
The uninterrupted timing study uses wall-clock playback through the
80-second seam. CPU steady-clock phase durations are positioned on
Core Animation's host clock before joining to Metal. The earlier
steady-clock epoch readings are unsuitable for cross-clock subtraction.

| Ordinary clip | Presented median / p95 / p99 ms | Whole GPU median ms | Main scene layer ms | Drawable acquire interval ms | CPU scene start to presentation ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Arrival | 41.16 / 45.64 / 47.21 | 41.65 | 11.14 | 28.56 | 122.52 |
| Exhibit | 38.99 / 44.97 / 48.06 | 39.61 | 10.74 | 26.83 | 115.46 |
| Helmet | 45.69 / 50.50 / 52.02 | 47.13 | 5.09 | 38.57 | 138.33 |
| Archive | 38.99 / 44.73 / 46.97 | 39.26 | 9.29 | 28.02 | 115.13 |
| Exit | 38.77 / 44.45 / 44.63 | 37.22 | 10.29 | 25.94 | 109.50 |

The clip table has 73 joined frames per shot after 30 positive
warmups. The monitor advertised 180 Hz. At the 33.3 ms target with a
0.5 ms measurement tolerance, 47–72 of 72 intervals missed, depending
on the clip. In the 1,958-frame VSync-on full tour the median was
39.0 ms and p95/p99 44.6/50.1 ms. 1,662 of 1,957 intervals exceeded
33.8 ms. All these intervals remained within 50.5 ms.

The measured window queue reaches three outstanding slots in every
clip. The application does the next CPU scene preparation while older
GPU submissions execute. Across the measured segments the GPU
execution interval union covers over 99.9% of its enclosing interval.
This time-envelope measure does not estimate core or shader occupancy.
The immediate predecessor usually waits behind an older submission, so
the overlap with that specific predecessor is zero at the median.
CPU-to-GPU queue delay is 30–41 ms. After presentation is requested,
the driver and compositor still have their own drawable lifetimes.
Retirement polling, Metal encoding and queue commit together take a
small fraction of the frame. Replacing them with multiple workers
would leave the observed throughput bottleneck in place. The late
busy check discards some already collected frames. An experimental
two-drawable limit isolates what decreasing queued image work does to
latency independently of image formation.

The median per-frame renderer preparation is about 0.5–1.0 ms and
encoding about 0.2–0.35 ms in these clips. Preparation fills per-slot
buffer versions and per-draw argument tables and admits the resources
with a residency set. It retains the packet through completion.
Queued temporal samples use per-view ping-pong histories ordered by
queue barriers. Drawable acquisition is the large CPU interval in
steady state. Initial pipeline/resource realization and deliberate
readbacks are separate from the warmed presentation measurements.

Profile in separate captures when visibility queries or the Metal
HUD are enabled. Both perturb the workload. The Xcode Metal debugger
recorded an Exhibit frame and the Instruments trace included Metal
System Trace, Time Profiler and Metal GPU Counters. The captured
render encoders were created on the main thread. The counter export
exposed RT unit activity and did not produce raster fragment,
texture-fetch or bandwidth counters. Depth-test visibility counts
measure passing samples, including later-overwritten fragments. They
exclude rejected fragments and helper lanes. The renderer exposes
separate native timestamp intervals for the per-pass work.

The 7/8 internal grid keeps full-resolution shadows, motion, exact center
outputs and optics. It reduces the number of raster locations that run the
full metal/roughness shading and XeGTAO horizon integration. The first
resolve keeps one uncomposited history color per center owner. It improves
Archive but fails Arrival, Exhibit and Helmet. A second implementation
adds a distinct secondary owner and weights, using FP32 color/depth,
signed identity and RG16F coverage. When both reprojected owners validate,
it blends the weights before linear integration. It restores bounded
cubic reconstruction on homogeneous footprints. The extra fields are
completion-safe ping-pong allocations. They remain local experiments
until the same visual gates and native performance measurements pass.

### Full-rate execution studies

The Pavilion uses Ultra XeGTAO with nine slices, three steps and both
directions per step, up to 54 horizon depth fetches for a covered texel.
Reuse the rotating screen-ray basis and factor the affine view-ray
difference and normalization out of redundant per-side work. The
comparison keeps the depth pyramid, angular and radial sample counts,
visibility integral, denoise stages, radius and strength. Floating-point
reassociation can change an occasional nearest sampling decision. Require
the unchanged independent XeGTAO fixture, exact final depth/IDs, at most
0.002 p99 display-linear channel error, 0.001 RMS, and at most a 1%
increase in any clip's bright-motion error. Require a meaningful whole-GPU
saving as well as a shorter horizon interval.

Helmet has the highest depth-test sample count. Reuse the existing
alpha-tested, same-jitter depth generated for AO to reject provably hidden
Forward+ fragments before material/light evaluation. The geometry
derivatives precede the extra rejection. The normal strict depth/write path
still owns ties and picking. Keep this pass optional until it matches the
ordinary reference, including alpha-masked geometry and derivatives, and
saves more fragment cost than the extra depth read consumes. There is
no additional opaque draw pass in this study.

## Cost attribution

The native window trace measures per-pass intervals and recorded 235–303
draw submissions at the five clip medians. The GPU counter fallback
recorded 2.61 million depth-tested samples at Arrival, 2.75 million at
Exhibit, 4.27 million at Helmet, 3.02 million at Archive and 2.68 million
at Exit. Helmet passes about twice as many samples as the output pixel
count. These include temporarily visible draws that later lose depth.
Actual fragment invocations, individual GGX evaluations, hardware
bandwidth and rejected fragments remain unavailable.

The separate offscreen benchmark follows the same five camera segments.
The table reports medians across 90 frames. Each intervention has its own
comparison to ordinary rendering. The interventions remove different
combinations of work, so the savings are not additive.

| Offscreen control | Whole GPU ms | Forward+ ms | SSR ms | AO ms | TAA ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Ordinary | 41.75 | 10.40 | 3.82 | 17.02 | 5.41 |
| Local lights omitted | 35.60 | 3.70 | 3.81 | 17.02 | 5.39 |
| Shadow lighting and generation omitted | 39.41 | 8.88 | 3.83 | 17.00 | 5.42 |
| Environment and local probes omitted | 40.48 | 9.24 | 3.75 | 16.95 | 5.40 |
| SSR omitted | 36.70 | 9.34 | — | 16.98 | 5.41 |
| One history owner, native internal | 39.16 | 10.42 | 3.80 | 16.96 | 2.81 |
| One history owner, 7/8 internal | 32.38 | 8.20 | 3.01 | 13.04 | 2.76 |

Forward+ iterates the non-overflow light list and checks distance and
spot coverage before doing per-light BRDF and receiver shadow work.
The 6.70 ms forward difference from the local-light ablation covers
that full group. Shadow generation itself costs about 0.56 ms
directional, 0.25 ms spot and 0.15 ms point in this fixture. It is
distinct from receiver sampling inside the forward interval.
The indirect-light ablation changes environment and probe work together,
including map fetches and horizon processing. The GPU trace does not
give independent sampler and arithmetic totals. SSR affects both
forward MRT generation and its separate trace/compose pass. TAA's
motion prepass is around 0.4 ms. Bloom and grading take about 1.6–2.1 ms
at the clip medians. Exposure is about 0.04 ms. The optional optical
passes vary by shot and have their own distributions in the evidence.
[ForwardPBR.glsl](../../Hazel/Resources/shaders/ForwardPBR.glsl),
[SceneRenderer.cpp](../../Hazel/src/Hazel/Renderer/Scene/SceneRenderer.cpp),
[Metal temporal execution](../../Hazel/src/Platform/macOS/Metal/MetalTemporalAA.cpp)

### Scheduling and pacing result

At 180 Hz, two drawables reduced ordinary render-to-present medians
by roughly 22–39 ms. The GPU then showed gaps and p95 intervals worsened
to about 45–56 ms. The available drawer pool and the retained Metal
command/allocator slots have different lifetimes. The application still
observed up to three retained slots because retirement is polled.
Test-only minimum-duration presentation rounded 30 FPS to the existing
display refresh grid. At Exhibit in the one-history 7/8 case, median
latency fell from 97.7 to 75.5 ms, while median presentation intervals
rose from 33.4 to 39.0 ms. Pacing is therefore rejected with this
two-drawable loop. A 60 Hz deadline would use two refresh periods.
No 60 Hz or variable-refresh display was tested. The current unscheduled
loop provides no fixed cadence on another monitor, and the expensive
ordinary shots exceed even the two-refresh timing budget. A future
display-link experiment should separate early CPU frame admission from
drawable lifetime instead of reducing the drawable pool alone.
[CAMetalDisplayLink](https://developer.apple.com/documentation/quartzcore/cametaldisplaylink)

The native Apple OpenGL 4.1 fallback observed a peak of one outstanding
application fence in the tested Exhibit window. The fence was polled
with zero timeout, and the observed count describes this workload
only. Apple GL owns the real queue limit. GL CPU/swap timings and elapsed
queries do not supply positive presented times. The Metal scheduling
experiment establishes no corresponding OpenGL latency claim.
[Application loop](../../Hazel/src/Hazel/Core/Application.cpp),
[Metal present and retirement](../../Hazel/src/Platform/macOS/Metal/MetalDevice.cpp),
[macOS GL swap](../../Hazel/src/Platform/OpenGL/OpenGLContext.cpp)

### Reconstruction decision

| Clip | Ordinary TAA | Four-sample reference from Stage 1B | One history, 7/8 | Two histories, native | Two histories, 7/8 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Arrival | 47.14 | 32.46 | 53.63 | 48.00 | 52.11 |
| Exhibit | 34.03 | 24.15 | 43.93 | 41.20 | 45.07 |
| Helmet | 13.21 | 13.52 | 19.92 | 16.59 | 18.21 |
| Archive | 21.64 | 12.93 | 19.42 | 22.10 | 22.52 |
| Exit | 32.43 | 22.84 | 37.84 | 32.85 | 37.27 |

Scores are RMS bright-region motion residual in display codes, where
lower is better. Both histories preserve separate identities and
radiance when those contributors appear in the current input. That
still fails when jitter misses a thin contributor entirely or samples
an unstable radiance peak sparsely. Stronger history feedback alone
also failed the existing obsolete HDR highlight test in both variants.
A realistic follow-on needs a compact visibility signal independent
of expensive shaded samples and a shading-change signal with a proven
normal/material and HDR validity contract. Start with thin geometry
and tagged radiance fixtures before adding full-view history storage.
Avoid another dense shading pass as a production dependency.

At 1080p the 7/8 study rasters are 1680×945. In the full two-history
tour the presented median/p95/p99 were 33.42/39.00/44.57 ms. It
missed 583 of 2,300 33.8 ms intervals. The two-history native 1080p
output peaked at about 727 MiB in tracked attachments versus 668 MiB
ordinary. The single-history 7/8 experiment peaked at about 631 MiB.
These are total attachment peaks for the assayed workload, independent
of separately sampled native device memory. Neither reconstruction
meets the Pavilion motion gate. The two-history results show a
throughput improvement without a qualified quality tradeoff.

### Qualified optimization

The full-rate AO implementation at `18f391e` keeps the authored
54-tap Ultra horizon, shape and native internal resolution. Across
the five matched 1080p live clips, its horizon medians fell from
12.63–15.93 ms to 9.51–11.77 ms. Whole GPU medians fell from
38.08–47.49 ms to 34.36–43.27 ms in the matched VSync-on controls.
Helmet's presented median/p95 changed from 50.14/50.14 ms to
44.57/44.57 ms. It is still over 33.3 ms. The measured whole-frame
result includes unchanged downstream work, and the measurements are
separate from the offscreen ablation table.

The same-session 80-second run used the exact committed library at
1920×1080 internal and output. Ordinary TAA and full-rate AO both
crossed the tour seam. The whole GPU median fell from 40.24 to 36.02 ms.
Presented median/p95/p99 went from 39.00/44.57/50.14 ms to
33.42/44.57/44.57 ms. Intervals above 33.8 ms fell from 1,655 of 1,958
to 1,030 of 2,184. Both tracked attachment peaks were 667.6 MiB.
The upper-tail result and deadline misses keep sustained 30 FPS open.

Native Debug and Release source-free fixtures passed with the exact
committed library. The independent 16,384-ray geometric AO reference
measured 0.0541 RMS against the 0.15 limit. Across 200 fixed frames,
all depth and picking outputs matched exactly. The worst frame p99
absolute display-linear channel error was 1.79e-7 and aggregate RMS
was 4.44e-7. The bright motion metric moved by less than 0.000001
display codes in each clip. The input affects AO arithmetic only.
The original archived reference still uses its original shader assets.

The AO prepass fragment-rejection experiment never reached native
measurements. The first route generated an unused static sampler and
the adjusted route failed Metal uniform binding reflection. Its patch
and build logs are archived locally and it is excluded from the runtime
tree. The published timing and layered prototype detections do not
depend on that experiment.

## Integrated qualification and retained evidence

- **XeGTAO math PASS.** Native Debug and Release consumed the isolated
  committed library with source absent. The independent geometry, signed
  depth/identity, lighting separation and three-frame retirement gates
  passed. Ordinary temporal cancellation, resets, view isolation and
  serialized-edge equivalence passed separately.
- **Native product smoke PASS.** The editor presented after a physical
  resize from 1280×720 to 1120×760 and retired all attachments. The signed
  local Pavilion export completed actual Nutella startup, 60 or more
  rendered frames and normal shutdown on Metal and Apple OpenGL 4.1
  from an unrelated working directory under source/SDK isolation.
  Metal had 62 positive presentations and zero pending attachment bytes.
  The scope is local product smoke with ordinary runtime settings.
- **Reconstruction FAIL.** The two candidate kernels ran with native
  validation and relocated shader libraries. Both failed the existing
  obsolete-highlight test and the matched Pavilion quality gates.
  Full-tour capture retained history through the wrap, with zero
  resets over 1,609 frames. The fixed 640×360 authored-effects movie
  includes Helmet at 20 camera samples per second. The example file
  is `build/rendering-production-recovery/pavilion-stage1c-tour.mp4`.
  It documents the rejected two-history path at 560×315 internal.
- **Stage 1 INCOMPLETE.** Reference mode stays reproducible from its
  archive. Owner review requires a reconstruction with demonstrated
  thin-edge, glint, disocclusion and Helmet improvements. High-tier
  30 FPS cadence remains open. No new tier was approved. Windows,
  Linux, Intel GPU, VRR and dedicated optical selector checks remain
  outside these native M4 results. Preserve the editor cleanup for
  dedicated inspector verification.

The CPU/GPU timeline, per-pass data and raw decision metrics are
available in the [timeline](evidence/PavilionRecoveryStage1C_v1/timeline.png),
[window timing](evidence/PavilionRecoveryStage1C_v1/timing.json),
[offscreen ablations](evidence/PavilionRecoveryStage1C_v1/offscreen.json),
[reconstruction](evidence/PavilionRecoveryStage1C_v1/quality-layered.json),
and [AO reference](evidence/PavilionRecoveryStage1C_v1/ao-geometric-reference.json).
Full native captures are under `/var/tmp/hazel-stage1c`, including
`capture/exhibit/pavilion.gputrace` and `Pavilion-live.trace`.
The local archive `build/rendering-production-recovery/stage1c` stores
the initial snapshot, independent renderer delta, rejected depth
experiment, matched shader artifacts and the audit scripts. Apply
the initial snapshot over `71262ae` before the incremental study
patch when reconstructing its complete experimental tree.
