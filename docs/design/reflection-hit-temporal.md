# Hit-aware temporal SSR proof

The baseline is the restored fixed-step renderer at `9843626`, with the Phase 0
trace contract enabled only for diagnostic captures. This proof exercises a
horizontal planar receiver and scene-linear reflected radiance. Its independent
mirrored view is a measurement instrument. It uses the existing tracer in every
comparison, including no history and the receiver-only control.

## Gates declared before collecting candidate results

- **Geometry and fallback.** Reuse only a current supported hit at coverage
  of at least 0.01. Require an unchanged history epoch, stable receiver and
  source identities, matching reprojected receiver depth, world-space
  receiver and source normals with a dot product of at least 0.98, roughness
  deltas at most 0.03, and a previous depth/ID visibility test of the expected
  hit. Require agreement with the previous supported SSR hit and its source
  position. Current coverage and the probe contribution remain current. No
  radiance change from reflection history is permitted on any confirmed miss,
  invalid visibility, source removal, cut, or scene reset.
- **Controlled fixtures.** Preserve or reduce radiance RMSE versus the FP64
  planar oracle in both static and independently moving-source sequences.
  Hit-aware reuse must improve moving-fixture radiance RMSE by at least 10%
  versus the receiver-only control, without reducing reference stripe-edge
  contrast by more than 5%. Maximum history-induced luma error on guarded
  vacated/occluded samples is 1 display code, without multi-frame trails.
- **Pavilion motion.** Use fixed gain 0.5, equal cameras, sample phases, and
  exposure, with TAA off and with the existing Metal scene TAA. Require at
  least a 15% reduction in reflection-contour frame-delta residual in exit
  and a second floor clip or the floor sweep for each AA setting. Allow at
  most 5% residual regression elsewhere, 2% added mean-luma error, and 5%
  loss of reflected-edge contrast against the fixed-step control. Record
  both matched held-pose and independent mirrored comparisons where available.
- **Incremental cost.** Against fixed-step SSR, an integrated candidate must
  add at most 0.50 ms median and 0.90 ms p95 at physical 1080p on the M4
  (four warmup groups and at least 15 measured pairs), including any metadata
  and validation passes. Budget at most 24 MiB of additional native storage
  at 1080p including three queued frames and retirement; the experiment may
  analyze exact full-resolution frames offline. OpenGL retains deterministic
  fixed-step SSR. Isolated resolve timing and format estimates cannot qualify
  the integrated gate.

The proof blends one preceding raw reflected sample at a fixed weight of 0.5
when validated. It keeps present hit coverage outside history and does not
recursively accumulate the blended color. The bounded filter isolates the
value of reflected correspondence and bounds any history-induced lag to one
frame. A history sample is never used to fill a missed reflection.

## Decision

**FAIL for production. Retain fixed-step SSR and stop this temporal slice.**
Hit-aware reuse carried the correct geometry often, and it had essentially no
measurable effect on the Pavilion shimmer. The moving fixtures also missed the
10% radiance-error improvement gate. The experiment stays reproducible in the
local Git tree `refs/hazel-checkpoints/reflection-hit-temporal` and the binary
patches, packaged shader, executable, and captures under
`build/reflection-hit-temporal/`. The runtime and OpenGL spatial path are restored
exactly. The separate Phase 0 and 1 documentation commit contains only records.

## Native proof and correspondence

The test captures checked fixed-step hit coordinates, source depth, status and
coverage, opaque signed IDs and depth, encoded world-space surface normals,
roughness, and the raw reconstructed reflection radiance. Per-frame draw
metadata associates picking IDs with stable entity UUID, mesh and material
identity, and the submitted world transform. Ambiguous IDs and invalid or
nonrigid previous transforms reject. The input has the full native raster for
validation. Compact FP16 reflected radiance is sufficient for one replay
sample, measured separately from the depth and identity data.

The reflector's previous transform gives the previous position of the receiver
surface. The source's previous transform moves the reconstructed real hit in
world space. The hit-aware path mirrors that transformed point across the
previous receiver plane and projects it into the previous view. The receiver
control projects only the receiver's prior position. Both paths use the same
source visibility, material, receiver compatibility, and hit validation. They
require the previous opaque source within 3.5 cm of its predicted location,
and the stored SSR hit within 1.6 projected pixels and 9 cm of that same source
point. Reuse requires a supported prior SSR crossing and coverage of at least
0.01. The study is restricted to the actual floor plane and bounds. It supports
rigid scene geometry. General curved reflectors, deforming meshes, and content
that is missing from either frame's depth buffer are outside this proof.

The native Metal diagnostic takes an immutable RGBA16F upload of the validated
prior radiance and blend weight. It blends in the existing SSR resolve before
the existing single-scatter replacement, using the current DFG, probe term and
coverage. Each Metal packet retains its uploaded texture version. The spatial
control scores actual native output. The TAA run captures metadata at Hazel's
original Halton raster offsets, warms up 16 frames per clip, and replays the
correction before the unmodified native scene TAA pass. The fixed-step replay
matched all 120 Phase 0 tour frames byte for byte in each AA setting, and the
32 TAA-off floor sweep frames. All replay modes have matching matrices, TAA
phases, raster depths, and picking IDs.

## Independent controlled results

The 320×180 controls use the previous FP64 planar stripe and blocker geometry
in both projections. The moving run adds independently submitted source
translation, changing receiver height and blocker motion. The FP64 ray sample
mask checks source visibility and excludes the analytic blocker. The native
full-resolution mirrored view supplies the radiance and contour reference.
The guarded phase removes all stripes for three frames, returns the stripes,
then applies a cut and a new scene epoch. The reused color comes from the
immediately prior raw sample, so the reflection proof contains no recursive
accumulation.

| Fixture | Hit-aware reuse | Receiver-only reuse | Fixed radiance RMSE | Receiver-only RMSE | Hit-aware RMSE |
| --- | ---: | ---: | ---: | ---: | ---: |
| Static perspective | 61.2% | 64.5% | 0.001922922 | 0.001922796 | 0.001922828 |
| Static orthographic | 66.4% | 58.3% | 0.002488611 | 0.002488580 | 0.002488554 |
| Moving perspective | 44.1% | 49.4% | 0.001804312 | 0.001804210 | 0.001804218 |
| Moving orthographic | 62.7% | 40.8% | 0.002245612 | 0.002245580 | 0.002245553 |

Reuse percentages divide accepted samples by current supported hits with
coverage of at least 0.01, including reset frames. Higher reuse on moving
orthographic stripes reduced radiance RMSE by only 0.0012% versus receiver-only.
Stripe-edge contrast changed by under 0.01 percentage point. No history changed
an output on a confirmed miss, on the removal frames, after the cut, or at the
scene epoch reset. All changed fixture pixels were inside the uploaded mask.
Maximum added luma on the analytic blocker/vacated guard was 0.00083 display
code in the static perspective run and zero in both moving projections.

## Pavilion motion

All three tour clips use the archived 40 frames at 30 Hz and fixed gain 0.5.
The separate floor clip uses the original 32-frame ±2.2 mm sweep. Each native
comparison shows fixed-step SSR, receiver-only history, hit-aware history,
and the Phase 0 mirrored reference. In the TAA-on sweep, the stored mirror
image comes from the spatial sweep. It is a supplementary view, and the
matched held-pose comparison is the primary sweep metric. The motion figures
below are contour frame-delta RMS residual in display luma codes against the
archived supersampled held-pose reference.

| Clip | TAA off fixed / receiver / hit | TAA on fixed / receiver / hit | Hit-aware reuse off / on |
| --- | ---: | ---: | ---: |
| Arrival | 44.9667 / 44.9643 / 44.9646 | 32.7130 / 32.7137 / 32.7135 | 89.1% / 91.1% |
| Exhibit | 32.6477 / 32.6478 / 32.6467 | 28.6748 / 28.6746 / 28.6744 | 92.7% / 94.9% |
| Exit | 17.9106 / 17.9094 / 17.9087 | 13.1992 / 13.1996 / 13.1998 | 90.3% / 92.4% |
| Floor sweep | 4.1291 / 4.1293 / 4.1296 | 15.0967 / 15.0987 / 15.0989 | 85.2% / 85.6% |

The native mirrored-view exit contour residual changes from 16.6488 to
16.6471 with TAA off, and 14.6912 to 14.6889 with TAA on. Neither reference
shows a meaningful improvement. All aggregate contour changes are under
0.02%, short of the 15% motion gate. The effect is also uneven. On exit,
3,411 spatial and 2,412 TAA pixels over 40 frames change by more than one luma
code, with isolated peaks of 20.27 and 26.94 codes respectively. These peaks
are differences from fixed SSR and do not establish a visible ghost trail.
Current coverage is unchanged by construction, so transient unsupported
crossings continue to show probe fallback. The proof changes only reflected
radiance. Direct GGX and photographic effects are separate.

## Incremental cost and footprint

Native Metal on Apple M4, Release, fixed Exhibit pose at 1920×1080. Four
warmup groups and 15 paired completed GPU intervals include the existing
renderer and offscreen readback. The original SSR package gives 33.315 / 33.392
ms median / p95. Native replay gives 33.413 / 33.555 ms. Within the replay
package, the paired upload lookup and blend adds 0.086 / 0.187 ms. The
original shader with the same texture bound as a no-effect control shows
0.024 / 0.165 ms paired variation. Data validation runs on the CPU outside
the timing, which excludes a native candidate's metadata production,
validation, and history write. These are lower-bound replay costs. The
integrated GPU gate was left unqualified after the visual failure.

The uploaded RGBA16F map uses 16,588,800 bytes logical and occupies 16,842,752
actual bytes (16.06 MiB) on the M4. Three independent snapshots would occupy
48.19 MiB before geometry validation metadata. The measured benchmark has one
immutable replay map and serializes completion. The frame packets retain it
through their existing ownership. Timing runs each completed 38 submissions,
with zero errors and zero pending bytes. No persistent GPU history or
three-queued-history qualification was added. Half-rate history was left
untested after the visual failure.

## Restored runtime checks

The native SSR Gallery passes in Debug and Release on Apple OpenGL 4.1 and
Metal 4 after the restore. These checks cover the fixed-step wall oracle,
deterministic AA-off color, depth and picking, probe composition, and Metal
scene TAA and retirement. The diagnostic Release build and the shader
packager passed with the existing warnings. The working runtime and shader
artifacts match the pre-study bytes. The full retained-history qualification
was not entered because the image-quality gates failed.

## Reproduce

The clean input and complete experiment are under
`build/reflection-hit-temporal/checkpoint/`. The runtime patch uses the Phase 0
diagnostic input from `refs/hazel-checkpoints/reflection-phase1-input`. Compile
`MetalRenderer2DQuadSmoke` and `MetalShaderTools` in Release and package the
experimental `ScreenReflections.glsl` in a separate resource root. Use
`scripts/macos/reflection_phase0.py` in `hit-static`, `hit-moving`, `hit-flat`
and `hit-jitter` modes. Generate the maps with
`scripts/macos/reflection_hit_replay.py CAPTURE MAPS`, passing `--width 320
--height 180` for the fixture. Replay with `hit-static-replay`,
`hit-moving-replay`, `hit-replay` or `hit-replay-taa` and `--replay MAPS`.
`scripts/macos/reflection_hit_metrics.py build/reflection-hit-temporal MODE`
rebuilds metrics and motion comparisons. The raw `.trace.zst` files decode
losslessly with `zstd`. The fixture, motion, timing and map-acceptance JSON
files are under `build/reflection-hit-temporal/`. The existing frozen reference
assets were not regenerated.
