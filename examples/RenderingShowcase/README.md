# The Pavilion

A dusk aviation exhibition built around an A–11 flight helmet and a suspended
bronze sculpture. The courtyard opens onto a honed marble hall and then
onto a narrower optics archive. Ultra and High share the exhibition art
direction and the local reflection bakes.

![The Pavilion at dusk](evidence/production/arrival.jpg)

[Helmet close-up](evidence/production/helmet.jpg) ·
[Optics archive](evidence/production/archive.jpg)

## Full exhibition and east wing

![Carmine Concept in the Automotive Gallery](evidence/east-wing/carmine-concept.jpg)

[East wing motion preview](evidence/east-wing/east-wing-tour.mp4) ·
[Barn Lamp](evidence/east-wing/barn-lamp.jpg) ·
[Porcelain comparison](evidence/east-wing/porcelain.jpg) ·
[Cornell reference chamber](evidence/east-wing/cornell-reference.jpg)

Open [Full Exhibition](RenderingShowcase-FullExhibition.hproj) in Nutella for
the extended loop. The original aviation route leads back through the court
to the Automotive Gallery, then follows the Materials Collection into the
Cornell Lighting Laboratory.

```sh
python3 scripts/hazel.py run Nutella --config Release --metal \
  --project examples/RenderingShowcase/RenderingShowcase-FullExhibition.hproj
```

[Full Exhibition High](RenderingShowcase-FullExhibition-High.hproj) uses the
same camera route with lower shadow and screen effect settings.
[Exhibition Highlights](RenderingShowcase-Highlights.hproj) runs an 89.8-second
loop through the courtyard, Flight Helmet and optics archive, then gives the
car reveal, coachwork, Materials Collection and Cornell chamber their own views.
[Automotive](RenderingShowcase-Automotive.hproj),
[Cornell Exhibition](RenderingShowcase-CornellExhibition.hproj), and
[Cornell Reference](RenderingShowcase-CornellReference.hproj) open at fixed
overview cameras. The original Pavilion stays available from
[RenderingShowcase.hproj](RenderingShowcase.hproj).
In Hazelnut, select one of the named cameras under **Automotive** or
**Cornell Lab** and make it the primary camera to inspect a specific exhibit.
The **Velvet under raking light** and **Thin-film glass and metal** bookmarks
frame the original Mango Velvet Sheen Chair and Iridescence Lamp. Both appear
along the Materials Collection aisle on the full and highlights routes.

[Automotive reveal](evidence/layered-exhibition/automotive.jpg) ·
[Cornell exhibition](evidence/layered-exhibition/cornell.jpg) ·
[Mango Velvet](evidence/layered-exhibition/mango-velvet.jpg) ·
[Iridescence Lamp](evidence/layered-exhibition/iridescence-lamp.jpg)

[Layered Exhibition qualification](../../docs/design/layered-exhibition-qualification.md)
records measured 1080p timing, material controls and packaging results.

| Where to look | What to observe |
| --- | --- |
| Aviation hall and optics archive | Directional, point and spot shadows, global and local reflection probes, roughness-dependent SSR, and the original Flight Helmet's transmissive visor. |
| Materials Collection | Directional Barn Lamp brushing, grazing Charlie response on the Mango Velvet Chair, and angle-dependent interference in the Iridescence Lamp's glass and metal. |
| Carmine Concept | Separately roughened clearcoat over the flake finish, anisotropic satin front rims, blue-grey transmissive glazing, detailed cabin, and emissive headlamps and rear lamps. |
| Materials Collection | Barn Lamp's directional brushing, coated wicker, the volume glass vase, and matched porcelain cups with and without diffuse transmission. |
| Cornell Exhibition | Coated versus uncoated ceramic, diffuse and anisotropic controls, thin blue glass, amber volume and dispersion, and a paired paper backlight test. |
| Cornell Reference | Fixed exposure and cameras, neutral floor and ceiling, red and green walls, and a single point source. This is a direct-light comparison chamber. The visible ceiling panel does not act as an area emitter. |
| Metal tour | Physical focus and shutter through the cockpit and Helmet, TAA and ambient occlusion on the floor and under the chassis, and bloom from the practical fixtures. |

The car, vase and porcelain use cooked glTF meshes and materials.
The showpiece paint, glass, and wheel changes are separate native material
assignments. [Sources and attribution](NOTICE-Pavilion.md#automotive-gallery-and-east-wing) ·
[Asset fidelity audit](GLTF-AUDIT.md#east-wing-source-and-cooked-fidelity) ·
[Qualification](../../docs/design/exhibition-expansion.md)

## Launch

From the Hazel checkout root on Apple Silicon macOS, with the matching products
built. The checkout includes cooked geometry, textures, HDR lighting and the
reflection bakes. The project launches without a project script module, asset
downloads, or an authoring tool.

```sh
python3 scripts/hazel.py build --config Release --target Hazelnut --target Nutella
project=examples/RenderingShowcase/RenderingShowcase.hproj
python3 scripts/hazel.py run Hazelnut --config Release --metal --project "$project"
python3 scripts/hazel.py run Hazelnut --config Release --opengl --project "$project"
python3 scripts/hazel.py run Nutella --config Release --metal --project "$project"
python3 scripts/hazel.py run Nutella --config Release --opengl --project "$project"
```

Nutella starts the eighty-second loop in Ultra and High. Diagnostic starts
from its fixed reflection camera. Hazelnut **Play** keeps the authored entrance
camera for editing and fixed-pose studies.
In Edit, select an object and press **F** to frame it. For one of the nine fixed
cameras, stop Play, clear **Primary** on the current camera, and set it on the
desired camera before playing again. Close without saving if the change was for
inspection only.

### Inspect in motion

In Hazelnut Play, check **Inspect camera** in the viewport. In Nutella, press
**I** during the tour to suspend its movement and fly from the current pose.
Press **I** again to resume. Add `--inspect-camera` to enter inspection at launch. Hold the right mouse button and use WASD
and Q/E to fly. Hold Shift for speed or Ctrl for precision. Use Option/Alt or
Space with left drag to orbit, Shift with left drag to pan, and the wheel to
dolly. Press **Home** to restore the authored view and **Escape** to release
the pointer.

### Nutella tour controls

| Key | Action |
| --- | --- |
| Space | Play or pause |
| R | Restart at the courtyard and reset camera history |
| [ or ] | Slow down or speed up, from 0.25× to 2× |
| I | Suspend the tour and enter inspection, or return to the tour |
| T / Y | Toggle TAA / SSR, including during inspection |
| D / M | Toggle physical DOF / shutter blur |
| F / G | Toggle lens flare / source-driven dirt |
| E / C | Compare manual gain 1 against auto exposure / neutral against Night Flight grading |

Around 24 seconds, the camera holds the helmet in focus at f/2–2.2, then
pulls focus to the exhibition sign and back. Near 40 seconds, the archive
practicals generate two subtle coated ghosts and a restrained streak. Fine
lens dust modulates the glare in that passage. Pause and press D, F, or G
at the corresponding pose to compare each effect. Use the low sweep or
return turn to compare the 135° shutter in motion.

### Quality

| Configuration | Launch descriptor | Settings |
| --- | --- | --- |
| Ultra / Cinematic | `RenderingShowcase.hproj` | 2048 per CSM cascade, four 1024 spot maps and one 512 point cube. SSR quality 2 with 56 steps, XeGTAO quality 3 and TAA on Metal. The tour varies aperture and optical strength across zones, with Cinematic reconstruction. |
| High / Interactive | `RenderingShowcase-High.hproj` | 1024 cascades, 512 spot maps, 256 point cube, SSR quality 1 with 36 steps, XeGTAO quality 2, Balanced optics and the same authored lighting and grading. |
| Diagnostic / Comparison | `RenderingShowcase-Diagnostic.hproj` | Uses the original meshes and lights. Starts at the reflection sweep with manual gain 1 at f/4, 1/64 s and ISO 100. TAA, bloom, grading and dedicated camera effects are disabled. Spatial reflections, probes, shadows and Metal AO remain available. |

OpenGL 4.1 uses spatial rendering, the portable local-light loop and raster
camera passes. XeGTAO, TAA and tiled Forward+ are exercised on Metal 4.
The shared scene uses one baked probe in the hall and one by the archive
entrance. Box projection approximates large room surfaces and can misplace
nearby curved objects. SSR contributes when it finds a valid on-screen hit.

The previous Studio scene and its fixed material studies are available through
`RenderingShowcase-Studio.hproj`, `RenderingShowcase-RoughnessSweep.hproj`, and
`RenderingShowcase-SurfaceDetail.hproj`. Their fixed poses remain recorded in
[views.yaml](Assets/views.yaml).

## Materials Annex

The Annex compares bare metallic-flake paint with lacquer on two matching
swept airfoil coupons. The original Khronos car paint and coated wicker sit
beside them under the same studio environment. Wicker uses separate normal
maps for the weave and the wrinkled coating. In Hazelnut, use the three named
cameras to inspect the same surfaces from repeatable viewpoints. Select an
object's material to edit coat weight, roughness, maps, or normal scale.

![Native Metal capture of the Materials Annex](evidence/material-annex/01-overview.jpg)

[Airfoil comparison](evidence/material-annex/02-airfoil.jpg) ·
[Wicker close-up](evidence/material-annex/03-wicker.jpg) ·
[Source and license credits](NOTICE-Pavilion.md#materials-annex)

```sh
project=examples/RenderingShowcase/RenderingShowcase-Annex.hproj
python3 scripts/hazel.py run Hazelnut --config Release --metal --project "$project"
python3 scripts/hazel.py run Nutella --config Release --metal --project "$project"
```

Use `--opengl` for Apple OpenGL 4.1. The Annex starts at a fixed camera.

Open `RenderingShowcase-ClearcoatDiagnostic.hproj` for the Khronos
comparison grid. Its columns isolate the base, the coated surface, and
the coat alone. The rows exercise partial coat coverage, roughness stripes,
and separate or shared normal maps. The single blended comparison control
uses a mask in this offline project. [Native capture](evidence/material-annex/04-clearcoat-diagnostic.jpg)

Open `RenderingShowcase-TransmissionDiagnostic.hproj` for the Khronos
transmission grid. Its rows compare polished, rough, and metallic surfaces
against a patterned backdrop. The columns compare factors and red-channel
maps, with and without alpha masks. Edit Optical transmission, IOR and
roughness in the Material panel. The studio environment lights the scene
and appears in the camera background. [Native capture](evidence/material-annex/06-transmission-diagnostic.jpg)

The Pavilion Ultra and High scenes use the Flight Helmet with its source
visor and full-resolution maps. The older bronze lens remains available in
the diagnostic and stress projects for comparisons.
[Matched Pavilion comparison](evidence/material-annex/05-pavilion-visor-comparison.jpg)
· [Matched camera move](evidence/material-annex/11-pavilion-visor-motion.mp4)

The clip shows the bronze preview on the left and the restored asset on the
right during the same excerpt of the Pavilion Ultra tour.

Open `RenderingShowcase-VolumeDiagnostic.hproj` to compare the Khronos
Attenuation Test rows. The author-supplied swatches, thickness factor,
thickness map, mesh scale and attenuation distance produce matching transitions
from pale to deep blue under the same visible environment.
[Native attenuation capture](evidence/material-annex/07-volume-attenuation.jpg)

Open `RenderingShowcase-VolumeIOR.hproj` to compare IOR from 1.0 through 2.42
across a roughness ramp. Select a tile's material to edit IOR, thickness and
absorption against the patterned background.
[Native IOR capture](evidence/material-annex/08-volume-ior.jpg)

Open `RenderingShowcase-AlphaCoverageDiagnostic.hproj` to view the original
Khronos clearcoat grid with its blended swatch. The Clearcoat Diagnostic
retains the mask derivative as a comparison. Edit the Alpha mode and
base-color alpha from the Material panel.
[Native alpha coverage capture](evidence/material-annex/09-alpha-coverage.jpg)

Open `RenderingShowcase-DispersionDiagnostic.hproj` to compare the original
Khronos prisms from dispersion 0 through 5. The matched-IOR row is a control.
The larger settings separate red and blue along the checkerboard edges.
The Material panel exposes dispersion in `20 / Abbe` units.
[Native dispersion capture](evidence/material-annex/10-dispersion.jpg)

Open `RenderingShowcase-BrushedMetal.hproj` for the imported Barn Lamp.
The left lamp uses the authored anisotropy texture. The right lamp has
anisotropy strength set to zero, with the same base maps, clearcoat,
emissive filament and glass. Nutella plays an eight-second camera move.
In Hazelnut, select the metal part and use the Material panel to edit
the strength, rotation in radians and direction map.
[Brushed metal comparison](evidence/material-annex/12-brushed-metal.jpg)
· [Camera move](evidence/material-annex/14-brushed-metal-motion.mp4)

The original Khronos rotation and disc controls use their own scenes.
`RenderingShowcase-AnisotropyDiagnostic.hproj` shows tangent rotation
and mapped direction. `RenderingShowcase-AnisotropyDiscs.hproj` shows
the changing highlight footprint from roughness 0 to 1.
[Rotation comparison](evidence/material-annex/13-anisotropy-rotation.jpg)
· [Roughness sweep](evidence/material-annex/15-anisotropy-discs.jpg)

### Feature-to-scene mapping

| Feature | Where to inspect it |
| --- | --- |
| Metallic/roughness PBR, core maps, direct and environment lighting | Annex airfoils, Studio copper sweep, Pavilion helmet paint and courtyard sculpture |
| Clearcoat factors, maps, and material editing | Annex airfoils and wicker close-up. The Clearcoat Diagnostic shows the weight, roughness and normal maps in independent comparisons. |
| Thin optical transmission | Pavilion Flight Helmet and the Transmission Diagnostic grid. The nearest optical surface transmits the opaque scene behind it. |
| IOR and volume | Volume IOR and Volume Diagnostic compare roughness, optical thickness and Beer–Lambert attenuation. |
| Source-over alpha coverage | Alpha Coverage Diagnostic, with the original blended coating swatch. |
| RGB dispersion | Dispersion Diagnostic, with the original Khronos IOR and dispersion grid. |
| Directional, spot and point shadows | Pavilion courtyard, exhibit key lights and passage practicals. The RenderingReference combined-shadow project isolates enablement and motion. |
| Local reflection probes, SSR and fallback | Pavilion reflection sweep and threshold. The Diagnostic descriptor starts at the reflection camera. |
| XeGTAO and TAA | Metal 4 Ultra or High. See the thin rails, orbital sculpture and floor seams in motion. |
| HDR bloom, flare, lens dirt and automatic exposure | Pavilion archive passage and courtyard-to-hall transition |
| Physical camera, DOF and autofocus | Flight Helmet focus pull around 24 seconds |
| Shutter motion blur, white balance, LUT and grading | Low shutter sweep and return turn. Use the tour controls for on/off and neutral comparisons. |

`RenderingShowcase-Stress.hproj` runs the original 80-second path with the
thin rings, original light setup and original scene settings for renderer
regression work. [Pavilion production study](../../docs/design/pavilion-production-polish.md)

## Camera study

[Historical Pavilion 2.0 track render](evidence/pavilion2/loop.mp4) uses the same
periodic sampler as the player. The native test samples it at 20 Hz to make
paired captures and validate the loop seam.

```sh
python3 examples/RenderingShowcase/tools/study.py loop --width 1920 --output build/pavilion-loop
python3 examples/RenderingShowcase/tools/study.py loop-pairs --output build/pavilion-optics
```

See the [2.0 stabilization record](PAVILION-2.md) and the
[glTF capability audit and roadmap](GLTF-AUDIT.md).

### Fixed-camera reference study

[Watch the rendered tour](evidence/tour.mp4). The native study plays the same nine
authored cameras at 30 Hz. It eases camera moves within each shot, tracks the
helmet and rack-focus marker in shot 07, and changes camera identity at the
editorial cuts. Shot 02 keeps one camera identity from the courtyard through
the doorway so exposure can adapt. The tour is rendered by the native test
host. Manual exploration uses the applications above.

```sh
python3 scripts/hazel.py build --config Release --tests \
  --target MetalRenderer2DQuadSmoke --target MigrationRenderer2DSmoke
python3 examples/RenderingShowcase/tools/study.py tour --width 640 --output build/pavilion-tour
python3 examples/RenderingShowcase/tools/study.py pairs --width 1280 --output build/pavilion-pairs
python3 examples/RenderingShowcase/tools/study.py 07 --backend opengl --output build/pavilion-gl-detail
```

The study produces numbered PPM frames with the final sRGB transfer applied.
To encode the whole tour with FFmpeg:

```sh
ffmpeg -framerate 30 -pattern_type glob -i 'build/pavilion-tour/*.ppm' \
  -c:v libx264 -pix_fmt yuv420p -crf 20 build/pavilion-tour.mp4
```

| View | What to inspect |
| --- | --- |
| 01 Arrival | Gold directional light, concrete aggregate, clipped grass silhouettes, contact shadows and the HDR sky. |
| 02 Threshold | Walk into the hall in one shot and watch auto exposure settle. |
| 03 Night Flight | Marble and bronze under diffuse/specular IBL, warm and cool spots, and the main point shadow. |
| 04 Reflection sweep | Compare the moving sculpture reflection and the same view with local probes only and with global IBL only. |
| 05 Kinetic exhibit | Watch the moving ring and warm spotlight on the two optics displays. |
| 06 Archive passage | Compare HDR bloom, occlusion of visible glare, automatic/manual exposure and the Night Flight grade. |
| 07 Flight helmet | Check the frontal focus point, bokeh and the rack focus to the back wall. |
| 08 Shutter sweep | Compare the same moving camera sample with the 180° shutter on and off. |
| 09 Closing gallery | Wide composition across the suspended sculpture, artifact and exit. |

[Feature coverage, performance and qualification](QUALIFICATION.md) ·
[Asset credits and licenses](NOTICE-Pavilion.md)

## Package for offline use

Stage one preset into a content-only project, then package the Release player.
The stage retains the accepted sky and reflection generations, mesh geometry,
texture maps, grade, and project notice. It omits the sampled HDR and cube
sources and the source GLBs.

Nutella export also excludes the source snapshot and sidecars owned by an
accepted glTF import. It retains material images, native geometry and the
manifest needed by the scene. See the [glTF capability matrix](../../docs/design/gltf-capabilities.md)
for the source formats available when preparing new exhibition assets.

```sh
python3 examples/RenderingShowcase/tools/study.py stage --output 'build/Pavilion café'
python3 scripts/hazel.py package --app Nutella \
  --project 'build/Pavilion café/RenderingShowcase.hproj' --output build/pavilion-package
```

Extract the archive and open `Nutella.app`. The packaged project is selected
automatically. The app executable also accepts `--metal` or `--opengl`.

The [texture compression example](../TextureCompression/README.md) is a
separate project for Basis Universal and native compressed texture testing.
The Exhibition uses its existing authored textures.
