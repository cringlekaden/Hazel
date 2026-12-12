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
