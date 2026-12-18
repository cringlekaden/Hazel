# Rendering Reference — Core_v1

A maintained diagnostic project, independent of showcase art direction. It uses
native-authored scenes, the normal project asset service and the ordinary editor
and RuntimeSession paths. No scripts need to be compiled for viewing or Play.
Core_v1 demonstrates unlit 2D with orthographic and perspective cameras. Additive
Import_v1 and Direct_v1 cover native assets and direct PBR. Additive IBL_v1 cases cover prepared image-based lighting.

After building the selected configuration:

```sh
python3 scripts/hazel.py run Hazelnut --config Debug --project examples/RenderingReference/RenderingReference.hproj
python3 scripts/hazel.py run Nutella --config Debug --project examples/RenderingReference/RenderingReference.hproj
python3 scripts/hazel.py run Nutella --config Debug --project examples/RenderingReference/RenderingReference-Perspective.hproj
```

[Asset notices](NOTICE.txt)

## XeGTAO contact study (Metal 4)

Open `RenderingReference-XeGTAO.hproj` with Metal and compare contact shading around the objects with ambient occlusion enabled and disabled.

## LocalLights_v1 authored point and spot gallery

Open `RenderingReference-LocalLights.hproj` and change the light range and cone angles in the Inspector.

## Directional shadow study

Use `RenderingReference-Shadows.hproj` to inspect cast shadows while moving between near and distant receivers.

## Spotlight shadow study

Use `RenderingReference-SpotShadows.hproj` to compare the projected cone and the shadow boundary.

## Point and spot shadow study

Start in `RenderingReference-PointShadows.hproj` and compare the combined lights in `RenderingReference-CombinedShadows.hproj`.

## Smooth glass and thin sheets

The **Smooth glass** scene places a faceted glass sphere and a mirrored, nonuniform slab in front of emissive bars. Look for bending, reflections and internal bounces. **Thin sheets** places three separated panes in front of the same target. The stripes stay straight through the tinted overlaps. The smaller reflected card moves independently. These are path tracing controls. Nutella uses the front camera. Hazelnut has its own orbit camera. Use the [editor controls](../../docs/editor-guide.md#preview-path-tracing-on-metal-4) for depth, resolution and accumulation.

Run one line at a time from the checkout root after building Release on Apple Silicon. For the second scene set `project=examples/RenderingReference/RenderingReference-ThinSheets.hproj` and repeat.

```sh
project=examples/RenderingReference/RenderingReference-SmoothGlass.hproj
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-trace --project "$project"
bin/Release-macos-arm64/Nutella/Nutella --metal --path-trace --project "$project"
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-denoised=50,1,4 --project "$project"
HAZEL_OUTPUT_RESOLUTION=1280x720 bin/Release-macos-arm64/Nutella/Nutella --metal --path-denoised=50,1,4 --project "$project"
```

The original Apache-2.0 Optics_v1 source contains a four-subdivision icosphere and a unit plane, cooked by HazelProject. The scenes reuse the native unit cube.

## Absorption and frosted transmission

**Volume glass** compares a smooth absorbing sphere with a rough absorbing slab. Their shared attenuation color is (0.25, 0.64, 0.81) at 0.4 world units. The sphere’s chord length varies across the image. Its 5,120 flat facets break up the refracted bars even at high sample counts. **Frosted sheets** compares a frosted pane, a textured rough pane with a tangent normal and a mixed metallic/dielectric pane above a matte plinth. The original unit pane in Optics_v2 has UV0 and a cooked tangent frame. Its packed map uses G roughness and B metal. The separate weight map uses R. All new diagnostic assets are original under the repository license.

Choose one project, then run one command at a time on Apple Silicon after a Release build. The same commands accept the SmoothGlass and ThinSheets projects above. For matched inspection set depth 8 in Hazelnut. Nutella Reference uses depth 4. The MetalFX examples explicitly request half resolution, one sample and depth 4.

```sh
project=examples/RenderingReference/RenderingReference-VolumeGlass.hproj
# For the sheets use the following assignment instead
# project=examples/RenderingReference/RenderingReference-FrostedSheets.hproj
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-trace --project "$project"
HAZEL_OUTPUT_RESOLUTION=1280x720 bin/Release-macos-arm64/Nutella/Nutella --metal --path-trace --project "$project"
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-denoised=50,1,4 --project "$project"
HAZEL_OUTPUT_RESOLUTION=1280x720 bin/Release-macos-arm64/Nutella/Nutella --metal --path-denoised=50,1,4 --project "$project"
```

## Physical material gallery

The upper shelf compares brushed brass and a clearcoated teal dielectric. The lower shelf compares velvet and iridescent metal. The narrow shelf fronts show a mirrored, textured anisotropic clearcoat and a thickness-mapped film over a transmitting pane. The gallery reuses the original Optics geometry and parameter maps.

From the checkout root after a macOS arm64 Release build, use one command at a time. Reference accumulates independently. The interactive commands request 50% resolution, one sample and depth four. Nutella uses the authored front camera. Hazelnut opens its editor view.

```sh
project=examples/RenderingReference/RenderingReference-MaterialGallery.hproj
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-trace --project "$project"
HAZEL_OUTPUT_RESOLUTION=1280x720 bin/Release-macos-arm64/Nutella/Nutella --metal --path-trace --project "$project"
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-denoised=50,1,4 --project "$project"
HAZEL_OUTPUT_RESOLUTION=1280x720 bin/Release-macos-arm64/Nutella/Nutella --metal --path-denoised=50,1,4 --project "$project"
```

Inspect the width and orientation of the brass highlight, the second reflection on the teal coating, velvet edges and the film color change as the camera moves. The RGB film model is approximate. MetalFX can soften thin highlights and trail reflected motion.

## Hollow glass

The narrow-neck vase has smooth interfaces. The square cup has rough ones. Look at the striped cards through both sides of each vessel, then move above the lip to see the air cavity. Both have a finite base. The [source generator](tools/hollow.py) builds connected outer, rim and inner faces. The checked-in import and scene are ready to use.

Run one command at a time from the checkout root with a Release Metal build. Use the same size and camera when comparing modes. Set the editor to depth eight for the matched fixture. The CLI examples use host defaults. MetalFX can blur the stripes and highlights after a camera cut.

```sh
bin=bin/Release-macos-arm64
p="$PWD/examples/RenderingReference/RenderingReference-HollowGlass.hproj"
export HAZEL_OUTPUT_RESOLUTION=1280x720
"$bin/Nutella/Nutella" --metal --path-trace --project "$p"
"$bin/Nutella/Nutella" --metal --path-denoised=50,1,4 --project "$p"
"$bin/Hazelnut/Hazelnut" --no-restore --metal --path-trace --project "$p"
"$bin/Hazelnut/Hazelnut" --no-restore --metal --path-denoised=50,1,4 --project "$p"
```

## Bulk film ring

Set `p="$PWD/examples/RenderingReference/RenderingReference-RingGlass.hproj"` in the [hollow glass commands](#hollow-glass). The [square torus](tools/ring.py) has an open passage through both rims. Move above it to see the through-hole. The right-hand glass has rough, coated interfaces and finite absorption. The vase on the left is unchanged. Inspect the colored reflections and the stripes through the walls, especially at pan onset. The RGB film model is approximate and MetalFX softens the highlights.

## Kinetic Gallery

Open [RenderingReference-Kinetic.hproj](RenderingReference-Kinetic.hproj) and press Play. The amber lamp and point light share a travelling carriage. The lift supports a free Jolt sphere and the porcelain shuttle crosses the brass reflection. The fixed glass block exposes first-interface reconstruction limits. The [scene](Assets/Scenes/Kinetic_v1.hazel) uses separate unit-scale physics roots and scaled mesh children. No script assembly is required.

Use [the Metal 4 walkthrough](../../docs/editor-guide.md#kinetic-gallery) for Play, Simulate, Reference and still capture. On Apple Silicon with Release Nutella built, double-click [Kinetic.command](Kinetic.command) in Finder to run at 1280×720. The scene also provides moving occluders, contacts and off-axis reflectors for future shadow and reflection comparisons.

## Stride Gallery

[Stride Gallery](RenderingReference-Stride.hproj) uses the Kinetic set and two instances of a single imported mannequin. Follow the [Metal walkthrough](../../docs/editor-guide.md#stride-gallery) or launch [Stride.command](Stride.command). No script build or external download is required.

The Surveyor source comes from Quaternius’ Universal Animation Library Standard under [CC0](Assets/Reference/Stride_v1/Quaternius-CC0.txt). Stride selects Jog, Walk and Sprint, adds a bounded translation track above the walk rig and uses two Hazel graphs. The first runner demonstrates extraction on a short repeating track. Its returning half cycles the forward stepping animation backwards across the deck. The second runner stays in place. The set, lighting and material overrides are native Hazel content.
