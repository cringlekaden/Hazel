# Pavilion Stage 1D geometry-aware reconstruction

**Decision — retain ordinary Metal TAA with the qualified full-rate XeGTAO work from `18f391e`.** Keep the visibility experiment private and Stage 1 **INCOMPLETE**. The experiment recovered measurable geometric information through a separate depth-and-owner raster. It recovered approximately 18% of the dense reference's bright-region improvement in Arrival and 13% in Exhibit. Helmet's bright metric was essentially flat while whole-region motion and moving contours worsened slightly.

## Where the information is lost

`SceneRenderer` submits a full-resolution Halton-jittered opaque view to Forward+, with alpha-tested AO depth, shadow maps, direct lighting, and probe/SSR composition. A separate unjittered `MotionPBR` pass produces exact center depth, signed picking ID, and rigid motion. `temporalResolve` tracks one history owner per output texel. It reconstructs jittered color across silhouettes before choosing and validating the history owner. Surface depth and ID can describe the sample that survived rasterization. A foreground sliver between sample locations leaves no such record. A surface that covers every sample can still carry a specular spike that most samples miss.

The fixed-exposure audit uses 50 frames spaced four frames apart across the five established study windows. It compares the actual current jittered owner/depth and exact center owner/depth with a native 4×4 stable geometry lattice. Frozen 4×4 PFMs supply shading. The pre-existing 2×2 capture supplies stable quarter-site geometry and adjacent poses for cross-frame reprojection. All cameras, sample times, and frozen image files were kept intact. The 4×4 lattice estimates occupancy and does not prove a continuous footprint is empty. A signed ID of -1 with depth less than one is still geometry. Distinct depth layers of one ID can yield mixed coverage.

| Clip | Audited pixels | No fine geometry hit | Mixed fine pixels | Mixed pixels missing front at center / jitter | Quarter sites detect jitter misses | Mean coverage error, binary jitter → quarters |
|---|---:|---:|---:|---:|---:|---:|
| Arrival | 1,282,560 | 40,814 | 57,903 | 27,778 / 28,096 | 66.0% | 0.376 → 0.126 |
| Exhibit | 1,328,640 | 191,404 | 49,112 | 24,279 / 24,122 | 66.7% | 0.333 → 0.106 |
| Helmet | 1,962,240 | 0 | 66,148 | 29,800 / 30,981 | 69.1% | 0.342 → 0.098 |
| Archive | 3,628,740 | 0 | 63,043 | 20,044 / 26,148 | 80.6% | 0.328 → 0.152 |
| Exit | 1,360,800 | 608,039 | 51,886 | 23,636 / 24,610 | 69.2% | 0.347 → 0.128 |

Where the fine grid also observes the current owner, the raw exposed linear luma error separates algebraically into the difference from that owner's mean and the difference between that mean and the all-owner pixel mean. The squared error includes their cross term. On the established bright source threshold of exposed luma greater than two at any fine site, the terms for coverage, within-owner shading, and interaction were respectively 27.8%, 73.1%, and −0.9% in Arrival, 5.3%, 95.7%, and −1.1% in Exhibit, and 19.7%, 83.5%, and −3.2% in Helmet. These figures use current shaded samples. They do not add up to the error after TAA. Mixed pixels carry 14%, 18%, 21%, 45%, and 20% of squared ordinary post-TAA display-luma error in Arrival through Exit. A replay that supplies the exact fine-grid mean radiance of each observed layer, then applies four-site weights, cuts mixed-pixel squared error by 31–49%. The replay measures the opportunity when valid radiance is already known.

Cross-frame testing reprojects the current jittered sample with the previous stable camera into four neighboring sites on the adjacent prior 2×2 capture. The matching owner and depth test identifies a possible prior contributor. Four nearer depths are evidence of previous occlusion in the static-world approximation. The TAA rejection flag is recorded independently. The approximation cannot prove that the corresponding prior TAA texel stored that surface, or that a moving object or its lighting stayed valid. There were 4,817–12,979 rejected flat single-surface sites per clip with a plausible previous match. Helmet had 768 rejected current sites where all prior geometry sites were nearer, and Exit had 2,190. Earlier motion or history owner information is still insufficient to count definitively incorrect rejections across the tour. The raw counts retain these distinctions.

The previous 64–256-sample isolated direct-light captures remain important. Arrival's known 0.089-pixel glint has center luma 447.94 and integrated luma 44.88 at 256 samples. The Flight Helmet's `MetalParts_low` point had luma 12.47 at center and 2.19 at both 64 and 256 samples, with a single visible mesh. The visibility pass cannot resolve either within-surface radiance spike. The source-accurate Helmet material remains unchanged. [Stage 1B sampling investigation](pavilion-stage1b.md#helmet-and-finer-references)

## Integrated candidate and its limits

```mermaid
flowchart LR
    A[Scene meshes and current pose] --> B[Single jittered Forward+ with shadows and XeGTAO]
    B --> C[SSR and probe composition]
    A --> D[Stable center depth, ID and motion]
    A --> E[Stable quarter-site depth and ID only]
    C --> F[Ordinary TAA]
    D --> F
    F <-->|One owner per texel| G[(Opaque history)]
    E --> H[Current visibility-weighted HDR composition]
    C --> H
    F --> H
    H --> I[World 2D, camera optics, tonemap and display]
    D --> I
```

The private Metal profile renders the same opaque alpha test and geometry to a double-extent signed ID and depth target with no radiance or motion color attachment. The four sites are at ¼ and ¾ along each axis. Ordinary center depth, picking, and motion still own the frame. A compute pass before camera processing uses the measured fraction when there are exactly two visible layers and at least two compatible shaded observations of each in a 3×3 window. The current scene-linear RGB range can veto reuse even with matching ID and depth. When the input cannot support the reconstruction, the original TAA color remains. The composition does not enter the single-owner TAA history. No narrow radiance spike is fabricated or retained after visibility has disappeared. The path adds one private queue-ordered depth/ID generation and no history generations. The OpenGL path keeps its supported single-sample rendering behavior. The private double-extent raster was exercised through 1080p and inherits the native framebuffer dimension cap.

This isolates the cost and value of independently measured occupancy. A wider pipeline carrying multiple surface histories is only justified with a source for valid radiance, proof of each history's visibility, and an independently measured disocclusion result. A fully missed ring can have measurable coverage and zero current radiance observations within the search window. The single-color TAA history cannot supply its previous radiance there. Quarter sites also miss or quantize some fine silhouettes. Increasing the neighbor radius would create spatial blur or foreign radiance without fixing either limit. Epic's thinning detector addresses temporal flicker and rejection with measured evidence over time. It does not yield precise opaque layer coverage for Hazel. Decoupled visibility and shading is the applicable architectural idea. The experiment uses ordinary raster sites on M4 and requires neither programmable sample positions nor conservative rasterization. [Unreal TSR thin geometry](https://dev.epicgames.com/documentation/en-us/unreal-engine/thin-geometry-detection-with-temporal-super-resolution) [Decoupled sampling](https://research.nvidia.com/publication/decoupled-sampling-graphics-pipelines) [Apple programmable sample positions](https://developer.apple.com/documentation/metal/positioning-samples-programmatically)

## Quality decision

These are final-image 960×540 fixed-exposure captures from all 200 matched frames. Bright-region RMS compares temporal changes in display-luma error against the frozen 16-site HDR integration. The bright mask includes three pixels of spatial support and both consecutive frames. Archive has very little bright source support. Its whole-region measure is more representative.

| Clip | TAA disabled | Ordinary bright RMS | Candidate bright RMS | Bright change | Whole-region temporal change | Moving-contour error change |
|---|---:|---:|---:|---:|---:|---:|
| Arrival | 62.14 | 47.14 | 44.47 | −5.7% | −5.1% | −4.6% |
| Exhibit | 49.07 | 34.03 | 32.74 | −3.8% | −1.7% | −0.9% |
| Helmet | 23.54 | 13.21 | 13.18 | −0.2% | +1.9% | +1.8% |
| Archive | 25.10 | 21.64 | 21.60 | −0.2% | −4.9% | −2.1% |
| Exit | 48.20 | 32.43 | 31.87 | −1.7% | −1.8% | −2.8% |

The prior four-shaded-site oracle cut Arrival and Exhibit bright error by 31% and 29%. Helmet bright error rose about 2.4% in the original full-effects comparison and 2.29% with SSR disabled. The geometry candidate costs much less and avoids repeating that specific bright-region regression. Its gain remains far below the oracle's, and the Helmet contour regression persists. The final result gives no basis for making this path a runtime tier or modifying the frozen oracle.

Retain three distinct roles. Reference remains the frozen offline spatial path. The current Ultra/Cinematic and High profiles retain their existing authored quality and ordinary temporal resolve where supported. No stage can claim sustained 30 FPS from the 33.42 ms ordinary median. For the tuned rendering follow-up, isolate the orbital-ring footprint and emitter-scale cases first. A physically sized annular section or a conservative mesh LOD that preserves the visible cross-section is a credible option for the rings if it preserves their intended silhouette. Finite-emitter evaluation for the spotlight is a separate lighting-model decision and needs calibrated flux, shadow and reflection evaluation, and the unchanged high-sample Helmet comparison. Material roughness edits that erase the source material's detail do not have supporting evidence.

## Native and independent checks

The native analytic-edge fixture uses a separately computed projected-cube footprint, 512 perspective and orthographic frames, and fixed materials. After warmup the median coverage RMSE is 0.16229 with unfiltered center sampling, 0.09982 with ordinary TAA and 0.09274 with measured-coverage composition. The median frame-to-frame residual is 0.05860 with ordinary TAA and 0.07804 with the prototype, a 33.2% increase. A four-site mask changes in quarter steps as geometry crosses the sites. The path also switches between local composition and ordinary history when a shading observation falls outside its acceptance bound. Both mechanisms can change output across a smoothly moving footprint.

All 200 candidate frames retain byte-identical signed picking and center depth. Debug and Release ran Apple Metal API and shader validation with rebuilt native libraries in a relocated resource directory containing no GLSL or MSL sources. The independent moving/disoccluding test reported zero mean interior trail at its sampled precision. HDR response, texture detail, all four authored AO quality settings, cut and scene invalidation, view isolation, odd/one-pixel resizing, and cancellation passed. The candidate itself ran with three gated frames, a fourth rejected pending submission, resize and early view destruction. All three images matched their serialized edge outputs, and retirement ended with zero outstanding attachment generations. This checks synchronized ownership independently from visual quality. The native Release EditorLayer also presented the Pavilion after resizing its window from 1280×720 to 1120×760 on Metal and Apple OpenGL 4.1. Metal retired all resources. A freshly signed local Nutella export started with ordinary runtime settings from an unrelated working directory, rendered at least 60 frames, and closed normally on Metal and Apple OpenGL 4.1 under source/SDK isolation. Metal recorded 62 positive presentations and zero outstanding attachment generations. The product checks exercise ordinary defaults. The private profile is exercised by the test harness.

Named full-frame counts confirm that the problem is real on the orbital rings. In Exhibit, 31,655 ring pixel-frames had fractional coverage and 15,810 missed the current shaded sample. The quarter grid found 10,772 of those misses (68%). In the Helmet shot, the same audit found 18,832 mixed pixel-frames on `MetalParts_low` and missed the part in 9,578 current samples. The quarter grid found 6,505 of those misses (68%). These are geometry occupancy results; the separately isolated narrow glint on that part was fully covered. On the bright-source masks, the prototype restored approximately 19% of the ordinary integrated-luma deficit in Arrival and 5% in Exhibit. Helmet's integrated bright luma changed by 0.2%, leaving roughly 7% below the 16-site reference.

## GPU cost and presentation

Native Release M4 at physical 1920×1080. These medians use matched authored poses and camera settings, six warmups and 18 GPU measurements per window. Metal uses offscreen command-buffer GPU feedback including readback work. The two added intervals use GPU timestamps. OpenGL reports a `GL_TIME_ELAPSED` scene draw interval that ends before readback on Apple's native OpenGL 4.1 driver. Its supported fallback runs with the existing backend-specific feature availability. None of these numbers is a presentation interval.

| Clip | Ordinary Metal GPU | Prototype Metal GPU | Added owner raster | Added composite | OpenGL timer query |
|---|---:|---:|---:|---:|---:|
| Arrival | 38.74 ms | 40.15 ms | 0.26 ms | 0.86 ms | 47.51 ms |
| Exhibit | 37.71 ms | 39.36 ms | 0.28 ms | 0.81 ms | 58.85 ms |
| Helmet | 44.41 ms | 45.51 ms | 0.34 ms | 0.69 ms | 45.38 ms |
| Archive | 37.00 ms | 38.17 ms | 0.16 ms | 0.79 ms | 44.69 ms |
| Exit | 31.72 ms | 33.24 ms | 0.29 ms | 0.81 ms | 47.01 ms |

The 2×2 owner/depth generation is 67,895,296 native bytes (64.75 MiB) at 1080p. Matched offscreen attachment peaks are 523.40 and 588.15 MiB. Sampled native residency peaks are 896.95 and 961.83 MiB. They include device allocations beyond the attachments and exclude unrelated system GPU use. The render passes use 6–26 extra draws across the sampled poses. The output extent, Forward+ sample rate, history storage, and existing effects are the same in both Metal cases.

The preserved Stage 1C 80-second run used VSync on a monitor reporting 180 Hz. Positive drawable timestamps are spaced on a roughly 5.57 ms grid. The 33.42 ms median represents six refresh periods and the 44.57 ms p95/p99 eight. The intervening seven-refresh bucket (38.99 ms) accounts for 888 of 2,184 intervals. An additional 142 intervals landed in the eight-refresh bucket. This accounts for the 1,030 misses above 33.8 ms and rules out a sustained 30 FPS claim. The trace shows near-continuous GPU execution with up to three outstanding Metal submissions. It provides no new evidence for changing CPU concurrency or queue depth. The host did not provide a 60 Hz or variable-refresh test or direct on-glass timing. [Stage 1C full tour](pavilion-stage1c.md) [Apple Metal HUD metric definitions](https://developer.apple.com/documentation/xcode/understanding-metal-performance-hud-metrics)

The first live attempt produced 103 positive timestamps before the console locked. After the session reopened, both native 1080p 80-second runs completed with zero hidden or unavailable drawables. The table uses positive timestamps after warmup. CPU-to-present latency starts at the instrumented application-frame layer. This scope excludes input polling and display scanout.

| Live 1080p metric | Ordinary TAA | Geometry prototype |
|---|---:|---:|
| Joined presentations after warmup | 2,185 | 2,113 |
| Presentation interval median / p95 / p99 | 33.42 / 44.57 / 44.57 ms | 38.99 / 44.57 / 44.57 ms |
| Intervals above 33.8 ms | 1,029 of 2,184 (47.1%) | 1,297 of 2,112 (61.4%) |
| GPU execution median / p95 / p99 | 36.00 / 43.23 / 43.78 ms | 37.18 / 44.34 / 44.71 ms |
| CPU-layer start to present median / p99 | 109.42 / 137.33 ms | 114.31 / 137.09 ms |
| GPU end to present median / p99 | 8.44 / 11.48 ms | 8.43 / 11.36 ms |
| Peak attachments | 667.56 MiB | 732.31 MiB |

The prototype moves the modal interval from six display refreshes to seven. Both runs keep GPU execution above 99.99% across the measured span and three outstanding submissions at peak. Both retire all resources with zero errors. In the prototype, the owner raster and HDR composite take 0.14 and 0.83 ms at the live medians. The full GPU median increases by 1.18 ms. The shift in cadence is larger than that increase because the window presents on refresh boundaries. The run verifies the existing 180 Hz VSync behavior. A 60 Hz or variable-refresh pacing policy and direct on-glass timing remain unqualified. Apple OpenGL driver allocation residency is unmeasured. [Apple drawable presentation timestamps](https://developer.apple.com/documentation/metal/mtldrawable/presentedtime)

## Evidence and handoff

The machine-readable record contains [visibility and history audit](evidence/PavilionRecoveryStage1D_v1/visibility.json), [named-object and HDR measurements](evidence/PavilionRecoveryStage1D_v1/objects.json), [fixed-exposure motion comparison](evidence/PavilionRecoveryStage1D_v1/motion.json), [native costs and fixture results](evidence/PavilionRecoveryStage1D_v1/native.json), [matched presentation timing](evidence/PavilionRecoveryStage1D_v1/presentation-full.json), [initial partial timing](evidence/PavilionRecoveryStage1D_v1/presentation-partial.json), and [product verification](evidence/PavilionRecoveryStage1D_v1/verification.json).

The full matched 80-second before/after moving-camera comparison is at `build/rendering-production-recovery/pavilion-stage1d-tour.mp4` in the working checkout. The two 640×360 views have all authored camera effects at identical 20 Hz capture times. Both captures retained history through the tour seam. The 1609-frame capture includes the seam and eight succeeding frames. This is offline footage for visual inspection.

The local reproduction bundle is `build/rendering-production-recovery/stage1d`. It has the exact experimental diff on top of the pre-Stage 1D worktree, versioned shader packages, scripts, and sample manifests. Original dense-reference binaries, reference samples, and historical negative results remain separate. To reproduce the controlled suite after applying the retained patch, use `examples/RenderingShowcase/tools/study.py temporal --config Release --width 960 --float-readback --capture-owners` with the same `--resources` and a separate `--output` directory for each arm. Add `--profile geometry-coverage` for the prototype or `--reconstruction center` for TAA disabled. For current raster and rejection diagnostics use `--temporal-view current-owners` and `--temporal-view rejection` on the ordinary arm. Use `--width 3840 --reconstruction center --capture-owners --owners-only --audit-stride 4` for the fine visibility reference. The independent color reference stays archived separately. The native benchmark uses `benchmark --width 1920 --benchmark-track` and the same profile switch. The comparison uses `loop --width 640` for each arm.

Run the ordinary Pavilion build locally with the authored Metal settings.

```sh
python3 scripts/hazel.py run Nutella --config Release --metal --project examples/RenderingShowcase/RenderingShowcase.hproj
```

Owner inspection should focus on the ring and thin outlines through Arrival and Exhibit, the glint and local contours in Helmet, and whether the ordinary 180 Hz cadence is acceptable on the whole tour. Stage 1 still needs a stronger moving-image solution and refresh-aware pacing qualification before resuming the later production work.
