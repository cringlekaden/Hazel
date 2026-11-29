# SSR intersection and reflected-motion decision

**INCOMPLETE against the Pavilion acceptance gates.** The baseline is
`9843626908e2faf0849df737f7bd8ec17db574a7` on `feature/3d-foundations`.
Production shaders and resources remain at this revision. The earlier
[Pavilion temporal investigation](../../examples/RenderingShowcase/TEMPORAL-QUALITY.md)
and its experimental resources remain available separately.

## Gates and workload

The predeclared gates are in `build/ssr-intersections/gates.md`. A candidate
had to recover half the supported thin-fixture misses, preserve guarded false
hits, reduce spatially measured confidence instability by 20%, and reduce
reflection-contour residual variation by 10% in an affected tour segment,
with no more than 5% regression in other affected clips. GPU increments had
to stay within 0.50 ms median and 1.0 ms p95 at 1080p on both native APIs,
with zero additional persistent memory for an intersection-only change.

The Pavilion comparison uses the original 8.5, 15.5, and 62.5 second clips
and the subpixel floor sweep. The primary comparison retains authored
exposure, optics, BRDF/IBL and TAA. Independent controls use the same fixed
gain and supersampled reference as the prior study. A spatial-only repeat
uses Metal with TAA disabled. The display reference still uses Hazel SSR.
It measures image differences against a held-pose approximation. The FP64
geometric fixture independently measures intersection correctness.

## Intersection findings

The test adds 11 bright unlit stripes, a planar reflector, and a dark occluder.
Twelve camera poses for each projection provide 14,791 guarded floor samples
whose expected stripe is present in the camera's ID buffer. The oracle
reports 666 source samples hidden by the camera-visible blocker and 635
whose expected stripe lacks matching raster coverage. Neither has the depth
support needed by the trace. The motion analysis additionally intersects
the actual mirror ray with the blocker in FP64.

- **Missing crossings.** All 318 orthographic no-crossing samples with an
  analytically visible stripe were beyond the production pixel budget.
  Increasing sample coverage inside the original range cannot recover them.
  Ten perspective no-crossing cases on each backend were within reach.
  The production stride can skip a covered texel or step over the first
  relevant crossing before refinement starts.
- **Thickness.** Of 109 supported Metal perspective thickness rejections,
  89 chose the expected stripe ID and 20 chose another ID. The 109 exceeded
  the thickness maximum. The stepped trace can first enter a stripe's
  raster footprint after the reflected ray has already moved behind its
  depth. OpenGL rejected 41 additional cases on the lower bound, with
  computed penetration between `-4.22e-7` and `-1.16e-7` world units.
  Verifying the signed crossing in window depth and clamping reconstruction
  roundoff recovered 40 OpenGL samples with zero guarded false hits. In the
  spatial OpenGL clips, the same experiment reduced arrival frame-delta RMS
  from 13.24 to 12.90 display codes and changed exhibit and exit by less
  than 0.04 codes.
- **Confidence.** On Metal, 218 orthographic samples with a valid trace
  stayed below the reflected red threshold and had pre-filter confidence
  below 0.1. Another 32 returned zero traversal confidence. The range fade
  and polished hit footprint both affect the final probe transition. In the
  perspective fixture, 12 of the valid but dim hits had support below 0.85.
- **Identity.** With an effective confidence threshold of 0.01, visiting
  every crossed texel recovered 68 additional correct perspective stripe
  IDs on Metal and 108 on OpenGL. Both versions selected a different
  stripe ID in six supported perspective cases. The geometry guard outside
  all stripe footprints recorded zero false red hits across 12,816 samples.

The candidate uses contiguous cell traversal, inspired by production DDA
and tile-boundary stepping, with no added hierarchy or compute pass.
Same-cell plane variants enforce support at the projected intersection.
An exhaustive local-plane variant evaluates the visible hit plane even when
the constant texel depth did not trigger a crossing. None made the original
range sufficient for the orthographic controls.
[McGuire and Mara](https://jcgt.org/published/0003/04/04/paper.pdf) ·
[AMD FidelityFX SSSR traversal](https://github.com/GPUOpen-Effects/FidelityFX-SSSR/blob/master/ffx-sssr/ffx_sssr.h)

| Candidate | Metal supported fixture hits | OpenGL supported fixture hits | Guarded false hits |
| --- | ---: | ---: | ---: |
| Production | 14,043 | 14,003 | 0 |
| Confirm final window-depth sign | 14,043 | 14,043 | 0 |
| Same-cell plane refinement | 14,043 | 14,043 | 0 |
| Contiguous cells | 14,110 | 14,110 | 0 |
| Contiguous cells with plane refinement | 14,100 | 14,100 | 0 |
| Exhaustive local planes | 14,099 | 14,099 | 0 |
| Contiguous cells, 50% more projected reach | 14,668 | 14,668 | 0 |
| Coarse steps, 50% more maximum stride | 14,610 | 14,582 | 0 |

## Matched motion and cost

With TAA disabled, at the registered exit floor receivers, production
recorded 30 confidence threshold crossings across 559 active pairs. Cell
traversal gave 50 across 585 and extended reach gave 76 across 883. The
p95 confidence delta increased from 0.369 to 0.526 and 0.556 respectively.
At exhibit, ordinary cell traversal reduced p95 from 0.130 to 0.123,
short of the gate. The baseline fixed-gain floor residual moved from
4.10 to 4.01 display luma codes with ordinary cell traversal. Its exit
residual increased from 4.09 to 4.51, and extended reach reached 5.85.
With TAA disabled, ordinary cell traversal also increased exit residual
from 4.87 to 5.34. Extending the coarse stride keeps the production step
count, but produces 54 exit confidence crossings across 851 active pairs
and an exit residual of 5.57. Per-clip contour and near-match metrics are in
`build/ssr-intersections/comparisons.json`.

The serialized Release Gallery benchmark uses 15 alternating SSR on/off
pairs per resolution, after four warmup pairs. Values below are the difference
between a candidate's and production's median on/off GPU interval.
Metal measures completed offscreen work including readback. OpenGL uses
its elapsed GPU query. These are separate native cost measurements.

| Extent | Cells on Metal | Extended on Metal | Cells on OpenGL | Extended on OpenGL |
| --- | ---: | ---: | ---: | ---: |
| 1280×720 | +1.06 ms | +1.56 ms | +0.90 ms | +1.13 ms |
| 1920×1080 | +2.80 ms | +4.01 ms | +1.48 ms | +2.68 ms |
| 2560×1440 | +4.86 ms | +7.03 ms | +3.29 ms | +4.71 ms |

At 1080p, extended reach increased the paired p95 by 4.14 ms on Metal
and 2.89 ms on OpenGL. See `serial-performance-delta.json` for the
full increments and `serial-perf-*` for the raw runs.

Metal peak attachment bytes matched exactly at 477,651,200. All 114
submissions completed in each run with zero errors and zero pending bytes
at shutdown. The experiments made no changes to the attachment layout.

## Reflected correspondence

The fixture translates the camera by 0.025 world units per pose and, in
the moving case, translates the source stripes by 0.035 units per pose.
The independent planar oracle reflects the hit through the receiver plane,
applies the reflected object's known previous transform, and projects that
virtual point with the previous camera. Previous source visibility requires
the expected ID and depth, positive projection, interior bounds, and a
mirror path clear of the analytic blocker. Static geometry retains its
world hit transform. For moving geometry, projecting the current real hit
with the previous camera alone misses both object motion and mirror parallax.

On native Metal images in the moving-stripe orthographic fixture, the
analytic prior position matches red reflection in 7,459 of 7,463 eligible
previous samples, versus 3,068 using receiver motion. In perspective the
counts were 2,453 and 2,154 of 3,406. Motion discrepancies were 1.28 and
0.98 pixels p95 at 320×180. There were 919 orthographic and 604 perspective
current hits without validated previous source visibility. The static
perspective fixture showed identical nearest-sample overlap for the two
mappings at this step size, although their continuous coordinates differed.
The earlier 4.81-pixel Pavilion estimate is scene- and resolution-specific.

This measures correspondence error and potential sample reuse for planes.
It does not estimate how much of the whole tour's visible variation would
survive a temporal filter. The TAA-off exit data establishes a separate
spatial failure. Previous-visible hit identity and occlusion are prerequisites
for any reflected-radiance accumulation. Curved reflectors, discontinuities
and arbitrary point correspondence remain outside the planar oracle.
[AMD FidelityFX reflection reprojection](https://github.com/GPUOpen-Effects/FidelityFX-Denoiser/blob/master/ffx-reflection-dnsr/ffx_denoiser_reflections_reproject.h)

## Native qualification

- **PASS, focused SSR regression.** Production, cell traversal, and the
  final-depth sign experiment passed both Debug and Release on native
  Metal 4 and Apple OpenGL 4.1 on the M4. The gallery checks the FP64
  wall oracle, AA-off color determinism, picking/depth, screen-edge fade,
  and probe transitions. Metal also passed TAA coexistence and three-slot
  resize/reset retirement. Removing the reflected wall left zero stale
  red above the threshold in both production and cell traversal.
- **PASS, production PBR reference.** Both configurations and APIs passed
  the unchanged Multiscattering_v2 component and furnace tests.
  Continuous-model maximum component errors were below 0.00010. The
  test builds produced only the previously recorded warnings.
- **FAIL, Pavilion stability and timing.** No candidate met both the
  first-hit and moving-contour gates. Increased projected reach failed
  the cost gate. Source-free relocation and desktop presentation of the
  experiments were outside this offscreen decision.

## Reproduction

Run `scripts/macos/screen_reflections.py` against the prepared SSR Gallery
for each native configuration. The thin fixture uses the same project and
executables with `HAZEL_SSR_INTERSECTION_STUDY=1` and optionally
`HAZEL_SSR_REFLECTED_MOTION=1`. The fixture exports signed IDs, depth,
linear display color, and the camera matrices. Commands and experiment
shader sources are in `build/ssr-intersections/`. The first-hit and motion
analyses consume those readbacks without modifying renderer resources.

## Decision

The range extension improves intersection coverage in the fixture, increases
Pavilion confidence switching and misses the GPU budget. Local plane
refinement and final-depth sign validation do not produce a meaningful
moving-tour improvement. No candidate qualified for production. The new
fixture stays in the native test harness. Shader experiments, signed-hit
diagnostics, command logs, and the matched videos are under
`build/ssr-intersections/`. The diagnostic resources are separate from
the shipped GLSL and Metal library.

For a future SSR slice, use the fixture's distinction between source
coverage, step exhaustion, and validated confidence to find a cheaper way
to reach visible cells. Use the planar correspondence and prior-visibility
oracle before allocating history. Where a hero reflector provides usable
planar geometry but its sources are commonly outside the screen, evaluate
a separately budgeted planar reflection against the probe fallback.
