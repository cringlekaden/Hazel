# Rendering production recovery

[Pavilion production polish](pavilion-production-polish.md) continues after
Stage 1D with showcase geometry, lighting, camera and presentation work.

[Stage 1D](pavilion-stage1d.md) separates measured geometry coverage from
within-surface shading error, evaluates a native visibility prototype, and
records the decision to retain ordinary TAA for production.

[Stage 1C](pavilion-stage1c.md) records the single-shading and frame
admission experiments, native five-shot and full-tour timings, and the
qualified full-rate AO optimization at `18f391e`. The current M4 goal
is a well-paced 30 FPS, with 20–30 FPS available for a demanding Ultra
configuration once the moving image qualifies.

[Stage 1B](pavilion-stage1b.md) records the native cost breakdown, live
Pavilion presentation timings, Helmet isolation, experimental pass
decisions and the next visibility/shading architecture. The production
rendering milestone remains open.

## Initial checkpoint

Local baseline `9174125`, remote baseline `9843626` at audit. The worktree
contains additional reflection diagnostics, shadow studies, assets and
qualification changes. They are separate from the reconstruction work and
remain attributable to their original trees. See the
[guidance reconciliation](../agents/AI_AUDIT_NOTES.md).

### Current image formation

```mermaid
flowchart TD
    Scene["Scene::DrawView / SceneRenderer::Collect"]
    Scene --> Shadow["Directional cascades and spot/point shadow depth"]
    Scene --> Grid["Metal light tiles and optional XeGTAO depth"]
    Scene --> Opaque["Sky and opaque/masked ForwardPBR at one sample"]
    Shadow --> Opaque
    Grid --> Opaque
    Assets["Cooked mesh, base/normal/ORM/emission; global IBL and local probes"] --> Opaque
    Opaque --> HDR["FP32 scene-linear RGBA, signed picking ID, depth"]
    HDR --> SSR["Optional fixed-step SSR with same-grid depth/normal, BRDF weight and probe fallback"]
    SSR --> Color["Current scene-linear color"]
    HDR --> Color
    Scene --> Center["Metal TAA: separate unjittered MotionPBR, depth and ID"]
    Color --> TAA["Metal TAA: cubic current/history, nearest-depth motion proxy, ID/depth rejection, HDR clipping"]
    Center --> TAA
    TAA --> World["Resolved HDR + exact center ID/depth, then world 2D"]
    Color --> World
    World --> Camera["Exposure metering; shutter and DOF; bloom/glare and lens effects"]
    Camera --> Present["Tone mapping, white balance/grading/LUT, lens warp and display transfer"]
    Present --> UI["Screen UI, editor/player presentation"]
```

`SceneRenderer` owns pass ordering and per-view state. `Renderer3D`
chooses forward, depth and rigid-motion variants. AA-off and OpenGL render
the camera's center grid. Metal TAA shifts the opaque/AO raster by a Halton
phase and separately rasterizes stable center depth, IDs and previous clip
coordinates. SSR reconstructs and composes on the current opaque grid before
TAA. Its optional worktree planar/debug branches are study controls.
SSR surface attachments add two RGBA16F guides and a FP32 fallback term to
the ordinary HDR, signed R32 and depth attachments.

`TemporalAA.metal` spatially gathers across owners, selects one nearest
center-depth owner, and tags the accumulated HDR with that owner's ID and
depth for the next frame. Two GPU-only history generations are reused in
queue order. Stable depth and ID come from the center pass. Camera metering
uses resolved world HDR. The shutter uses depth and rigid motion, DOF uses
depth, and bloom/flare are computed through the scene-linear camera chain.
The output attachments carry picking and depth through the host presentation
path. Source entry points include [SceneRenderer.cpp](../../Hazel/src/Hazel/Renderer/Scene/SceneRenderer.cpp),
[MetalTemporalAA.cpp](../../Hazel/src/Platform/macOS/Metal/MetalTemporalAA.cpp),
[TemporalAA.metal](../../Hazel/Resources/shaders/TemporalAA.metal) and
[WorldPresentation.glsl](../../Hazel/Resources/shaders/WorldPresentation.glsl).

### Established causes and failed approaches

- **Coverage and radiance are independent.** The Arrival ring's 447.94
  center luma integrates to 44.88 over a 16×16 fine raster. The highlight's
  horizontal half-maximum chord is 0.089 px, and the same pixel includes
  background. Ordinary MSAA preserves geometric occupancy but reuses a
  fragment's radiance. True 4× sample shading preserves both evaluation
  frequencies but can still miss a narrow peak (0.22 at that site). At
  Exhibit, a high radiance error survives uniform coverage. Mixed coverage
  accounted for 37%, 56% and 71% of measured squared direct-motion residual
  near the Arrival, Exhibit and Helmet features.
  Local evidence: `docs/design/sampling-feasibility.md`.
- **Filtering a smooth lobe does not reconstruct visibility.** The tested
  footprint filter approximated a continuous Exhibit glint well at one site,
  failed composed motion/grazing gates, and did little for the mapped Helmet
  or discontinuous Arrival site. The weaker finite emitter proxy and a
  scratch emitter translation did not deliver meaningful integrated gains.
  Local evidence: `docs/design/direct-specular-stability.md`.
- **Center-owned history misrepresents integrated color.** The previous
  selective 4× replay improved composed TAA-off results by 31–55%. Ordinary
  TAA regressed Arrival and Exhibit on that input, and the Helmet image error
  increased 12.5%. A nearest center-depth proxy can belong to a different
  surface from a jittered sample. It cannot reproject two contributors moving
  differently. Same-owner checks on that proxy and neighborhood clipping
  cannot retroactively recover the lost ownership. The prior results prove
  the mismatch and regression, with the exact causal share still unmeasured.
- **Reflection visibility has its own failure modes.** Fixed-step marching
  misses geometry, and view-dependent hit/miss and confidence transitions
  change probe substitution at grazing angles. Planar capture restored
  geometric availability in controlled cases and failed Pavilion contrast,
  stability and cost gates. Hi-Z improved a subset of crossings while missing
  the full composition and performance gates. Hit-only history did not
  materially improve the Pavilion and failed moving controls. A real direct
  glint remains even with SSR off.
  [Planar](reflection-phase0.md), [Hi-Z](reflection-phase1.md),
  [hit history](reflection-hit-temporal.md)

### Architecture decision

**A. Single layered visibility/shading pipeline.** Evaluate continuous
surface footprints using material normal statistics and a geometric
projected-space distribution where neighboring samples share a surface.
Keep subpixel visibility and radiance coupled through opaque lighting and
reflection composition. Reproject identifiable samples at their own depth
and motion. Reject disoccluded or incompatible samples before integration.
Integrate scene-linear color and alpha to display resolution, with a
dedicated exact center stream for picking, depth-dependent optics and world
2D. Keep view-dependent specular and reflection changes available to history
validation. A single winner ID or velocity cannot describe blended radiance.

**B. Visibility buffer/deferred shading.** A compact sample-frequency
visibility buffer can let matching samples share work and shade boundary
samples independently. It introduces material sampling/gradient reconstruction
from visibility, transparent and alpha-mask contracts and new Metal/GL
ownership. The current evidence gives no basis for paying that migration
before measuring the single-forward-pass cost and temporal failure.

**Decision.** Use the current Forward+ producers and shared material math
for a dense native control. The experimental path renders the opaque grid
once at 2× per axis, including masked coverage and same-grid AO/SSR. Keep
four spatial samples until a linear box resolve emits base-resolution HDR.
The base center MotionPBR pass supplies exact depth/ID and shutter vectors.
The research path avoids recursive TAA and its single-owner history, so the
test discriminates acquisition from feedback. A second step can use
working-grid matching motion and short, surface-owned history before
integration, and measure whether sparse phases retain the dense result.
Test coverage masks/material footprints and light evaluation reuse before
choosing a shipping strategy. Preserve the one-sample Metal and GL paths
as executable controls.

Filament's material controls apply specular AA through roughness, which
addresses shading frequency. Projected-space NDF filtering addresses
derivative overestimation at grazing angles. Neither changes visible sample
ownership. Unreal TSR separates reprojection, disocclusion and shading
rejection, including flicker detection and higher-resolution history.
Hazel should adopt those separations where justified, without extending
their validity to motion the engine cannot describe.
[Filament material documentation](https://google.github.io/filament/main/materials.html),
[Tokuyoshi and Kaplanyan, JCGT 2021](https://jcgt.org/published/0010/02/02/),
[Epic TSR documentation](https://dev.epicgames.com/documentation/en-us/unreal-engine/temporal-super-resolution-in-unreal-engine)

### First slice and gates

The dense grid is a private Metal study setting, with no scene/archive
change. Existing packet ownership keeps all attachments resident through GPU
completion and retires old extents after queued users finish. Spatial mode
uses no history allocation. Its 2× axes quadruple pixel shading and
resolution-dependent attachments, including the SSR surface when enabled.
Measure actual added residency and native GPU cost at 960×540 and 1080p.
A forward replay is avoided, though a cheap center metadata pass remains.
Keep the experimental mode opt-in until there is a measured quality tier,
validated bounds at target resolutions and an accepted motion result.

Use the unchanged 1× and ordinary TAA controls. Check box arithmetic against
an independent FP64 box integral and stable depth/IDs against the center
control. Use the earlier independent 16/64/256 spatial references to
reproduce the true coverage and HDR failure modes. For matched new motion,
compare against finer-grid box integrals in scene-linear HDR. Track
convergence at peak sites. Run the same Arrival, Exhibit, Helmet, Archive
and Exit poses with fixed camera settings and then authored optics. Report
area/energy, frame-delta residual, ghost tails and detail in fixed regions.
For an improvement decision reuse the earlier 20% reduction in Exhibit and
one other hotspot, with at most 5% motion regression in any clip. Use a
separate shutter-time reference with subframe poses for shutter checks.
Record GPU render/resolve timing, peak live and retiring bytes, and exact
depth/ID agreement across transitions and resize. Require native validation,
Debug/Release, source-free artifacts and live visual review before a
production tier. Until then this is a study of the full forward path and
sampling cost. Public product docs follow a qualified tier.

### Dense grid results on Apple M4

At 960×540, five matched 40-frame tour clips used fixed −1 EV and the
authored shadow, AO and SSR settings. A separate 3840×2160 center raster
served as the 16-sample integration reference. The CPU inverted the fixed
Neutral tone curve, averaged the exposure-scaled values per pixel in FP64,
then applied Neutral and sRGB. Inversion round-trip error was below 1e−15
against the captured display floats. This is a same-engine spatial
reference with independent integration. Resolution changes affect texture
LOD, AO and SSR sampling. The result does not prove an exact BSDF or
reflection ground truth. The earlier isolated 64- and 256-sample cases
remain the convergence controls for glints.

Frame-delta RMS in display code values on independent bright support:

| Clip | 1× center | Ordinary TAA | Dense grid | Change vs TAA |
| --- | ---: | ---: | ---: | ---: |
| Arrival | 62.14 | 47.14 | 32.46 | −31.1% |
| Exhibit | 49.07 | 34.03 | 24.15 | −29.0% |
| Helmet | 23.54 | 13.21 | 13.52 | +2.4% |
| Archive | 25.11 | 21.64 | 12.93 | −40.3% |
| Exit | 48.20 | 32.43 | 22.84 | −29.6% |

All five clips reduced whole-region spatial RMSE and frame-delta error
against the corresponding ordinary TAA output. The bright support metric
passed the declared Exhibit, second hotspot and non-regression bounds.
The authored-optics capture is a separate A/B at the same times and 30 Hz.
It exercises real Pavilion assets and native rendering through
`Scene::OnUpdateRuntime` in the deterministic smoke host.

Release GPU timings use 18 measured frames after six warmup frames in
each of three poses. Times are offscreen intervals. AO includes depth
through assembly of visibility. Forward and resolve are their native
instrumented intervals. Peak attachments track Metal generations and lack
presented compositor work. Timings below are median/p95 in milliseconds.

| Extent and mode | Forward | AO | Resolve | Peak attachments |
| --- | ---: | ---: | ---: | ---: |
| 960×540 TAA | 4.01 / 5.62 | 4.37 / 4.45 | 1.34 / 1.36 | 196 MiB |
| 960×540 dense | 12.79 / 15.54 | 17.31 / 17.54 | 0.41 / 0.42 | 302 MiB |
| 1920×1080 TAA | 12.79 / 15.85 | 17.31 / 17.56 | 5.40 / 5.50 | 515 MiB |
| 1920×1080 dense | 45.54 / 50.46 | 68.75 / 69.69 | 1.63 / 1.74 | 941 MiB |

All four benchmark runs completed 72/72 submissions with zero GPU errors,
live attachment generations or pending bytes at teardown. Release ordinary
TAA qualification completed 1,249 command buffers with zero errors and no
pending bytes. The native HDR fixture checks an opaque moving diagonal
edge and mixed alpha against a separately submitted fine raster and FP64
oracle. Stable depth/IDs match the center control exactly. The Release
fixture also passed with three queued frames, resize while they were
pending, fourth-frame cancellation and source-free shader loading from a
relocated resource folder. Native OpenGL 4.1 rendered the center control
through the same showcase benchmark. No Apple GL dense tier is selected.
Positive presentation timestamps are blocked by the locked or unavailable
native GUI console. Owner review and production qualification are open.

Local evidence is in `/var/tmp/hazel-production-recovery`. The five-shot
authored comparison is `build/rendering-production-recovery/pavilion-motion-comparison.mp4`.
Run the local capture and metrics with the staged shader resources and the
current worktree's study tools.

```sh
study=examples/RenderingShowcase/tools/study.py
resources="$PWD/Hazel/Resources"
for mode in center authored spatial; do
  python3 "$study" temporal --reconstruction "$mode" --width 960 --float-readback --resources "$resources" \
    --output "/var/tmp/hazel-recovery-repro/$mode"
done
python3 "$study" temporal --reconstruction center --width 3840 --float-readback --resources "$resources" \
  --output /var/tmp/hazel-recovery-repro/reference16
python3 examples/RenderingShowcase/tools/reconstruction_metrics.py \
  --reference /var/tmp/hazel-recovery-repro/reference16 \
  --output /var/tmp/hazel-recovery-repro/results.json \
  /var/tmp/hazel-recovery-repro/{center,authored,spatial}
```

The dense grid establishes a quality target and fails interactive cost.
Keep it private and use it to evaluate lower shading density with matched
visibility. Preserve the frozen study verdicts and public runtime defaults.

### Follow-up experiment — AO at the display sample rate

The measured dense path spends most of its budget on AO and forward shading
at 4× the display pixel count. Test factoring AO computation independently
of opaque visibility. Keep the dense masked depth pass. Build the AO depth
pyramid and evaluate the horizon integral on one representative depth
sample per display pixel. Reconstruct the visibility term onto the dense
grid using the dense receiver depth and a depth-guided gather from the
coarse result. Use neutral screen AO when the receiver has no supported
depth tap. Forward shading and reflection composition continue to evaluate
the actual four subpixel owners. Compare this variant against the full
dense control and the original spatial reference on the same five clips.
Require the original motion bounds, no new AO edge halos or lost contact
detail, and a material reduction in AO cost. Keep the full dense path as
a control while evaluating this approximation.

The coarse-AO run matched the dense bright-region motion metric within
0.012 display code values across the five clips. With the same 54 timed
frames per extent, median/p95 AO fell to 4.76/5.00 ms at 960×540 and
19.06/19.55 ms at 1080p. The native forward intervals were 12.78/16.25 ms
and 46.01/51.04 ms. The 1080p peak tracked memory was 1,354 MiB, and the
primary attachment peak stayed at 941 MiB. Both benchmark runs completed
72/72 frames with zero errors and retired all tracked attachment generations.
Debug also completed the 640×360 five-clip capture with GPU validation
and relocated resources containing only compiled Metal shaders.

These results make AO reuse viable for further investigation, with
remaining review of contact detail at thin occluders. They leave forward
shading and the dense attachments as the dominant bottlenecks. The next
discriminating architecture test is sparse full-rate sampling driven by
visibility and material footprint. Test actual ground-truth occupancy
and angular error before sharing radiance between samples. Keep owner and
motion data paired before temporal blending. Densely shaded and ordinary
TAA controls remain available locally. Neither dense variant is a
production runtime tier.

## Camera control and dataflow audit

| Phase | Current ownership and finding |
| --- | --- |
| Physical lens | `SceneCamera` owns physical lens values and optional lens-driven projection. The inspector hides the legacy FOV editor when the physical lens controls projection. Retain archive data needed for legacy cameras and mode switches. |
| Exposure | The scene owns exposure defaults and a camera can inherit or override them. New HDR defaults are automatic. Legacy signed compensation migrates to manual physical exposure and the writer emits versioned settings. Auto metering uses pre-optics HDR and leaves the physical settings available for depth of field and shutter. |
| Depth of field | The signed circle of confusion uses axial depth and the active lens. Tracking follows an entity pivot with inverse-distance smoothing and a manual fallback. Near/far layers and focal transitions need matched tests for fractional foreground coverage. This is tracked focus and does not implement contrast- or phase-detection autofocus. |
| Shutter | Duration uses physical shutter seconds; angle uses frame time and is a separate artistic motion control. Test a moving radiance/visibility reference with subframe camera and object poses. TAA and the shutter currently share stable depth and rigid motion, so integrated subpixel shading adds a new boundary to test. |
| Glare and sensor | Bloom is a multiresolution HDR filter with a fixed knee. Flare maps a low-resolution highlight pyramid through ghost, halo and streak samples. Visible HDR supplies both the flare and dirt response. Aperture and lens surface data currently do not control the ghost pattern. Depth/ID remain coupled when the final lens warp changes source coordinates. |
| Color | Linear white balance precedes Neutral; grading, a display-linear 3D LUT and grain follow. UI composites after optics. The LUT reader and package already require explicit color domain and path validation. |

The local editor change removes the redundant aggregate **Optical quality** selector.
Its **Per effect** choice made no persistent edit. Camera presets and
the existing per-effect quality selectors continue to author the separate
settings. Release Hazelnut built successfully. Live inspector validation
is pending with the native console. This cleanup has no scene or archive
migration because the removed control did not own serialized data. The
six-phase redesign and photographic comparison remain open.

## Asset fidelity checkpoint

The [Flight Helmet preparation record](../../examples/RenderingShowcase/GLTF-AUDIT.md#source-fidelity-preparation-checkpoint)
describes the faithful source package and the 1K PNG preview accepted by
the existing importer. The first confirmed dependencies for the visor are
bounded source-resolution image preparation, a qualified dielectric and
transmission model, and a compositing path that preserves the distinction
between covered glass and alpha coverage.

## Qualification disposition

- **Guidance PASS.** All 11 skills and linked program docs are discoverable.
  Reconciliation and initial architecture decision are at `16347e2`.
- **Sampling engineering evidence PASS in scope.** Native Metal Debug and
  Release focused spatial fixtures, FP64 HDR arithmetic, exact center
  ID/depth, relocated shader artifacts and queue retirement passed. The
  bright-region metric met its stated motion bounds in the fixed capture.
  Release OpenGL center and ordinary Metal TAA controls ran successfully.
  No introduced first-party warnings were reported in the verified builds.
  [Motion metrics](evidence/PavilionSampling_v1/motion.json)
  [Native GPU and memory measurements](evidence/PavilionSampling_v1/metal-benchmark.json)
- **Interactive cost FAIL.** The private resolution multiplier still
  exceeds interactive frame time in the measured 1080p workload. The
  opaque shading and storage cost remains after the AO optimization.
- **Pavilion visual acceptance INCOMPLETE.** The authored 80-second
  comparison contains 1,609 native frames per mode at 640×360 and 20 Hz,
  including eight frames after the seam. Both captures traversed the same
  pose generator and measured a seam velocity difference of 0.00966416.
  Ordinary TAA had zero resets and kept history through the seam.
  The comparison file is
  `build/rendering-production-recovery/pavilion-full-tour-comparison.mp4`.
  Stage 1B added positively presented frame timings for the ordinary,
  dense reference and experimental controls. The owner's live review
  of a production candidate remains open.
- **Asset preparation PASS in scope.** The faithful source and verified
  PNG preview tool landed at `8339c06`. Native transmission and the
  preview's adoption into the active scene remain open.
- **Camera INCOMPLETE.** Release Hazelnut builds with the local control
  cleanup. Live editor inspection and photographic qualification remain.
- **Distribution and platform coverage.** Native shader relocation passed
  as above. Stage 1B adds a local source/SDK-isolated Nutella export
  smoke and a native EditorLayer resize smoke. Windows, Linux and Intel
  GPU runs remain open. Public runtime documentation and defaults stay
  with the currently qualified tier.

The renderer experiments, camera control change and study runner changes
are local worktree edits. This record preserves the qualified measurements
and the decision to keep the experiments out of the production branch.
