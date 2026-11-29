# Pavilion temporal quality investigation

**INCOMPLETE.** The baseline is `9843626908e2faf0849df737f7bd8ec17db574a7`
on `feature/3d-foundations`. Native captures ran on Apple M4 with macOS 27.3.
The floor sweep exposed a correctable TAA instability, but the tested
corrections missed the moving-tour gate. The production renderer, authored
tour, and optical effects remain at Pavilion 2.0. Owner visual acceptance
is pending.

## Workload and acceptance

The native study samples the existing 80-second camera track at 30 Hz. Each
clip starts at 8.5, 15.5, 25.5, 48.5, or 62.5 seconds and stores 40 frames
after 16 warmup frames. Camera positions, lighting, and 960×540 extent match
across the tests. Fixed mode uses a scene-linear gain of 0.5 and disables
bloom, lens effects, DOF, shutter, and grading. The separate 960×540 reflection
sweep retains its Pavilion 2.0 camera and ±2.2 mm lateral motion.

The reference holds each pose and averages display-linear images from 16
unresolved Halton samples on the same pixel grid. The floor reference uses
32 samples. This retains the same SSR traversal budget and footprint. A 2×
spatial reference with TAA disabled independently checks the direction of the
findings. Both references still use Hazel SSR and can contain its visibility
approximations. The independent FP64 wall fixture supplies the geometric oracle.

The gate was set before running correction variants. Require at least 20%
less frame-to-frame change of the error against a supersampled reference in
the floor sweep and at least one affected moving tour segment. Require mean
luma within 2%, contour contrast within 5%, preserved detail, and passing
disocclusion, numerical, and history reset gates. The experimental no-pass,
no-history budget was less than 0.25 ms added resolve p95 at 1080p, less than
1 ms at 4K, and zero additional persistent memory.

## Findings by rendering path

- **Direct specular.** FP32 lobe captures isolate directional and punctual
  illumination with diffuse, emissive output, and sky removed. The largest
  local-light glints land on the orbital rings at arrival and exhibit, the
  helmet and ring at the close-up, and the polished archive slats. The local
  peak reached 405 and 412 scene-linear luma in the arrival and exhibit clips.
  The directional peak was below 1 in both and reached 62 at exit. These are
  point-sampled peaks. Frame delta includes real motion of the glint. In a
  neighborhood selected by the bright local-light diagnostic, bounded
  smooth-normal footprint filtering reduced exhibit residual delta from
  28.01 to 26.70 display codes. The floor was unchanged and helmet image RMSE
  increased. No material-energy change was adopted.
- **Global and local specular IBL.** The isolated terms reached peaks of
  0.61 global and 3.80 local in the exhibit clip, with frame-delta RMS of
  0.019 and 0.043 scene-linear luma. These include motion through the probe
  blend. The baseline floor measurements with probes disabled, global IBL
  disabled, normal maps disabled, or ORM point mip selection remain in the
  [Pavilion 2.0 record](PAVILION-2.md). The floor evidence does not support
  changing the prefilter or reflection-horizon model.
- **SSR visibility and fallback.** At planar floor anchors, effective
  confidence crossed 0.01 on 2.44%, 3.99%, and 5.19% of active pairs at
  arrival, exhibit, and exit. The corresponding purely spatial renders
  measured 2.63%, 3.93%, and 5.37%. Among the 153 jittered transitions,
  the trace failed to find a first crossing 51 times and rejected crossing
  thickness 45 times. Another 51 crossed the threshold after a valid trace.
  Backface and trace-edge rejection account for the remaining six.
  Exit confidence change reached 0.34 at p95. At the same active anchors,
  roughness changes were below 0.0019 and encoded shading-normal changes were
  below 0.0005 at p95. Validity and confidence directly modulate the
  difference between the reflected hit radiance and the IBL fallback.
  At exhibit, the peak DFG-weighted hit luma was 39.5 while the peak fallback
  luma was 3.8 across that clip. These peaks need not occur at the same pixel.
- **SSR parallax.** The floor-plane estimate compares previous projections
  of a stationary receiver and the virtual reflected position reconstructed
  from the trace hit. Their motion disagreed by 1.30 pixels at exhibit p95
  and 4.81 pixels at exit p95. This measures the limitation of using
  reflector motion to accumulate moving reflection detail. The estimate
  applies to near-planar floor samples and does not resolve moving hit
  objects or general curved mirrors.
- **TAA.** The 3×3 color statistics sit on the low-side anchor of the
  cubic reconstruction footprint. A change in jitter sign moves the
  statistics by a whole texel. Centering them or using smooth area overlap
  removes most floor-sweep frame variation and increases image error against
  the resolved reference. History phase reached 56 in every tested Metal
  clip. In exhibit, 1.48% of pixels rejected history and mean contribution
  was 0.713. The instability can occur with valid history and high feedback.
  Close-up and archive lack enough visible hall-floor anchors to estimate
  floor parallax there.
- **Presentation.** The shimmer is present at fixed exposure with the
  photographic passes bypassed. In the archive, fixed presentation measured
  25.69 codes of frame-delta RMS. Restoring automatic exposure alone gave
  51.36. Restoring bloom or lens effects alone gave 25.63 and 25.16.
  The automatic control also brightened the image, so the delta does not
  isolate adaptation from the higher display gain. These are motion deltas
  with physical shading and contour movement included.

The effective-roughness experiment uses the screen-space variance of the
smooth interpolated normal over a one-pixel box. It adds a bounded term to
GGX `alpha²` and propagates the resulting roughness through direct BRDF
accounting, IBL, and the SSR receiver. Filament uses geometric normal
filtering ahead of BRDF evaluation and provides an offline normal-map
roughness prefilter. The tested footprint produced too little benefit for
Pavilion. [Filament shader](https://github.com/google/filament/blob/main/shaders/src/surface_shading_lit.fs) ·
[Tokuyoshi and Kaplanyan](https://www.jp.square-enix.com/tech/library/pdf/ImprovedGeometricSpecularAA.pdf)

AMD's reflections denoiser considers surface and parallax-adjusted
reprojection, evaluates normal, depth and roughness agreement, and
rejects history that cannot be validated. That addresses the observed
motion mismatch more directly than making scene TAA more permissive.
Hazel's current spatial resolve does not retain the hit correspondence
or previous hit visibility required to evaluate that approach. The study
allocated no extra production reflection history.
[AMD reprojection implementation](https://github.com/GPUOpen-Effects/FidelityFX-Denoiser/blob/master/ffx-reflection-dnsr/ffx_denoiser_reflections_reproject.h)

## Candidate measurements

Residual delta is the RMS frame delta after subtracting the same-grid
reference at each pose. Units are display luma codes. The raw floor
delta drops from 4.10 to 0.88 with area-weighted clipping, while static
image RMSE against the held-pose reference rises from 6.48 to 7.72.

| Candidate | Floor residual | Arrival residual | Exhibit residual | Helmet residual | Exit residual |
| --- | ---: | ---: | ---: | ---: | ---: |
| Baseline | 4.10 | 7.44 | 9.27 | 2.83 | 4.09 |
| Centered clipping | 1.53 | 7.35 | 10.80 | 2.85 | 3.89 |
| Area-weighted clipping | 0.90 | 7.31 | 11.23 | 2.83 | 3.98 |
| Centered below 0.125 px/frame | 1.54 | 7.44 | 9.27 | 2.83 | 4.09 |
| SSR filter crossfade | 4.10 | 7.44 | 9.27 | 2.83 | 4.09 |
| Guarded subpixel hit-plane intersection | 4.10 | 7.44 | 9.27 | 2.83 | 4.09 |
| SSR bilinear center at every roughness | 4.10 | 7.44 | 9.27 | 2.83 | 4.10 |
| Effective roughness from smooth-normal variance | 4.10 | 7.41 | 9.27 | 2.80 | 4.15 |

Relaxing the TAA chroma box and clipping along the segment toward the current
sample also missed the floor gate. The SSR variants improve continuity
within individual valid hits, with negligible change to the measured
moving sequences. They do not repair missing or mismatched reflected content.

## GPU cost and native checks

Release offscreen benchmarks record 54 completed frames per variant and
extent across three Pavilion shots, after six warmup frames per shot.
The table reports isolated resolve intervals for baseline and area-weighted
clipping. The effects and draw sequence were matched in each comparison.
The lens interval was captured separately. No new pass or history was
allocated. GPU completion includes the offscreen readback.

| Extent | Baseline TAA median / p95 ms | Weighted TAA median / p95 ms | Baseline lens p95 ms | Existing history bytes |
| --- | ---: | ---: | ---: | ---: |
| 1280×720 | 2.40 / 2.44 | 2.62 / 2.66 | 0.05 | 38,010,880 |
| 1920×1080 | 5.44 / 5.77 | 5.93 / 6.02 | 0.08 | 83,558,400 |
| 2560×1440 | 9.63 / 9.81 | 10.54 / 10.70 | 0.12 | 148,111,360 |
| 3840×2160 | 21.95 / 22.39 | 23.67 / 23.97 | 0.25 | 334,233,600 |

- **PASS, baseline native Metal 4 and Apple OpenGL 4.1 Debug/Release.**
  The matched clip study completed and the independent SSR gallery passed.
  OpenGL used spatial SSR and no TAA. The analytic wall fixture found
  5,762 of 5,762 Metal hits and 5,743 of 5,762 OpenGL hits, with zero
  guarded false hits on either backend. Metal retained zero red in 2,350
  floor samples after the reflected wall disappeared. The SSR sweep's
  worst same-surface RGB p99 difference was 0.000070 and the largest ID
  disagreement was two pixels.
- **PASS, baseline Metal Debug/Release.** The reverse-angle cut, same-camera
  teleport, scene identity change, and explicit view reset yielded phase 1
  and resumed at phase 2. The fixture also passed resize, cancelled work,
  exact signed ID/depth, and three-slot retirement. The baseline analytic
  TAA edge fixture passed Release. The full 80-second Metal loop reached
  phase 1,609 with zero history resets and retained history across its seam.
- **NOT RUN.** Candidate shipping qualification, fresh source-free exports,
  editor/player, frozen PBR/IBL suites, desktop presentation, Windows and
  Linux. Historical CSM stress-parity and `IBLQuality_v2` failures retain
  their prior status.

## Reproduce

The capture and metric tools use the ordinary scene submission. Pillow and
NumPy are required for the metrics.

```sh
python3 scripts/hazel.py build --config Release --tests \
  --target MetalRenderer2DQuadSmoke --target MigrationRenderer2DSmoke
python3 examples/RenderingShowcase/tools/study.py temporal --output build/pavilion-baseline
python3 examples/RenderingShowcase/tools/study.py temporal --samples-per-pose 16 \
  --output build/pavilion-held-pose-reference
python3 examples/RenderingShowcase/tools/temporal_metrics.py \
  --reference build/pavilion-held-pose-reference --output build/pavilion-metrics.json \
  build/pavilion-baseline
```

Run `study.py temporal --help` for unresolved radiance, motion, rejection,
history contribution, FP32 output, and matched photographic controls.
`build/pavilion-temporal/` contains the native logs, diagnostic shader
resource sets, metrics, and comparison videos. The resource sets are local
experiments separate from the canonical shader package.
