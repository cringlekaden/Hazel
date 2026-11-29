# Reflection architecture Phase 1

The Phase 1 candidate is opt-in for native qualification. Production control
is the fixed-step SSR at `9843626`, with the Phase 0 diagnostic contract
available as a matched control. The implementation retains the authoritative
SceneRenderer and Forward+ passes, the scene-linear single-scatter reflection
replacement, and the existing spatial reconstruction and probe fallback.

## Predeclared decision gates

- Matched world ray distance, projected reach, projection, exposure, motion,
  and physical resolution. Recover at least half the baseline misses that
  have independently validated screen support within that reach. Preserve
  correct first-hit IDs, zero guarded false hits, and exact within-backend
  picking and raster depth.
- Use the original five Pavilion clips and near-subpixel floor sweep. At
  registered floor anchors, compare 0.01 effective-confidence crossings with
  TAA disabled. Require at least 20% fewer spurious crossings. Preserve
  contour residual within 5% in each affected clip, mean luminance within
  2%, and supported contour contrast within 5%. Record Metal's existing
  scene TAA separately.
- For the spatial tier, the architecture recommendation gives OpenGL a
  1080p total GPU overhead cap of 3.0 / 4.0 ms median / p95 and a logical
  72 MiB cap. The 2.5 / 3.0 ms and 112 MiB Balanced targets describe the
  later Metal temporal tier. Use the measured production baseline and the
  requirement against substantially increased cost for the full-rate Metal
  spatial prototype. Measure the existing 720p, 1080p and 1440p increment
  over the same scene with SSR disabled.

The Phase 0 renderer, diagnostic tests, scripts and design record have a
local Git tree under `refs/hazel-checkpoints/reflection-phase0`. A binary
patch, pre-edit tracked worktree patch, shader resources and hashed control
artifacts were captured under `build/reflection-phase1/checkpoint/`. The
branch, real index, and unrelated edits are preserved.

## Decision

**FAIL for Phase 1 integration. Retain fixed-step SSR.** The full-resolution
candidate recovered supported hits, but lost previously correct thin-stripe
crossings, missed the Metal recovery and Pavilion stability gates, and raised
GPU cost on both backends. Preserve the candidate as an opt-in diagnostic in
`refs/hazel-checkpoints/reflection-phase1-experiment` and in the binary patch
under `build/reflection-phase1/checkpoint/`. The active runtime uses the exact
pre-experiment code, including the Phase 0 diagnostics. The branch remains at
`9843626`. Neither a history pass nor a production planar path was added.

## Candidate geometry

The two alternating per-view R32F atlases pack up to six conservative levels
above the opaque depth buffer. Each level takes the **minimum** standard-Z
depth of its 2×2 children. Standard Z increases away from the camera on both
backends after viewport mapping. At odd dimensions, a covered sample on the
edge is repeated for reduction. The level-zero address is still the exact
opaque depth texel. The alternating images keep every reduction read distinct
from the attachment being written on OpenGL 4.1. Both backends use raster
reductions. The weighted XeGTAO hierarchy serves a different purpose.

Traversal is a stackless, front-to-back projected cell walk. Standard-Z depth
is affine along the projected line for both camera projections. A coarse cell
can be skipped when the farthest ray endpoint lies in front of its nearest
stored depth, with a small FP32 margin. Potential intersections descend to a
full-resolution cell. The leaf solves the crossing within that cell and applies
the inherited world-space thickness, normal-facing, and receiver self-hit
checks. The ray clips at the near plane and exits at the screen boundary, far
depth, fixed-step projected reach, or explicit iteration budget. The existing
Phase 0 status, source ID, depth, hit coordinates, confidence, coverage, and
receiver association are retained. A separate diagnostic view reads the
hierarchy. Color reconstruction, geometric-horizon behavior, and probe
replacement are unchanged in the candidate.

The minimum bound cannot prove a supported hit within a leaf. A ray entering a
pixel already behind its nearest visible surface may cross a silhouette or a
surface thickness the raster lacks. The candidate terminates on a thickness
rejection. The four lost thin-stripe samples identify this conservative
termination policy as an unresolved correctness case. Continuing blindly
past it could select a farther surface through an occluder. Offscreen and
camera-hidden geometry remain absent from either SSR path.

## Independent checks

Native Metal 4 and Apple OpenGL 4.1 Debug and Release match CPU brute-force
minima at 321×181, 17×11, 2×1, and 1×1. The masked fixture records 743 covered
samples and 299 holes. It verifies masked depths in the hierarchy. The
independent masked-silhouette first-hit check remains open. In the separate
FP64 Gallery wall test, each API finds
all 5,762 guarded first hits with zero guarded false hits. The Phase 0 wall
fixture measures 1,504 of 1,517 guarded perspective first-hit IDs on both
backends, up from 1,491 on OpenGL and identical on Metal. Both preserve 3,126 of
3,126 orthographic first-hit IDs. No reflected wall leaks into the 144 guarded
mirror-blocked perspective samples. Those samples contained 20 red responses
in the fixed-step Phase 0 trace fixture.

| Matched-reach stripe | Metal recovered | OpenGL recovered | Previously correct raw IDs lost per API |
| --- | ---: | ---: | ---: |
| Static perspective | 71/151 (47.0%) | 111/191 (58.1%) | 3 |
| Moving perspective | 62/142 (43.7%) | 85/165 (51.5%) | 1 |

The matched reach uses the original world-distance limit and the original
projected stride cap for each physical resolution. The FP64 oracle requires
main-view source visibility, a valid stripe at the intersection, and no
intervening blocker. Out-of-reach samples do not count as misses. The
candidate introduces zero guarded false red hits across 12,816 static and
12,886 moving guarded misses per API. The independent oracle records six
ambiguous wrong IDs in the static test and three in motion, already present in
the fixed-step render. All previously correct in-range orthographic samples
are preserved (9,984 static and 9,423 moving, per API). Discrete status retains
budget exhaustion separately from a finite ray end or screen exit. The
iteration limit and the inherited projected step cap share the budget code.
On the moving Metal
perspective stripe, the exhaustion count dropped from eight to two. Exact
within-backend opaque depth and signed picking comparisons pass.

## Pavilion motion

Both backends replay the five original 40-frame sequences at 30 Hz, fixed gain
0.5 and 960×540 physical resolution. The comparison generator checks matching
view-projection matrices frame by frame. Each frame includes four matched
controls: probes only, fixed-step SSR, hierarchical SSR, and isolated direct
GGX. The direct highlight still moves on the helmet and archive controls. Its
luminance and the scene TAA results are separate from the SSR confidence trace.
Contact sheets and playable arrival, exhibit, and exit APNGs are under
`build/reflection-phase1/`, with additional TAA-on exhibit and exit APNGs
for Metal. The TAA-on captures use matching matrices and accumulation phases.

| TAA off, floor anchors | Arrival | Exhibit | Exit | Pooled |
| --- | ---: | ---: | ---: | ---: |
| Metal fixed → hierarchy | 73 → 73 | 55 → 53 | 21 → 37 | 149 → 163 (+9.4%) |
| OpenGL fixed → hierarchy | 177 → 73 | 82 → 52 | 39 → 37 | 298 → 162 (−45.6%) |

These are observed 0.01 coverage crossings on registered floor anchors with
screen support, a proxy for spurious transitions. Metal's exit confidence
change at p95 increases from 0.342 to 0.503. Its exit whole-region frame-delta
residual increases from 4.87 to 5.33 display luma codes. TAA-off contour
residual remains within 5% in all five clips. The ±2.2 mm sweep improves on
OpenGL (5.29 → 4.14 codes) and changes little on Metal (4.13 → 4.16). With
Metal scene TAA enabled, the exhibit contour residual rises from 28.67 to
30.32 codes (+5.7%), and the exit frame-delta residual rises from 4.09 to
4.37. OpenGL has no corresponding scene TAA run.

The held-pose supersampled SSR reference controls for camera motion. It is
built from the original SSR renderer and is not an independent reflection
oracle. Full-region mean luma is within 1% in these motion runs. An additional
comparison on the fixed control's nonzero Phase 0 SSR coverage finds a
supported-region archive luma difference of −2.14% on Metal and +7.90% on GL.
Its contour stencil gives arrival contrast within 1% on both APIs, exhibit
within 14.1%, and exit errors of +42.35% and +43.76% respectively. The fixed
control also fails the latter contrast checks.

The independent full-resolution mirrored view from Phase 0 provides a
second comparison on the three floor clips. The mask intersects the authored
floor receiver with the fixed control's coverage of at least 0.01. Contrast
uses the gradient of the reflection contribution above probe lighting. This
mask selects a fixed set of comparable pixels. The FP64 fixtures remain the
independent source of first-hit identity.

| Mirrored-view comparison | Metal luma / contrast error | OpenGL luma / contrast error | Metal contour residual, fixed → hierarchy | OpenGL contour residual, fixed → hierarchy |
| --- | ---: | ---: | ---: | ---: |
| Arrival | +9.34% / −10.55% | +9.52% / −10.42% | 19.85 → 19.22 | 20.18 → 19.52 |
| Exhibit | +0.92% / −13.68% | +1.05% / −13.71% | 22.96 → 21.94 | 23.05 → 21.99 |
| Exit | +4.42% / −20.58% | +5.14% / −20.61% | 9.51 → 7.94 | 9.46 → 7.87 |

The candidate fails the 2% luma gate on arrival and exit and the 5% contrast
gate on all three clips. The mirror-based exit contour residual improves by
about 17% on both APIs. Metal still shows more fixed-threshold exit coverage
transitions and higher exit frame-to-frame variation against the held-pose
reference.

## Native performance and resources

Apple M4, macOS 27.3, Release. Offscreen costs are paired GPU overhead over
SSR disabled after four warmup frames, with 15 samples per physical extent.
The pinned fixed-step binaries and shader assets predate the hierarchy.
Metal packet timing includes readback. OpenGL queries cover the renderer up
through display composition and exclude readback.

| Resolution | Metal fixed → hierarchy, median / p95 ms | OpenGL fixed → hierarchy, median / p95 ms |
| --- | ---: | ---: |
| 1280×720 | 1.91 / 2.38 → 2.10 / 2.49 | 0.70 / 0.87 → 1.81 / 2.25 |
| 1920×1080 | 3.18 / 3.33 → 3.93 / 4.24 | 4.36 / 4.68 → 5.62 / 6.18 |
| 2560×1440 | 5.57 / 5.65 → 6.81 / 7.09 | 6.68 / 7.38 → 8.10 / 9.06 |

| Resolution | Metal build / trace only / fused resolve, median ms | OpenGL build / trace only / fused resolve, median ms |
| --- | ---: | ---: |
| 1280×720 | 0.18 / 1.67 / 1.63 | 0.33 / 1.44 / 1.56 |
| 1920×1080 | 0.19 / 3.01 / 3.23 | 0.39 / 3.06 / 3.30 |
| 2560×1440 | 0.19 / 5.24 / 5.53 | 0.42 / 5.17 / 5.52 |

The trace-only diagnostic changes the destination stores, so the 1080p
difference (about 0.22/0.23 ms) estimates reconstruction cost. The 720p Metal
samples do not resolve that difference. OpenGL serializes per-pass elapsed
queries, with 13 valid paired samples at 1440p for the fused run. The complete
overhead above uses the separate whole-frame benchmark. The Metal spatial
candidate adds 24% median GPU time at 1080p versus fixed-step SSR. The OpenGL
candidate exceeds the spatial 3.0 / 4.0 ms cap. The later Metal Balanced
targets are not applied as spatial acceptance gates.

Metal positive presentation callbacks at 720p give median whole-frame GPU
times of 7.42 ms off, 9.29 ms fixed and 9.64 ms hierarchical. At 1080p they
are 14.51, 18.31 and 18.94 ms respectively, with 85–91 completed positive
presentations per mode. These repeat a stationary Pavilion pose with AO off.
GL results are offscreen. The GL harness has no native presentation timestamps.

At 1080p the inherited full-resolution sidecars account for 110.74 MiB
logical, and the hierarchy adds 3.25 MiB. This configuration exceeds the
72 MiB OpenGL spatial cap. At 1440p the atlas requests 5.77 MiB logical and
allocates 6.02 MiB on Metal. The entire workload's tracked peak rises from
751,472,624 to 757,780,720 bytes. Sampled native peak rises from 760,086,528
to 766,410,752 bytes. Metal retains the atlases with the per-view completion
packet and uses explicit barriers between dependent reductions. GL keeps the
per-view texture and framebuffer ownership and recreates the atlases on size
changes. Native resize and invalidation pass, including three gated Metal
submissions with live geometry and attachments. All 114 timed Metal submissions
complete with zero errors, pending bytes, or live attachment generations at
shutdown. GL resource sizes are logical, with no driver allocation counter.

## Regression status and reproduction

The existing native SSR Gallery and static probe suites pass in Debug and
Release on both backends. Gallery retains exact depth and IDs, determinism,
probe-sensitive composition, and Metal AO/TAA coexistence. The removed-wall
fixture reports zero stale red. Frozen Multiscattering_v2 passes the native
numerical, component, paired-image, and retirement gates on both APIs in
both configurations. The Phase 0 numerical replacement fixture
covers 49,906 zero, 1,604 partial, and 8,288 full samples plus 8,844 lit rough
pixels, with peak error below 4e-8. The preserved single-scatter replacement
operates on scene-linear HDR, retaining direct, diffuse, and multiscatter
lighting. Bundled Metal shaders pass a native fixture with shader sources
removed. Focused builds report the existing `Entity`, `ScriptableEntity`,
and text fixture warnings. The Phase 1 code introduces no new first-party
compiler warnings. The renderer's production controls, shipping shader
packaging, and public authoring workflow are unchanged after restoring the
input.

The pre-edit tracked state with the Phase 0 diagnostics is available in
`refs/hazel-checkpoints/reflection-phase1-input`. The matching binary patch
is `build/reflection-phase1/checkpoint/candidate-runtime.patch`. The separate
complete `candidate.patch` also contains this record and the metrics script.
The `checkpoint/` and `candidate-artifacts/` directories under
`build/reflection-phase1/` hold the original and candidate executable and
shader snapshots respectively. Pre-existing local edits are part of the
input checkpoint and do not need to be removed to reproduce the experiment.

With the archived runtime patch applied to that input, use the native build
and shader commands in `reflection-phase0.md`. Add `--hierarchical` to
`reflection_phase0.py` for `fixture`, `pavilion`, `sweep`, `trace`, and Metal
`temporal` runs. Repeat with the option omitted for the fixed-step inputs.
`screen_reflections.py --thin static` and `--thin moving` generate the stripe
fixture before and after, and `reflection_phase1_metrics.py thin OLD NEW`
compares them against the FP64 oracle. Use `reflection_phase1_metrics.py
mirrored-floor OLD NEW --supported OLD_TRACE` with the captured Phase 0
Pavilion reference. Use `screen_reflections.py --benchmark`
for the paired whole-render timings and `--pass-timing resolve` or `trace`
for the pass measurements. The per-backend result JSONs, harness logs,
`visual.py`, and `timing-summary.json` under `build/reflection-phase1/` are the
recorded inputs and reports. No frozen reference was regenerated.

Half-rate tracing and tile classification were deferred because the matching
full-rate candidate misses the correctness and motion gates. A narrower
precision or sampling configuration could reduce resource cost but would
need to requalify those same gates. The captures are ready for owner
inspection as rejection evidence. Phase 1 is not ready to integrate.
