# Pavilion Stage 1B — adaptive visibility and shading

## Reference and decision gates

Stage 1A remains the frozen comparator. Its quarter-pixel 2×2 grid uses
separate coverage, forward radiance, SSR and scene-linear integration, plus
independent center picking/depth. Before editing, the working diff, untracked
inputs, smoke executables and shader resources were captured under
`/var/tmp/hazel-stage1b/oracle`. The branch base is `5a51fd4`. The editor
control change and earlier unrelated work are present in that snapshot.
The 16-sample spatial images and the independent 64/256-sample glint
measurements retain their original meaning.

Use the ordinary TAA playback, full dense and coarse-AO dense controls.
The interactive goal is 16.7 ms presented intervals at 1080p on the M4.
Also report matched whole-frame GPU and CPU times and tail intervals.
In offline motion studies require retention of at least half of the
dense bright-region gain in Arrival and Exhibit against ordinary TAA.
Helmet must meet or improve on ordinary TAA, and the other clips must
stay within 5% of that control. Check image error, trails, SSR visibility
and AO contact/silhouette behavior independently. Compare exact center IDs
and depth for any runtime path. Keep the existing visual, lifetime, source-free
packaging and owner gates.

## First implementation and discriminating tests

1. Separate GPU feedback, CPU submission and presentation intervals in the
   visible Pavilion smoke host and timestamp SSR composition separately
   from its opaque upstream producer. Count surviving forward samples in
   a separate occlusion-query run; this measures depth-tested visible work
   and can include a result overwritten by a later draw. Public counter
   support must be established before assigning fragment invocation, texture
   traffic, or helper-thread counts.
2. Test a material-selected opaque pipeline specialization. A native
   function constant removes shader discard only for non-masked,
   non-planar-clip draws. Coverage, physical shading, depth order, HDR,
   AO and reflection ownership stay intact. Compare it at the dense rate
   with coarse AO before judging it on ordinary TAA.
3. Evaluate display half-rate XeGTAO using the existing depth-guided
   upsample on the ordinary TAA grid. Keep radius, falloff and visibility
   semantics. Examine actual contact and thin-edge differences against
   same-grid AO. AO changes alone carry no spatial-quality claim.
4. Use dense current-frame visibility to measure whether pixel-level
   owner/depth compatibility predicts interchangeable shading. Contrast
   this with an oracle using the actual per-sample radiance differences.
   Evaluate paired rows with owner/depth-checked temporal reprojection
   before committing to a new GPU history format. A diagnostic that
   still needs the dense input has no native performance claim.

No runtime defaults change in these experiments. The native study keeps
the shader/coverage controls independently selectable. If resource rates
still exceed the interactive target, the production proposal must reduce
shaded samples and attachment traffic together.

## Proposed full integration

```mermaid
flowchart TD
  V["Masked raster visibility at known spatial positions"] --> G["Classify surface, depth and material/light footprint"]
  G --> Q["One lighting evaluation for compatible coverage"]
  G --> H["Independent samples for mixed, thin or high-frequency coverage"]
  A["Reconstructed XeGTAO, shadow and light data"] --> Q
  A --> H
  Q --> R["Owner-matched HDR and reflection data"]
  H --> R
  R --> T["Per-owner motion, validity and temporal accumulation"]
  T --> L["Linear integration, exposure and camera processing"]
  P["Exact center depth and picking"] --> L
```

The diagram describes the target. The dense and TAA controls are executable
today. The adaptive dispatch and per-owner temporal inputs require a
qualified implementation. Tiling may remove multisample backing storage
for data consumed within a Metal render pass. Screen-space traversal,
cross-tile AO and temporal history still need explicit stored inputs.

## Additional elimination and contact tests

The attachment trace exposed a second dense image after reflection
composition. Its per-sample ID and depth are redundant for the spatial
resolve. A fused candidate evaluates the same four reflection receivers in
a display-sized pass and integrates their output in linear HDR. It reads
center IDs directly from the existing center stream and copies its exact
depth. This trades four evaluations in separate fragments for four in one
fragment. It may reduce bandwidth even if the longer fragment raises time.
Require matching IDs/depth and maximum display-linear color error no larger
than 2e-5 before using the storage estimate.

Test half-rate AO against the existing full-rate XeGTAO contact and
silhouette fixture, sweeping a thin and a thick occluder over eight raster
phases for each camera projection. The half-rate test retains exact depth
and IDs. Numerical promotion requires p95 absolute visibility error no
higher than 0.08 per pose on the full-rate contact support and no missing
contact bands in the moving comparison. Existing XeGTAO gates still apply.

## Native cost and storage

The table gives 1080p M4 offscreen medians across 54 timed frames at
three fixed Pavilion poses, after six warmups per pose. Whole GPU is
the submission start-to-end interval. Pass counters have smaller,
potentially overlapping scopes. The attachment peak includes live and
retiring generations. The device peak is sampled Metal
`currentAllocatedSize`, which includes allocations outside the tracker.

| Path | Whole GPU ms | Forward+ ms | SSR ms | AO ms | TAA or box resolve ms | Attachments MiB | Device MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Ordinary Metal TAA | 44.30 | 12.81 | 3.42 | 17.36 | 5.46 | 515.1 | 888.6 |
| Dense spatial, display-grid AO | 82.36 | 45.17 | 12.85 | 18.80 | 1.63 | 940.8 | 1349.1 |
| Dense, opaque specialization | 78.97 | 41.78 | 12.85 | 18.79 | 1.62 | 940.8 | 1349.1 |
| Dense, separate local-light ablation | 52.26 | 15.11 | 12.90 | 18.84 | 1.64 | 918.6 | 1301.3 |
| Dense, separate shadow ablation | 74.01 | 37.18 | 12.98 | 18.82 | 1.63 | 854.1 | 1260.9 |
| Dense, separate SSR ablation | 71.27 | 44.37 | — | 18.82 | 1.65 | 491.5 | 900.3 |
| Dense, serial fused SSR | 83.11 | 44.94 | 14.07 | 18.79 | fused | 748.5 | 1156.8 |
| Dense, memoryless SSR resolve | 88.26 | 46.01 | 17.96 | 18.78 | tile store | 748.5 | 1160.8 |
| Dense, specialized opaque and serial fused SSR | 80.79 | 42.51 | 14.47 | 18.82 | fused | 748.5 | 1156.8 |
| Dense, specialized opaque and memoryless SSR resolve | 85.28 | 42.33 | 18.97 | 18.86 | tile store | 748.5 | 1160.8 |
| Ordinary TAA, specialized opaque and half-rate AO | 30.31 | 11.53 | 3.47 | 4.76 | 5.46 | 515.1 | 870.1 |

Local-light ablation removes 30.05 ms from the forward interval.
It eliminates list iteration, range and cone tests, local shadow taps
and per-light BRDF work together. Suppressing shadows separately removes
7.99 ms from Forward+, including directional and local receiver work.
These ablations overlap. A spotlight shadow lookup can fetch 16 atlas
texels with a receiver-plane correction at each tap. Point lights
generally fetch four and can fetch more near a cube corner. Material
maps, interpolation and geometric derivatives serve direct and indirect
shading within each fragment. The depth-test run counted a median
9,427,432 passing samples on the dense grid and 2,356,909 ordinary,
approximately fourfold across the same area. It excludes failed-depth
and helper work and perturbs normal execution.

The Metal 4 device exposes timestamps in the public counter query. A
separate Instruments trace exported only RT-unit activity as a named
GPU counter and no per-pass counter intervals. It yields no credible
fragment invocation or bandwidth count for this raster workload. The
ablation and depth-tested coverage measurements bound the investigation
while leaving rejected fragments, texture cache traffic and exact shadow
tap totals unmeasured.

A combined control removes local lights, shadows, SSR and AO entirely.
Dense then takes 14.96 ms whole offscreen GPU and 9.52 ms Forward+.
The ordinary grid takes 12.07 ms whole GPU. This is a stripped-workload
diagnostic. The complete dense path still needs every removed effect,
and that control leaves about 1.7 ms of the interactive goal for them.
Independent ablations show a pass-layout and shading-rate problem beyond
resolve cost.

The serial and memoryless variants remove the dense post-SSR image, saving
192.25 MiB in the attachment tracker. Both increase whole GPU time.
Across 200 frames, all 311,040,000 display-linear RGB values and exact
center IDs and depth matched the dense opaque control in each variant.
The serial shader evaluates four receivers per fragment. The tile shader
uses sample-frequency shading, quarter-pixel programmable positions and
an FP32 hardware resolve. The main dense world and reflection inputs
cross pass boundaries. The tile outputs stay local to a render pass and
need no residency-set registration. M4 validation rejected an early
version that attempted such registration.
[Apple Metal MSAA sample](https://developer.apple.com/documentation/metal/improving-edge-rendering-quality-with-multisample-antialiasing-msaa?changes=latest_m_3&language=objc),
[programmable sample positions](https://developer.apple.com/documentation/metal/positioning-samples-programmatically),
[Apple GPU statistics](https://developer.apple.com/documentation/xcode/analyzing-apple-gpu-performance-using-counter-statistics?changes=_9_3)

Rerunning the frozen executable reproduces all 200 published fixed-exposure
frames exactly. The current variant with all Stage 1B switches off also
reproduces them exactly. Opaque specialization alone lowers Forward+ cost
but changes 2,034 RGB values beyond the fixed 2e-5 threshold, with a
maximum error of 0.00102. Both resolve variants also match the frozen
output exactly when using the original opaque shading. Specialization
remains experimental. An earlier capture
combining intermediate binaries and packages had much larger divergence
and was excluded from the matched timing and resolve-quality comparisons.

The dense control already runs AO once on the display grid and applies it
to the dense opaque grid with depth-guided reuse. The median horizon loop
alone takes 15.92 ms of the 18.80 ms AO total. Half-rate AO cuts the
ordinary-grid AO time by 73%, using one quarter as many horizon pixels.
Exact depth and IDs passed. All perspective poses missed the 0.08 contact
gate, reaching 0.141 on a thin occluder. Thin orthographic poses reached
0.099. Thick orthographic poses stayed within 0.076. A lower-rate
visibility field needs a conservative depth/normal footprint and separate
edge evaluations where one footprint merges occluders. The existing
XeGTAO fixture and its independent reference retain their contracts.

The native Apple OpenGL 4.1 center-grid fallback ran at 46.89 ms median
`GL_TIME_ELAPSED`. Its query scopes an OpenGL workload and is reported
separately from Metal submission feedback. Live presentation and memory
counters are unavailable for this GL run.

## Presented cost

The physical console was unlocked for the controls. Results are 1080p
after 30 positive warmup frames at each extent, on the same track
segment in the visible Pavilion smoke host with authored effects.
VSync was disabled by request. The machine also produced valid 720p
timestamps. CPU time scopes scene submission.

| Mode | Positive intervals | Presented median / p95 ms | Whole GPU median ms | Scene CPU median ms |
| --- | ---: | ---: | ---: | ---: |
| Ordinary Metal TAA | 90 | 38.99 / 44.56 | 38.65 | 10.02 |
| Dense spatial, original AO | 89 | 111.41 / 122.56 | 112.55 | 6.26 |
| Dense spatial, display-grid AO | 89 | 72.42 / 77.99 | 72.43 | 6.54 |
| Dense, opaque specialization | 90 | 66.85 / 72.42 | 67.88 | 6.50 |
| Dense, specialized opaque and serial fused SSR | 89 | 67.06 / 73.51 | 68.02 | 6.75 |
| Dense, specialized opaque and memoryless SSR resolve | 89 | 72.42 / 78.20 | 71.95 | 6.40 |
| Ordinary TAA, specialized opaque and half-rate AO | 89 | 27.64 / 35.33 | 27.13 | 8.31 |

The console locked after the controls and reopened for the candidate
window runs. Both fused candidates completed and retired after the
two-extent run. Peak tracked attachments during the native 720p–1080p run
were 1,470 MiB for dense coarse AO and 1,192 MiB for the fused variants.
This includes queued frames and the previous drawable extent. The local
optical quality selector still needs dedicated live inspector verification.

## Coverage and temporal admission

The replay uses native 2×2 radiance, IDs and depth, frozen ordinary TAA
and independent 4×4 captures of the same static scene with camera
movement. Guarded history projects previous-world positions, checks
ID and depth and excludes mixed-owner pixels. The percentages describe
this capture. The bright-motion scores measure adjacent-frame residual
luma RMS in display codes against the finer reference.

| Clip | Same owner/depth | HDR-compatible oracle | Sparse history admitted | Dense | One shade per owner | Paired rows + guarded history | Ordinary TAA |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Arrival | 97.0% | 49.4% | 93.3% | 32.46 | 40.61 | 57.91 | 47.14 |
| Exhibit | 97.2% | 44.9% | 50.1% | 24.15 | 35.47 | 38.39 | 34.03 |
| Helmet | 98.0% | 34.2% | 89.2% | 13.52 | 30.73 | 22.38 | 13.21 |
| Archive | 99.0% | 13.3% | 0.0% | 12.93 | 26.04 | 13.23 | 21.64 |
| Exit | 95.9% | 21.5% | 0.0% | 22.84 | 31.68 | 34.76 | 32.43 |

Surface equality misses high-frequency direct and reflected radiance.
The HDR-compatible classifier uses hindsight from the already shaded
samples. It establishes an opportunity and carries no GPU cost estimate.
The sparse replay with matching history still fails Arrival, Exhibit,
Helmet and the Exit bound. Coverage needs a per-owner depth and motion
record associated with its HDR contribution. Reproject and validate those
contributions before scene-linear integration. Disocclusion, camera cuts,
resize and exposure changes require their own validity handling. Thin
geometry can be flagged by observed sparse coverage and owner changes.
[Unreal TSR thin geometry](https://dev.epicgames.com/documentation/en-us/unreal-engine/thin-geometry-detection-with-temporal-super-resolution),
[Decoupled Sampling](https://research.nvidia.com/publication/decoupled-sampling-graphics-pipelines)

## Helmet and finer references

With SSR disabled, ordinary TAA measured 13.207 bright-motion codes
against an independent 16-sample reference. Dense spatial measured
13.509, a 2.29% increase. The standard fixed-exposure study was about
+2.4%. The regression persists with SSR absent and camera focus/glare
fixed. Dense spatial still improves spatial RMSE and motion residual over
the complete Helmet region. The remaining failure is in bright features.

In the isolated frame-14 direct-light peak on `MetalParts_low`, center
luma is 12.47, 16 spatial samples integrate to 2.32, and both 64 and
256 give 2.19. The 2×2 grid gives 4.20. Fine coverage is one mesh
and the spotlight dominates the response. Prior normal substitution
reduced that peak substantially. This identifies a sampling challenge in
the imported normal and BRDF response. The qualification used the same
source assets and material model.

At Arrival, the 0.089-pixel direct highlight measures 447.94 luma at
center and 61.26, 44.13 and 44.88 at 16, 64 and 256 samples. These local
high-sample tests constrain individual glints. The fixed full-scene
motion reference remains the frozen 16-sample raster, with unresolved
fine features recorded in the original sampling study.
[Sampling feasibility](sampling-feasibility.md),
[Direct specular study](direct-specular-stability.md)

## Decision and continuation

- **Reference retained.** The exact four-sample mode remains in the
  frozen workspace capture. The serial and tile resolves preserve its
  output and reduce storage, with a whole-GPU cost increase.
- **Ultra/Cinematic INCOMPLETE.** It needs cheaper input shading and
  a Helmet result at least as stable as ordinary TAA.
- **High/Interactive FAIL at this checkpoint.** Ordinary TAA itself
  exceeds the 16.7 ms goal. The dense schedules exceed the target by
  substantially more. The faster half-rate AO control fails contact
  fidelity and does not recover Arrival or Exhibit.
- **Architecture.** Preserve the Forward+ BRDF, local-light lists,
  source textures, shadow contracts and exact center stream. Prototype
  a compact depth, primitive and instance producer with spatial coverage
  and alpha-mask evaluation. Use projected texture/normal gradients,
  light footprint and shadow boundaries for shading admission. Give
  mixed or uncertain coverage independent evaluations. Compact eligible
  work before shading so reuse reduces invocations and traffic together.
  Associate HDR and coverage history with their owners. Keep translucent
  and world-2D work on the conventional post-opaque path, with the existing
  single-grid OpenGL fallback.
- **Visual and product acceptance INCOMPLETE.** The matched authored-effects
  five-clip comparison is
  `build/rendering-production-recovery/pavilion-stage1b-motion.mp4`.
  The fused and tile studies bypass ordinary center-owned TAA on mixed
  samples. A new jointly qualified temporal path and owner review
  remain open. No shipping quality tier or runtime default was promoted.

## Regression and distribution

Native Metal Debug and Release builds ran the targeted XeGTAO fixture
with API/GPU validation and three queued-frame lifetime coverage. Release
ordinary TAA passed its serialized-equivalence, cuts, resets, cancellation
and destruction checks. Release compared the five clips from relocated
resources with shader source removed. Debug also exercised the memoryless
Helmet shot with only relocated shader artifacts. The native EditorLayer
resized 1280×720 to 1120×760 and issued positive presentations before
normal shutdown. The signed Release Pavilion Nutella export ran the
ordinary runtime on both Metal and OpenGL from an unrelated directory,
through the maintained source/SDK isolation harness. It completed 60 or
more rendered frames and normal teardown, with 62 positive Metal drawable
presentations and zero pending Metal attachments. This is local Apple M4
coverage. Windows, Linux, Intel GPU, long-session, and manual inspector
acceptance remain open. The rerun produced no new first-party warnings
from the Stage 1B source changes.

Launch the existing tour with
`python3 scripts/hazel.py run Nutella --config Release --metal --project examples/RenderingShowcase/RenderingShowcase.hproj`.
The maintained `study.py temporal` entry point exposes the local
`spatial-coarse-ao`, `--profile`, `--capture-owners` and `--clip`
research controls. Use `fused-normal` or `tile-normal` to isolate the
resolve from opaque specialization.

[Native timings and memory](evidence/PavilionRecoveryStage1B_v1/timing.json),
[coverage replay](evidence/PavilionRecoveryStage1B_v1/coverage.json),
[reference and qualification metrics](evidence/PavilionRecoveryStage1B_v1/verification.json)

The local archive `build/rendering-production-recovery/stage1b` has the
initial snapshot and frozen executables under `oracle/`, with their shader
resources, a manifest, the Stage 1B tracked delta and study scripts.
Keep the original snapshot and incremental patch in that order when
recovering an experimental source tree. Full captures, instrument logs
and source-free package checks are retained under `/var/tmp/hazel-stage1b`.
