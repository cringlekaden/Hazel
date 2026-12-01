# Anisotropic materials

ForwardPBR previously evaluated its base GGX distribution and energy table
from perceptual roughness and the view cosine. Each local reflection probe
used a separate specular cube sampler. The replacement keeps the isotropic
path for ordinary materials and supplies an oriented elliptical base lobe
for anisotropic draws. The map modulates direction and strength in the
authored tangent frame. Clearcoat keeps its own normal and isotropic lobe.

The direct lobe uses glTF's tangent alpha interpolation and reciprocal
correlated Smith visibility. A separate directional integration table uses
the same Schlick A/B basis as the frozen isotropic table. Its cosine means
drive the existing complementary diffuse and multiscatter layer. Both
tables live in one GPU texture and the original isotropic coordinates and
data are preserved. The split-sum environment path samples the narrow
axis roughness at the lobe center and two broader-axis offsets. Local
probes apply their own box correction to all three rays. The existing SSR
resolve stores a single isotropic ray and cannot reproduce the ellipse.
Anisotropic base reflection uses the environment and probes until the
resolve has directional support. Transmission continues to replace the
base diffuse contribution under the same Fresnel and layer ownership.

Directly integrating the reflection lobe against the environment in every
fragment would remove the split-sum approximation but would add dozens
of cube lookups per visible sample and per probe. A single bent-normal
lookup, similar to Filament's, is cheaper but cannot spread a highlight at
a perpendicular view. The initial design uses the center and paired
offsets so the width is visible at normal incidence. The paired lookups
preserve a constant environment and use the tabulated directional energy.
Measure the angular error against independent integration before extending
the approximation to additional lobes.

Apple OpenGL 4.1 cannot bind another forward sampler with both local probes
and all the existing maps. Its probe specular cubes will share a cube array
with per-layer mip offsets so source grids and tail interpolation survive.
The existing cosine array stays independent. Metal keeps its current probe
resources and uses a separate texture and dynamic sampler for the new map.
There are no new render targets. The principal costs are the lookup data,
possible OpenGL probe-array padding and the extra shading work on active
surfaces. Native material migration appends optional fields and a texture
role. Default materials and their existing documents keep their prior
semantics.

Qualification requires bounded source admission, material round trip,
native direct and global/local environment captures, an independent
directional GGX integration control, and matched legacy and anisotropic
showcase views. Measure active cost separately from baseline. The editor
archive, positive presentation and owner visual acceptance are tracked
individually.

[Khronos anisotropy specification](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_anisotropy/README.md)
[Filament standard material shading](https://github.com/google/filament/blob/main/shaders/src/surface_shading_model_standard.fs)

## Implementation and scope

Material version 12 stores strength, rotation in radians, and an optional
linear RGB direction map with its own chart, transform and sampler. Red and
green decode to the tangent-plane direction and blue multiplies strength.
The producer requires a source normal and tangent pair or a base normal
texture that supplies the MikkTSpace chart. It projects exported tangents
that contain a normal component back onto the tangent plane. The handedness
and projected direction are retained. Parallel frames receive a diagnostic.
The Material panel exposes each authored input.

The lookup stores 32 normal-cosine nodes in the existing fourth-root
parameterization, 16 tangent-plane azimuths, 16 roughnesses and 16 strengths.
It bakes Schlick A/B and their cosine-weighted means with 8,192 visible-normal
samples per node. The source table is little-endian UNORM16 (1 MiB). At first
use it is expanded into a shared 256×768 RGBA32F atlas (3 MiB), including
the original 256×256 isotropic table. Ordinary draws bind their existing
BRDF table. Metal specializes the new lobe out when strength is zero.
The native BRDF and probe cosine reads use a fixed linear sampler, leaving
15 dynamic samplers available to the combined material pipeline. OpenGL
uses 16 combined forward bindings.

The reflection approximation uses three prefiltered rays and a single
optical layer. Directional surface energy remains independent of how the
environment is filtered. A sharp environment source can expose the finite
number of taps, especially at high anisotropy and very low roughness. The
anisotropic base uses probe and global radiance for SSR-eligible surfaces.
The isotropic SSR path and the qualified dielectric Fresnel equations retain
their original contracts.

## Qualification on Apple M4

| Gate | Status and evidence |
| --- | --- |
| CPU import and authoring | PASS in Debug and Release. Shader-visible inputs and sampler/UV bindings round-trip with the optical extensions. Invalid strength, rotation and tangent inputs receive explicit diagnostics. Animation, skinning and compression are outside this static slice. |
| Native directional GGX | PASS in Debug and Release on Metal 4 and OpenGL 4.1. FP64 quadrature independently integrates the NDF with an analytic horizon boundary. Tests cover mapped and scalar directions, reciprocal views, a grazing white furnace, mixed dielectric/metal energy and two overlapping local probes with unequal mip origins. Worst scene-linear RGB errors across the four runs were 2.21e-5 for direct lighting, 3.64e-8 for reciprocity, 2.99e-8 for the global furnace and 8.29e-6 for local reflection. Picking and depth matched the analytic fixture. |
| Native resources | PASS for the Metal test's three pending mesh/material generations and retirement. Each focused run completed 15 submissions with zero validation errors and zero live attachment generations at shutdown. Both backends passed the 135-capture forward regression suite and the thin/volume/dispersion/coverage controls. The Pavilion Ultra helmet camera completed on both backends with the original visor. |
| Source fidelity | PASS for the original Barn Lamp, Anisotropy Rotation Test and Anisotropy Disc Test GLBs. Khronos glTF Validator reported zero errors and warnings for all three, and independent decoded RGBA8 comparisons matched all 11 cooked maps. The lamp exercises anisotropy, clearcoat, emission and volume in one scene. |
| Source-free relocation | PASS. Both signed app archives verified under a Unicode relocation path. Rendered the cooked lamp on Metal and OpenGL with authoring GLB/HDR inputs absent and checkout and SDK reads denied. The Metal run used offline artifacts with GLSL/MSL removed. |
| Presented smoke | PASS for relocated Hazelnut and Nutella on both backends. Metal reported 63 and 61 completed frames with positive presentation timestamps, respectively, with zero validation errors. The OpenGL runs exercised the same packaged scene without compositor timing. |
| Showcase | VISUAL CANDIDATE. The independent panels and the real lamp have native captures. The matched orbit sample contains 40 decoded 1280×720 frames at 30 fps, following 16 warm-up frames on Metal. Owner playback review and live Inspector save/reload remain open. |
| Other platforms | NOT RUN for Windows, Linux and other GPUs. |

The 1920×1080 offscreen lamp benchmark used three matched camera windows
with six warm-up frames and 18 measured frames each. Reported median GPU
times for strength zero and mapped anisotropy were 5.615/6.130 ms on Metal
and 7.839/8.127 ms on OpenGL. Metal's forward interval was 1.911/2.418 ms.
Both arms retain clearcoat, the original emitter and the glass. Tracked
Metal attachments peaked at 268,984,576 bytes in both arms. Frame-owned
textures and uploads peaked at 547,229,236/572,952,116 bytes. These intervals
measure the test workload independently of desktop presentation.

[Qualification measurements](evidence/AnisotropicMaterials_v1/qualification.json)
[Brushed Metal camera move](../../examples/RenderingShowcase/evidence/material-annex/14-brushed-metal-motion.mp4)
[Rotation Test](../../examples/RenderingShowcase/evidence/material-annex/13-anisotropy-rotation.jpg)
[Disc Test](../../examples/RenderingShowcase/evidence/material-annex/15-anisotropy-discs.jpg)

To regenerate the energy table or run the maintained regression suite:

```sh
c++ -O3 -std=c++17 -pthread scripts/generate-anisotropic-energy.cpp -o build/generate-anisotropic-energy
build/generate-anisotropic-energy Hazel/Resources/BRDF/AnisotropicGGX-v1.bin
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
python3 scripts/macos/metal_m4.py --config Release --resources Hazel/Resources --output build/anisotropy-forward
```

Set `HAZEL_ANISOTROPY_TEST=1` when invoking either graphics runner directly
with `--renderer3d-parity` to select the focused FP64 controls.
