# Pavilion production polish

The production control is the ordinary Metal TAA path with full-rate XeGTAO
from `18f391e`, evaluated against the Pavilion at `b964c5a`. The original
scene descriptions, dense spatial captures and rejected experiments remain
the references for renderer research.

## Candidate and gates

The first candidate addresses two measured signals upstream of reconstruction.
The original orbital profiles are round tubes with a highly polished finish.
The exhibition candidate uses wider beveled annular sections with satin
metal faces and a separate opal light guide. The section has physical thickness
in the ring plane and along the viewing axis, including the end faces of the
partial arc. The centerlines and existing sculpture transforms stay fixed.
The original geometry and finishes remain in the diagnostic scene.

The Helmet's focal highlight is principally a direct spotlight response.
The candidate uses a visible broad practical that contributes to screen-space
and baked reflections. A relocated, lower-intensity spotlight supplies direct
and shadowed fill. This uses Hazel's existing point-source BRDF for direct
lighting. A finite direct-light BRDF would require independent flux, cosine,
visibility and BRDF integration references. The original Helmet materials
remain the source of truth, including the current visor fallback.

The authoring generator produces Ultra and High from the same art direction.
The diagnostic branch retains the original assets, photometry and settings.
The catalogued asset and probe paths keep the new geometry and its baked
radiance attributable to the same scene. The additions use the normal
mesh/import/probe pipeline and have no new screen-sized resources or history.
Measure GPU work and attachment residency against the previous art in five
matched windows and the full tour.

Compare fixed-exposure clips with unchanged camera poses first. Look for wider,
stable ring silhouettes, the same curvature and separation, fewer bright
one-frame impulses at the Helmet, preserved metallic character, and continuous
floor reflections. Preserve source-file hashes and original reference outputs.
Evaluate the full presented image and every camera effect at playback time,
including the end-to-start seam. Report owner review independently of native,
numerical and packaging checks.

The presentation experiment uses the existing three-slot scheduling and
drawable minimum-duration API. Compare unpaced VSync to seven, eight and nine
refresh intervals on the 180 Hz display. Require positive presentation
timestamps joined to submissions and GPU feedback. Compare p95/p99, refresh
bucket occupancy, throughput and CPU-to-present latency before selecting any
pacing policy.

## Diagnosis and decisions

The native comparison covers the exterior arrival, gallery and floor sweep,
Helmet, optics archive, return and seam. The control and candidate were
rendered through the production scene path at 1920×1080 and 20 camera samples
per second. The live pacing runs use the same physical extent and the
180 Hz desktop. The previous fixed-exposure scenes and independent HDR and
coverage samples remain the basis for attributing the subpixel errors.

| Impact | Observation | Decision |
| --- | --- | --- |
| 1 | Thin bright outlines and cove strips break up during arrival and the floor sweep. Stage 1D measured fractional foreground coverage and missed current samples. | Widen the opal guide and light diffusers and bevel the metal sections. Preserve the original profiles in the stress project. |
| 2 | Narrow reflected impulses pull attention from the Helmet and the gallery sign. A previous isolated Helmet glint integrated to 2.19 at 64 and 256 samples and reached 12.47 at the center sample. | Use satin machined bronze and steel where appropriate, honed marble and a visible broad key practical. Offset and lower the direct spot. Keep the Helmet's authored roughness and normal maps. |
| 3 | The close-up directs the viewer toward the Helmet while most of the shot focuses behind it. | Hold the sharp portrait, open to f/2–2.2, and tilt toward the sign during a shorter rack. The four-zone route and 80-second period are preserved. |
| 4 | The archive shows several vivid copies of strip lights and heavy veiling. | Use two weaker coated ghosts in the tour, fade sources at the gate, widen the practicals, shorten the anamorphic response and use a finer, glare-driven dust plate. |
| 5 | The floor sometimes shows abrupt reflection support changes. Close curved objects can be misprojected by room-scale box probes. | Rebake both production probes, keep the screen hit confidence and probe fallback, and soften the floor to the authored finish. Screen-space rays and box projections retain their geometric limits. |
| 6 | Specular spill on the ceiling and bright points on polished trim compete with signs and artifacts. | Use satin architectural trim and graphite panels. Separate a warm exhibition key from the archive's cooler practicals. Retain the sunset and four-zone brightness progression. |
| 7 | Fine silhouettes still alias at partial coverage and shutter trails remain visible through the return pan. | Retain ordinary Metal TAA with full-rate XeGTAO and the depth-aware shutter. Use a 135° shutter angle for the show. The frozen subpixel and moving disocclusion fixtures remain available. |
| 8 | The archive-to-courtyard transition benefits from adaptation. Pacing variance is apparent in the desktop timeline even with continuous camera history. | Keep the automatic-first exposure policy and measure drawable cadence independently of camera pose and exposure correctness. |

An independent projective calculation sampled 129 locations per ring and 510
common camera poses between 7 and 24 seconds. It projected each cross section
onto the image-plane normal of the centerline, excluding centers outside the
gate. The 5th-percentile width at 1080p grew from 10.98 to 14.61 px for the
outer rail, 7.34 to 11.47 px for the inner rail, and 3.66 to 6.67 px for the
guide. A stable full cross section can still contain a subpixel highlight or
boundary. The measurement describes the authored footprint.

The original scene and tour are available through
[RenderingShowcase-Stress.hproj](../../examples/RenderingShowcase/RenderingShowcase-Stress.hproj).
Its scene and camera keys match the Stage 1D inputs byte for byte.
The fixed-pose Diagnostic scene also matches its original bytes. The art
candidate has its own cooked mesh generation, materials and probe media.
The bake tests changed exposure, blur-independent view effects and probe
enablement while requiring exactly identical captured radiance.

## Camera image formation

The six-phase camera keeps one physical lens and one exposure policy. TAA
resolves scene-linear opaque color. The renderer meters the scene before
shutter and defocus. The world optics reconstruct those effects before
extracting highlights. The multiscale bloom is added with the lens flare.
Dirt modulates that glare. Lens geometry and vignetting are applied before
gain, white balance, Neutral, grading and one sRGB output transform. The
Pavilion's display surface is SDR and its light and glare calculations are HDR.

The flare still reads a downsampled visible highlight field. The lower-cost
approach uses per-reflection magnification, coating tint, lateral dispersion
and chief-ray falloff. A lens prescription with traced optical surfaces could
predict aperture-shaped ghosts and offscreen sources. It would require lens
prescriptions, source extraction and a new visibility and rendering path.
The current model fits the existing 1/8-resolution pass and introduces no
textures or history. Its additional uniform carries the gate tangents,
aperture response and pupil rotation. A source fades over 1.5 highlight
texels at the edge. Three reflected channels sample positions within 1.3%
of the achromatic magnification. The six stylized diffraction rays vary
smoothly from f/2 to f/11. The fixed ray count is a stylistic approximation.

Nikon's backlit photograph and lens history show how an off-frame source can
create a low-frequency veil and how coatings control ghosts. Hullin et al.
demonstrate how different reflected paths and coatings create differently
colored ghosts. Filament gives a practical screen-space reference. Hazel
keeps its measured source-driven dirt and normalized bloom pyramid. The
production grade uses slightly tighter glare and a sparse, procedurally
authored dust mask. The independent source/occluder test requires exactly
zero added glare in darkness and under full occlusion.
[Nikon photographic example](https://imaging.nikon.com/imaging/information/story/0076/index.html)
[Physically based lens flare](https://publications.graphics.tudelft.nl/papers/508)
[Filament flare material](https://raw.githubusercontent.com/google/filament/main/filament/src/materials/flare/flare.mat)
[Epic bloom and dirt guidance](https://dev.epicgames.com/documentation/en-us/unreal-engine/bloom-in-unreal-engine)

Hazelnut keeps exposure inheritance, Automatic and Manual physical modes,
the existing camera presets, and separate DOF and shutter quality. The
pending combined Optical quality selector was removed. Camera archives
retain the same schema.

## 180 Hz drawable study

Stage 1D's ordinary Metal executable ran the original Ultra scene over
four full tours. The analysis joins positive Metal drawable timestamps
to GPU feedback and application frame starts and discards the first 30
joined frames. Latency begins at the application layer. The measured display
refresh interval was about 5.57 ms. The request uses the reported nominal
180 Hz value and never adds a CPU sleep or changes the three-slot limit.

| Policy | Joined frames | Modal bucket | Interval median / p95 / p99 | GPU median / p99 | CPU-to-present median / p99 |
| --- | ---: | --- | ---: | ---: | ---: |
| VSync, no minimum | 2186 | 6 refreshes, 44.5% | 33.42 / 44.57 / 44.57 ms | 36.02 / 43.76 ms | 109.03 / 137.29 ms |
| 7 refreshes, about 25.7 FPS | 1990 | 7 refreshes, 90.5% | 39.00 / 44.57 / 44.57 ms | 36.09 / 43.73 ms | 120.09 / 136.76 ms |
| 8 refreshes, 22.5 FPS | 1754 | 8 refreshes, 88.8% | 44.57 / 50.14 / 50.14 ms | 36.16 / 44.10 ms | 136.26 / 142.01 ms |
| 9 refreshes, 20 FPS | 1555 | 9 refreshes, 89.8% | 50.14 / 55.71 / 55.71 ms | 36.19 / 43.79 ms | 152.91 / 158.60 ms |

The seven-refresh request makes the dominant interval substantially more
consistent. It adds 11.06 ms median CPU-to-present latency and reduces
measured GPU busy time from approximately 100% to 92%. Eight and nine
refreshes further increase latency and the worst regular intervals. The
existing policy remains the product default. Timestamps measure compositor
presentation and cannot determine on-glass latency or perceived smoothness.

## Matched offscreen cost

Release on the M4 at 1920×1080 with six warmups and 18 samples per
window. Both arms use the original tour poses. GPU feedback includes
readback. The sample set isolates geometry, lighting, bloom and flare
changes from the revised portrait path.

| Window | Control GPU median / p95 | Polished GPU median / p95 | Control / polished flare median |
| --- | ---: | ---: | ---: |
| Arrival | 38.58 / 38.82 ms | 38.92 / 39.22 ms | 0.083 / 0.079 ms |
| Exhibit | 37.87 / 38.40 ms | 37.99 / 38.25 ms | 0.084 / 0.081 ms |
| Helmet | 43.99 / 44.39 ms | 44.55 / 45.29 ms | 0.084 / 0.033 ms |
| Archive | 36.71 / 37.14 ms | 36.67 / 37.26 ms | 0.084 / 0.081 ms |
| Exit | 32.69 / 35.32 ms | 31.49 / 32.79 ms | 0.083 / 0.078 ms |

Both arms peaked at 523.40 MiB of attachments and retired all 120 frames
with zero errors and zero live attachment generations. The polished arm
added about 1.16 MiB of peak tracked frame bytes. The flare and dirt texture
reuse the same sizes throughout the final dust strength adjustment.

## Qualification and artifacts

| Gate | Result |
| --- | --- |
| Metal Debug and Release, Apple OpenGL 4.1 | PASS targeted camera foundation and HDR bloom, defocus, shutter, flare and grading fixtures on both backends. The Metal lens test held three packets while changing the dirt resource and resizing. |
| Independent PBR and IBL | PASS 135 production parity captures in each configuration with zero picking disagreements. The independent FP64 continuous GGX comparison measured maximum errors below 0.0001 on both backends. The IBL runs used the immutable fixture from `86c581c`. |
| Production mesh and probe input | PASS the six cooked meshes have valid winding and unit vertex normals. Both probe bakes preserve exact pixels across view-effect changes. Transferred original Helmet materials and stress inputs match their previous bytes. |
| Full 1080p tour | PASS 1,609 native Metal frames per arm at 20 Hz. Both runs keep temporal history at the seam with zero resets. |
| High and Diagnostic presets | PASS the High camera comparisons and nine Diagnostic views rendered on both APIs. |
| Packed runtime assets | PASS validated export, bundle signature and manifest, and source/SDK-isolated camera rendering from a relocated package on Metal and OpenGL. The Metal probe ran with shader sources removed and desktop confirmation is a separate gate. |
| Live polished tour | PASS. Both measured Metal policies covered the full 80-second tour with positive presentations and retired every submitted frame. |
| Editor Inspector and resize | PASS on Metal 4 and Apple OpenGL 4.1. The native EditorLayer selected the polished arrival camera, exercised the separate optical controls, resized from 1280×720 to 1120×760 and shut down normally. |
| Packaged player startup | PASS. The relocated signed Nutella product played and shut down normally on Metal 4 and Apple OpenGL 4.1 with access to the checkout and native SDK denied. |
| Owner visual acceptance | The owner accepted the polished presentation for the current milestone, with residual edge, reflection and direct-specular shimmer deferred. |
| Windows, Linux and Intel GPU | NOT RUN. |

The 640×360 on/off comparison at 42 seconds gave a maximum difference of
seven display codes for dirt. 0.068% of pixels differed by at least three
codes. Glare color, depth and picking tests exercise the production
paths. The achromatic white emitter's reflected red, green and blue
centroids were 229.258, 231.611 and 233.908 pixels on both APIs. A white dirt
plate multiplied linear flare by exactly 1.5. Full occlusion yielded zero
added glare, and missing texture fallback was exact.

The checkout-local delivery is under `build/pavilion-production`. It
contains `pavilion-before-after.mp4` with the original on the left,
full-resolution originals for both arms, a hero set and the signed
Nutella export. Suggested review points are 9 seconds for arrival detail,
16 for the low sweep, 26.5 and 28.2 for the portrait and rack, 42 for the
archive, and 80 for the seam.

Run the ordinary production or stress tour with the authored Metal settings.

```sh
python3 scripts/hazel.py run Nutella --config Release --metal \
  --project examples/RenderingShowcase/RenderingShowcase.hproj
python3 scripts/hazel.py run Nutella --config Release --metal \
  --project examples/RenderingShowcase/RenderingShowcase-Stress.hproj
```

The stock offline runner uses `study.py loop --width 1920` for matched
20 Hz playback. Use `--project` to select either descriptor and separate
`--output` directories for each run. The recorded evidence includes the
pacing request, exact archive and shader hashes, and native check outputs.
[Projected width](evidence/PavilionProduction_v1/projected-width.json)
[Offscreen cost](evidence/PavilionProduction_v1/offscreen-cost.json)
[Original presentation](evidence/PavilionProduction_v1/pacing-original.json)
[Native and artifact verification](evidence/PavilionProduction_v1/qualification.json)

### Desktop follow-up at `7d46a78`

The unlocked M4 desktop completed both polished Ultra runs at 1920×1080 on
the 180 Hz monitor. The native `MetalM1Smoke --benchmark-metal` run used
`HAZEL_PRESENT_PAVILION=authored`, `HAZEL_PAVILION_AUDIT=tour`,
`HAZEL_PAVILION_VSYNC=1` and positive drawable timestamps. The alternate request
set `HAZEL_PAVILION_PRESENT_MIN_SECONDS=0.03888888888888889`. Statistics exclude
the first 30 matched presentations.

| Policy | Joined frames | Present interval median / p95 | GPU median / p95 | CPU-to-present median |
| --- | ---: | ---: | ---: | ---: |
| VSync, no minimum | 2174 | 33.42 / 44.57 ms | 36.17 / 43.73 ms | 109.62 ms |
| Seven refreshes | 1986 | 39.00 / 44.57 ms | 36.26 / 43.78 ms | 119.95 ms |

Both runs used all three submission slots, recorded zero submission errors and
retired every attachment generation. The seven-refresh request concentrated
89.8% of intervals in its modal bucket and increased median CPU-to-present time
by 10.32 ms. The tour retains its existing default pacing policy.
[Polished presentation](evidence/PavilionProduction_v1/pacing-polished.json)

The product startup test used the existing signed `Pavilion-Production-macos-arm64-Release.zip`
(`60ef39a40c24b7a02ee7de905d794942cdc0220d788cb526121b9706de1e836c`),
relocated to a path containing spaces and Unicode. Metal recorded 66 completed
submissions, 62 positive presentations and zero submission errors. OpenGL
completed 60 rendered frames. Native dependency closure and the signature were
verified after normal shutdown on both paths. The `MigrationEditorSmoke
--pavilion-resize` run exercised the stock EditorLayer with a private profile.
Metal completed 40 submissions, with 33 positive presentations and zero live
attachment generations or ImGui bytes after shutdown. OpenGL reported no error
after resizing. The editor opened the project in its script-free editing path.
The expanded Inspector check selected `01 Arrival` in the live Properties
panel and verified the focus half-life, shutter angle and lens effect widgets.
The follow-up Metal run completed 40 submissions, with 31 positive
presentations, zero submission errors and no retained attachments or ImGui
bytes at shutdown. Apple OpenGL completed the same Inspector and resize check.

Native comparisons used the existing research worktree with ordinary runtime
settings. The commits contain the optics and Pavilion changes. Stage 1's
private renderer experiments and diagnostic modifications are retained in
their existing worktree and evidence locations.
