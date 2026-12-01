# The Pavilion east wing

## Layout and operating modes

The new route keeps the original 80-second aviation segment through the
courtyard, hall, Flight Helmet and optics archive. It extends the exterior
walkway into an automotive hall, crosses the Materials Collection to the
Cornell Laboratory and returns via the forecourt. High and Ultra share
geometry, camera splines and material content. The original Pavilion project,
Materials Annex and diagnostics keep their independent entry points.

The automotive hero uses the pinned Car Concept in its Carmine configuration.
Hazel-authored paint, rim and glazing overrides remain separate from the
imported materials. The inspection cameras frame the coachwork,
brakes and dashboard. The glass uses the existing nearest optical interface
model. Overlapping panes have the same screen-space transport limits as other
Hazel glass. Glass Vase with Flowers and the diffuse-transmission tea set keep
the original glTF meshes and textures. For the porcelain comparison,
one set has the source diffuse layer and the other uses an opaque assignment.
The Barn Lamp and coated wicker come from the existing Annex.

The Cornell reference room is an open-front reference chamber with a
neutral floor and ceiling. The actual light is one neutral point source at
`(0, 3.72, -0.40)` with intensity 78, range 14 m and a 512² point shadow.
The panel marks the ceiling position. It is visible emission and supplies
no area-light transport. The direct lighting reference uses Hazel's finite
inverse-square source convention, a one-centimetre softened core and smooth
range cutoff. Picking, shadow coverage and the material model remain
independent of the displayed panel. The reference keeps a fixed camera/exposure
and disables TAA. The exhibition configuration uses the same material controls
under authored spotlights and studio illumination. Neither computes
path-traced interreflection or matches a Cornell area-emitter solve.
[Point-source qualification](point-shadows.md) ·
[Diffuse transmission front/back oracle](diffuse-transmission.md)

## Content and rendering contracts

- Visibility uses the renderer's guarded camera frustum. Car geometry remains
  in separate mesh parts with the authored materials. Shadow submissions
  retain their normal light-volume selection. No mesh decimation or texture
  downsampling was applied to the hero.
- The full route retains the original two baked probes and global sunset
  environment. The east wing uses actual scene lighting, the same global
  environment, and SSR on eligible surfaces. The standalone gallery uses the
  prepared Studio environment with the architectural room visible against it.
- The source inventory includes 213,139 imported car triangles. The GLB's
  208 removed zero-area triangles were below the bounded native cooking
  threshold. All 11 retained car maps match independent PNG decodes. All
  retained sample PNGs match exactly. The remaining JPEGs show RGB decode
  rounding and identical alpha. See the full [asset evidence](evidence/Exhibitions_v1/assets.json)
  and [source notices](../../examples/RenderingShowcase/NOTICE-Pavilion.md#automotive-gallery-and-east-wing).
- The current exhibition covers anisotropy, clearcoat, diffuse transmission,
  optical transmission, volume, dispersion, emissive strength, SSR, shadowing,
  probe/global IBL, ambient occlusion, temporal reconstruction, bloom and
  physical lens controls. Sheen, iridescence, retroreflection, source named
  material variants, and explicit glTF light import remain unsupported.

## Acceptance

Native captures, portable asset closure and independent material tests are
technical evidence. Owner visual acceptance, live material Inspector workflows
and additional GPU/OS testing remain open.

## Apple M4 measurements

The Release runners sampled nine 1280×720 poses with six warm-up and
18 measured frames per pose. The warm test used native offscreen targets.
The OpenGL and Metal GPU columns come from different APIs. The OpenGL number
is the full query interval on Apple GL 4.1, and may include submission stalls.
The sampled route preceded the extra porcelain stop. The car reveal, wheel,
cabin and original Pavilion times are identical in the final route. The
late lab samples moved with the additional stop.
[Per-pose measurements and variant counts](evidence/Exhibitions_v1/performance.json)

| Car reveal at 94 s | CPU scene submission p50 | GPU/query p50 | GPU/query p95 | GPU/query p99 | Median draw commands |
| --- | ---: | ---: | ---: | ---: | ---: |
| Metal High | 16.7 ms | 23.0 ms | 24.5 ms | 24.6 ms | 1176 |
| Metal Ultra | 16.9 ms | 27.4 ms | 27.7 ms | 27.8 ms | 1174 |
| OpenGL High | 123.8 ms | 125.0 ms | 129.4 ms | 130.9 ms | 917 |

Ultra peaked at about 377 MB in tracked attachments and High at 309 MB
over the nine offscreen samples. The recorded frame packet peaks were about
1.01 GB and 0.94 GB respectively. Frame packet accounting includes retained
frame resources and tracked submissions. These figures measure distinct
quantities and do not give a texture-only residency breakdown. The largest
Metal draw count occurred at the reveal, including shadow and depth passes.
OpenGL linked 17 forward variants in the sampled tour, with compile timings
and active samplers recorded per key. Its fallback runs below the 20–30 FPS
cinematic target on this hardware.

A signed Ultra package recorded 63 positive Metal presentation timestamps
on launch at 1280×720. After discarding the first ten intervals, p50/p95/p99
were 44.6/50.1/52.9 ms. The median interval corresponds to about 22.4 FPS in
the sampled opening. The full-tour frame pacing record is an offscreen
result. It does not certify the presented frame rate throughout the route.

The final High track ran all 206 seconds at a fixed 20 Hz simulation step,
with native 960×540 offscreen captures from the east wing. TAA history
survived the loop seam. The runner reported 15 history resets and a seam
velocity delta of 0.00494. The motion preview contains actual sampled frames
of the car reveal, wheel and cabin, Barn Lamp, vase, porcelain and lab. Owner
playback review and full-route real-window timings remain open.
[East wing motion preview](../../examples/RenderingShowcase/evidence/east-wing/east-wing-tour.mp4)

The focused native offscreen Release and Debug material checks and
SceneFoundationSmoke passed on the M4. Package and desktop evidence were
collected in the existing checkout, which also had unrelated local rendering
experiments. The published commits contain the isolated material and exhibition
changes. Windows, Linux and other GPUs have no new qualification evidence.

## Reproduce

Cook the stripped Carmine GLB with
[prepare_car_concept.py](../../examples/RenderingShowcase/tools/prepare_car_concept.py),
and import it as `Exhibitions/CarConcept`. Import the unchanged pinned
vase and porcelain GLBs as `Exhibitions/GlassVaseFlowers` and
`Exhibitions/DiffuseTransmissionTeacup`. Then run
[author_exhibitions.py](../../examples/RenderingShowcase/tools/author_exhibitions.py)
with `HazelProject` as its positional argument. The script uses Python with
PyYAML and Pillow, and existing Pavilion and Materials Annex assets.

For the native study at a fixed pose, use the existing study runner and an
exhibition descriptor. Use its `loop-check` mode on Full Exhibition for the
history and seam test. The native `benchmark` mode also accepts custom tour
seconds through `HAZEL_PAVILION_BENCHMARK_TIMES` with
`HAZEL_PAVILION_BENCHMARK_TRACK=1`. Supply these to the graphics executable
when collecting custom measurements, as the study wrapper filters inherited
Hazel environment variables.

## Package and editor checks

The final 206-second Ultra descriptor passed the signed, relocated Nutella
smoke test on Metal 4 and Apple OpenGL 4.1. The extracted project had no
authoring GLB, glTF or HDR files. Both launches denied checkout and developer
SDK access and verified the bundle signature after shutdown. Metal completed
64 submissions and 62 presented frames with zero validation errors. OpenGL
rendered 60 frames and closed normally.

Hazelnut opened the Automotive descriptor and passed the native Metal
60-frame editor smoke. The project reported that its optional script
module was unbuilt. The Material document tests covered edit, save,
undo, redo and reload. The live Inspector interaction checklist remains
unrun. [Qualification record](evidence/Exhibitions_v1/qualification.json)

## Mesh catalog capacity

The layered exhibition contains 175 unique mesh references. Testing a build
from committed sources exposed the older 32-entry CPU mesh cap as a launch
failure. The cache now admits accepted meshes and materials according to their
existing byte budgets. Negative lookups retain a separate bounded inventory.
The 128 MiB geometry GPU cache uses byte-based admission and evicts only entries
with no external owner. Scene submissions can retain their accepted geometry
and material generations while later draws update the cache.

The clean CPU fixture retained 70 mesh and 140 material versions concurrently.
The mesh and material byte ceilings and the environment-specific version
budget continue to apply. See the
[Layered Exhibition qualification record](layered-exhibition-qualification.md).
