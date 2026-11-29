# Reflection architecture Phase 0

**INCOMPLETE. Keep the planar capture as a diagnostic.** The experiment starts at
`9843626908e2faf0849df737f7bd8ec17db574a7` on `feature/3d-foundations`.
The half-size planar capture recovers valid reflections from geometry that SSR
cannot see. It fails the Pavilion motion, contrast, GPU, and memory gates. The
trace-result contract is validated independently of the planar decision.

## Renderer contract

`SceneRenderView::PlanarDiagnostic` is a transient request for one horizontal
world-space plane and one receiver UUID. The resolve also checks the receiver
picking ID, reconstructed height, geometric normal, and XZ bounds. The capture
reflects the view matrix and flips face winding for the forward draw, including
double-sided material handling. A per-fragment plane clip leaves the standard
camera projection available to cull the reflected view and fit directional
cascades. Opaque and masked primitives use the existing ForwardPBR shader. Its
normal alpha-discard path remains active. The capture uses its own valid
directional, spot and point shadow draws and resolves local probe/global IBL
lighting. It uses private scene-linear FP32 radiance. The capture disables SSR,
AO, TAA, photographic processing, and recursive planar requests. The
independent full-size reference constructs a right-handed reflected look-at
basis in double precision and projects into its own horizontal orientation.

Both APIs pass the capture explicitly into the HDR resolve, before scene TAA
and photography. Metal's consumer packet owns the planar producer, its
attachments and nested shadow packets until GPU completion. OpenGL renders its
capture before the resolve and uses distinct framebuffer images. The floor uses
in-bounds bilinear capture taps with finite nonnegative radiance and valid alpha.
The diagnostic uses the existing roughness fade and cutoff. It has no roughness
mip or material-normal displacement. Invalid samples retain the existing probe
and global IBL contribution. Composition is
`max(base + coverage * (reflected * DFG_occlusion - weighted_fallback), 0)`.
The replaced term is single-scatter indirect specular. Direct, diffuse, and
multiscatter contributions stay in the base.

### Diagnostic SSR result

The existing bounded traversal emits one result in the opaque raster grid.
The three FP32 output views keep the opaque depth and signed receiver ID.
Coordinates have bottom-up row order on both APIs.

| Output | Channels |
| --- | --- |
| Hit | Subpixel source X and Y in full-resolution pixels, rasterized source standard-Z depth, final coverage. An unsupported hit is `(-1, -1, 1, 0)`. |
| Status | Low and high unsigned 16-bit pieces of the signed source ID represented exactly as floats, termination, pre-reconstruction confidence. Unsupported source bits encode `-1`. |
| Receiver | Standard-Z depth, world-space octahedral repaired shading normal XY, perceptual roughness. |

Termination values in order are ineligible, receiver horizon, degenerate
projected ray, screen exit, ray end, budget exhausted, thickness, backface,
self hit, and supported. A supported crossing can have zero final coverage.
Source and receiver positions can be reconstructed with the submitted frame's
raster matrices. The ID locates the current draw. Temporal validation will also
need stable draw identity and previous opaque visibility. The Phase 0 path
contains no hierarchical traversal or reflection history.

## Geometry and composition

The independent FP64 fixture intersects rays from the floor against finite
source and blocker planes. At half size, native Metal 4 and Apple OpenGL 4.1
both recover all 4,775 guarded supported wall samples and all 301 intentionally
offscreen samples. They also recover all 132 wall samples whose source is
occluded in the main camera but visible in the reflected view. Planar has zero
leaks in the 375 guarded mirror-blocked samples and the 37,528 guarded misses.
SSR recovers zero intentionally offscreen samples. The existing SSR gallery
wall oracle is a separate test of screen-supported traversal.

For supported SSR diagnostics, the reported source ID and depth match the
addressed main-view texel exactly. Receiver depth matches the corresponding
opaque pixel exactly. A short eight-step budget emits explicit exhaustion.
The geometry metrics check these properties on both perspective and
orthographic views. Among 4,643 independently guarded wall rays with visible
source coverage, Metal reports 4,630 correct first-hit IDs and OpenGL 4,617.
The remaining rays missed, and neither backend chose a wrong first-hit ID.
The p95 projected hit error is under 0.24 pixels in both projections.

The numerical composition fixture uses the prepared Warm IBL with the sky
disabled. It checks the GPU outputs against a double-precision reconstruction
of the composition inputs. This exercises valid full and partial coverage,
invalid zero-coverage capture samples, nonzero IBL fallback, and the roughness
cutoff. Across the two projections, each API checks 49,906 zero, 1,604 partial,
and 8,288 full floor samples, plus 8,844 lit rough pixels. Maximum error is
below 4e-8. Signed IDs and depth are identical in all matched AA-off fixture
views. The fixture also checks exact color preservation on unrelated
reflectors using the same material.

## Pavilion motion

The fixed-gain study runs the original camera track at 30 Hz for 40 frames
starting at 8.5, 15.5, 25.5, 48.5, and 62.5 seconds. It uses gain 0.5 and
disables photographic effects. The separate near-subpixel floor fixture uses
the authored camera and ±2.2 mm translation. Metal also repeats the five clips
with scene TAA and 16 warmup frames. The direct control isolates the
directional and punctual single-scatter GGX lobe without SSR, IBL, diffuse, or
multiscatter. The raw trace pass records coverage and identities separately
from those direct-light glints. At registered floor anchors, crossings of
the 0.01 SSR coverage threshold in arrival, exhibit, and exit are
73 / 55 / 21 on Metal and 177 / 82 / 39 on OpenGL. The GLSL fixture and
readback association preserve the existing precision differences. The
trace separates budget exhaustion, rejected thickness and backfaces,
and supported hits with insufficient final coverage.

The following values are RMS frame deltas of the error against the matched
full-size reflected reference in the floor contour region, in display luma
codes. Contrast is measured on the same region's reflection contribution. The
archived views contain no qualifying floor contours for helmet or archive.

| Clip, Metal spatial | Probes | SSR | Planar | Planar contrast error |
| --- | ---: | ---: | ---: | ---: |
| Arrival | 17.71 | 17.81 | 20.26 | −32.8% |
| Exhibit | 27.09 | 18.34 | 20.51 | −28.0% |
| Exit | 17.26 | 16.65 | 10.91 | −29.3% |
| Floor sweep | 2.25 | 2.36 | 2.77 | −33.1% |

The planar view restores recognizable glazing, uprights, and exhibit geometry
on the floor. Its bright reflected details are coarser than the reference in
the arrival and exhibit shots. Exit improves by 34.5% on the Metal contour
metric. The arrival, exhibit and floor sweep worsen. OpenGL shows the same
direction of change. Metal TAA lowers the planar contrast error to 6.2–11.7%
on the three floor clips, outside the 5% gate. All four Metal controls reach
TAA phase 56 in each clip without a second reset. This is scene TAA
coexistence evidence. The SSR path has no independently accumulated reflection
history.

## Native cost

Apple M4, macOS 27.3, Release, physical 1920×1080. For each stationary pose
the harness rotates probe-only, SSR-only, planar-only and combined ordering.
It uses four warmup groups and 15 timed groups. Each value is the paired
difference from probes only, median / p95 ms. Metal records completed
offscreen packet GPU timestamps including readback. Apple OpenGL uses an
elapsed query around the renderer, excluding readback. Costs include the
complete reflected-view draws and shadows. They are comparable within each
API.

| Pose | Metal planar | GL planar | Metal combined | GL combined |
| --- | ---: | ---: | ---: | ---: |
| Arrival | 4.24 / 4.58 | 36.88 / 38.51 | 6.67 / 7.87 | 37.69 / 38.87 |
| Exhibit | 3.71 / 4.14 | 36.98 / 38.21 | 5.73 / 6.30 | 37.48 / 38.83 |
| Exit | 3.08 / 3.27 | 38.61 / 40.64 | 4.37 / 4.51 | 38.87 / 39.84 |

The planar median / p95 target was 2 / 3 ms and the combined target was
4.5 / 6 ms. Floor-heavy poses add 246–249 draws. The recorded Metal CPU
render/encode interval rises by 4.7–5.3 ms in these poses. GL CPU submission
includes driver-side work and stalls under its synchronous renderer path.

The diagnostic capture uses 11.87 MiB logical at 960×540 for FP32 color,
signed ID, and depth. Native Metal allocates 12.25 MiB per active capture,
above the 10 MiB target. The arrival packet additionally owns approximately
86.7 MiB of duplicate shadow storage. The planar-only diagnostic uses the
existing approximately 112.3 MiB active Metal SSR surface to apply the
receiver replacement. That surface is also present in the SSR-only and
combined packets. The four-view timing process measured a 1.13 GiB peak for
all live Metal attachments. This includes cached allocations for different
controls. All 380 submissions completed with zero errors and zero pending
bytes at shutdown.

## Regression evidence

The pinned Release control and the current shaded SSR resolve match byte for
byte on 54 Metal Gallery readbacks. On the 37 comparable OpenGL readbacks,
IDs and depth are exact and the maximum color difference is 4.77e-7.
The frozen thin-stripe fixture still recovers 14,043 supported samples on
Metal and 14,003 on OpenGL, with zero false hits on 12,816 guarded misses
per API and configuration. The static-probe reference and moving SSR
Gallery pass on both APIs in Debug and Release. Frozen Multiscattering_v2
passes the component, direct and grazing furnace, and paired-image gates
on both APIs in both builds. Continuous-model component error stays below
1e-4. The additional Release 3D parity run passes 135 paired captures
and the independent per-backend oracles.

Metal's planar fixture passes cancellation, three gated submissions, view
reset, and resize. The queued packets reproduce the serialized color,
signed IDs and depth. Both build configurations complete 29 submissions,
zero Metal errors, and zero pending bytes at shutdown. Native OpenGL
orders commands through its context and verifies exact AA-off coverage.
The shader packer verified the updated std140 layout and emitted both Metal
libraries without warnings. C++ emits the recorded baseline warnings in
the unchanged tests and component definitions.

## Reproduce

Use the existing prepared SSR Gallery and Pavilion. The tests consume the
native capabilities of the selected backend. The analysis script requires
NumPy and Pillow.

```sh
python3 scripts/hazel.py build --config Release --tests \
  --target MetalShaderTools --target MetalRenderer2DQuadSmoke \
  --target MigrationRenderer2DSmoke
python3 scripts/macos/metal_shaders.py --config Release \
  --output Hazel/Resources/shaders/metal
python3 scripts/macos/reflection_phase0.py fixture --project \
  'build/ssr-clean-gallery-command/SSR Gallery/SSR Gallery.hproj' \
  --output build/phase0-fixture
python3 scripts/macos/reflection_phase0_metrics.py geometry build/phase0-fixture/metal
python3 scripts/macos/reflection_phase0.py pavilion --project \
  examples/RenderingShowcase/RenderingShowcase.hproj --output build/phase0-pavilion
python3 scripts/macos/reflection_phase0_metrics.py motion build/phase0-pavilion/metal
```

Use `timing`, `sweep`, `trace`, and `temporal --backend metal` with the same
Pavilion descriptor for the other comparisons. The retained control in
`build/reflection-phase0/control-resources` uses the GLSL and Metal packages
from `9843626`, recorded by hash alongside saved baseline smoke executables.
The release control reran the Gallery wall oracle on both APIs. The other
captures and summaries are also under `build/reflection-phase0/`. The final
timing population is `timing-verified`. The comparison sheets are
`comparison-metal.png` and `comparison-opengl.png`. The arrival, exhibit,
and exit APNGs show all four matched reflection modes at playback speed.

This checkpoint supports using the trace contract in subsequent hierarchical
SSR work. The full-cost planar version stays experimental. No authoring or
public setup workflow changed.
