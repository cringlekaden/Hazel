# Rendering production recovery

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
