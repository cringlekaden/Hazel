# Pale sphere outlines

The owner accepted the hidden-environment explanation and asked to resume
materials work. The Reflection Study now uses a fill that matches the dark
backdrop. The BRDF and frozen grazing-reflection tests retain their existing
behavior.
[Before and candidate at the recorded close-orbit pose](evidence/SphereHalo_v1/reflection-study-before-after.jpg)

## Controlled reproduction

The native fixture renders four copies of the same frozen sphere at 768×432.
The base RGB is `[0.02, 0.012, 0.005]` in scene linear. The two columns use
metal fractions 0 and 1. The top row has roughness .08 and the bottom row .7.
All use an orthographic camera, unchanged surface normals and opaque coverage.
It tests a .25 uniform source and the original Studio Small 09 HDRI at gains
1 and .03, a hidden or visible sky, a black environment control and a single
directional light.

| Contribution | Observation |
| --- | --- |
| Direct and diffuse IBL | The direct-only arm produces the expected directional highlight without the neutral silhouette. The diffuse IBL term is weak near the smooth dielectric edge and zero for metals. |
| Global specular and background | Global single scattering already shows the rim in scene-linear FP32. Making the sky visible changes the background and gives identical foreground RGB for both sources. With all lights and environments removed, the foreground is zero. |
| Local reflections and SSR | A local probe containing the same uniform radiance can reproduce the pale grazing response. The global-only reproduction has neither. Enabling production SSR changes covered display-linear RGB by .00156 at p99 in the controlled uniform case. |
| Fresnel, DFG and repeated scattering | The native DFG lookup and the sampled environment reconstruct the rim via the single-scatter coefficient. The repeated-scattering residual in the uniform arm peaks at `0.000413` linear RGB. |
| Normals and visibility | The unmodified shading and geometric normals have positive N·V throughout the controlled visible coverage. Restricting FP64 illumination to the geometric hemisphere changes the constant sample set by at most `0.000541` RGB and the photographic set by `0.002101`. The open scene contains convex receivers and no surrounding blockers. |
| Occlusion | The linear material AO control scales indirect specular by exactly `128/255`. Metal screen-space AO changes the diffuse contribution in this fixture. Its absence cannot account for the isolated specular rim. |
| Output and temporal effects | The rim exists in raw HDR with post effects disabled. Separate captures toggle bloom and Metal TAA and apply a −2-stop exposure change. |

[Side-by-side constant and photographic renders](evidence/SphereHalo_v1/constant-and-photo-comparison.jpg)
[Isolated lighting contributions](evidence/SphereHalo_v1/isolated-contributions.jpg)

## Independent and cross-engine checks

At 56 stratified raster samples per environment, the independent FP64
reference integrates single scattering with the source HDRI and a
microfacet-domain quadrature. Orders 512 and 1024 agree within
`9.27e-7` RGB for the uniform case and `4.48e-5` for the photographic case.
Across samples with N·V below .15, native specular RGB RMS error against the
single-scatter reference is `0.000107` for uniform lighting and `0.01169`
for the photograph. The per-pixel comparison includes Hazel's small
repeated-scattering contribution. The photographic split-sum approximation
retains errors documented in the existing IBL investigation.

Native Filament v1.81.0 runs the same geometry, material factors, camera and
source HDR texels with post-processing disabled. Its FP16 linear readback and
Hazel's FP32 readback use the same offline Neutral and sRGB transform in the
comparison. A quarter-turn longitude permutation aligns the original photo
with Filament's cubemap convention without changing the RGBE texels.
Filament also produces a rim with the sky hidden. For the smooth dielectric
grazing samples under the uniform source, mean linear specular luma is .147
in Hazel and .147 in the single-scatter oracle. Filament's full luma is .096.
These measurements describe the rendered response, with different engine
DFG and multiple-scattering implementations.
[Filament source at v1.81.0](https://github.com/google/filament/tree/v1.81.0)
[Filament IBL and occlusion design](https://google.github.io/filament/main/filament.html)

The public TheCherno channel has an image-based lighting development video.
The public Hazel repository describes the separate private Hazel-dev renderer.
The specific reported fix and its implementation could not be verified from
those public sources.
[Public IBL development video](https://www.youtube.com/watch?v=fs9ChRr4VHM)
[TheCherno's public Hazel README](https://github.com/TheCherno/Hazel#the-plan)

## Reflection Study lighting

The old static Reflection Study placed a hidden .25 uniform light behind a
dark .025–.035 RGB backdrop. The generator now uses gain .1, which gives .025
scene-linear fill. Bright and colored highlights continue to come from the
room lights and local probes. On the recorded pose at 2022×748, covered
edge p95 display-linear luma drops from .137 to .045 on the polished metal
and from .140 to .078 on the smooth dielectric. Picking and depth match
exactly. Hazelnut exposes the linked sky-and-light mode and an explicitly
named hidden-light mode. Existing scene files keep their saved settings.
The photographic control shows a visible sky linked to its lighting.

The bright uniform input remains available via `--uniform-ibl-stress`. Existing
frozen assets and their expectations retain their original values. The
Pavilion uses a separately authored photographic sky. Future material
gallery renders should show the lighting environment or deliberately name and
grade the hidden fill.

Native Debug and Release pass the controlled captures and recorded workspace
comparison on Apple M4 Metal 4 and Apple OpenGL 4.1. All 40 shared diagnostic
captures have identical cross-backend picking. Metal retires all 56 controlled
submissions per configuration with zero errors or pending resources. The scene
and authoring changes add no runtime pass, GPU resource or shader variant.
Linux, Windows and Intel GPU are untested for this checkpoint.
[Numeric evidence, source hashes and native results](evidence/SphereHalo_v1/qualification.json)

## Reproduce

```sh
python3 scripts/hazel.py build --config Release --tests \
  --target MetalRenderer2DQuadSmoke --target MigrationRenderer2DSmoke --target Hazelnut
python3 scripts/macos/sphere_halo.py --config Release \
  --resources /path/to/prepared-production-resources --output /path/to/new-results \
  --workspace 'build/reflections-study/Study Project/Reflection Study.hproj'
```

Use a previously generated bright Reflection Study for the workspace pair.
The same runner accepts Debug. The independent `--ibl-reference-ndf` mode of
`MigrationRenderer2DSmoke` takes a source HDRI, a text input file, an order and a
unique output path. The reference inputs contain the captured normal, view,
geometric normal, material and occlusion for each sample.
[FP64 inputs](evidence/SphereHalo_v1/fp64-inputs.txt)
[Corresponding sphere IDs, N·V and raster coordinates](evidence/SphereHalo_v1/fp64-pixels.txt)

The Filament comparison uses the official Apple Silicon v1.81.0 SDK and
`cmgen -q -f ktx -s 256 --ibl-samples=2048 -x <destination> <source.hdr>`.
Generate the glTF fixture and the aligned photo with
`python3 tests/experiments/filament_sphere_halo_inputs.py <reference-assets> <destination>`.
Compile the capture source with C++20 against the SDK's `include` directory
and the arm64 archives except `libfilamentapp*.a`. Link zlib and Cocoa,
CoreVideo, Foundation, Metal, QuartzCore, CoreGraphics, IOKit and OpenGL.
Pass the GLB, generated IBL KTX, gain and linear FP16 RGBA output path to
the executable. The reference uses gains 1 and .03.
[Independent Filament capture source](../../tests/experiments/filament_sphere_halo.cpp)
[Matched Filament fixture generator](../../tests/experiments/filament_sphere_halo_inputs.py)
[Filament v1.81.0 release](https://github.com/google/filament/releases/tag/v1.81.0)
