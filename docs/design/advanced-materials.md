# Advanced glTF materials

The implementation status of sheen and thin-film interference is recorded in
the [Sheen design](sheen-materials.md), [Iridescence design](iridescent-materials.md)
and [Layered Exhibition qualification](layered-exhibition-qualification.md).
The design discussion below retains the original material-program context.

The production baseline is the polished Pavilion on `72216a9`. It uses ordinary
Metal TAA, full-rate XeGTAO and fixed-step SSR. The warmed native presentation,
camera, package and frozen lighting controls are recorded independently.
[Pavilion desktop qualification](pavilion-production-polish.md)
[Camera qualification](camera-system-qualification.md)
[Flight Helmet source audit](../../examples/RenderingShowcase/GLTF-AUDIT.md)
[Owner-reported sphere halo and lighting candidate](sphere-halo.md)

## Data flow and owners

| Responsibility | Source and contract |
| --- | --- |
| Admission | `tools/HazelImport/GLBSemantics.h` validates GLB framing inputs, declared extensions and supported semantics. `GLB.cpp` uses TinyGLTF for core accessors and hands off owned values. |
| Cooking and publication | `Cooking.cpp` owns decoded-channel packing and Mikk tangent generation. `Import.cpp` owns material/mesh hashes, detached prefab publication, reimport identity and accepted generations. |
| Authored materials | `MaterialDefinition` and its `.hmat` codec own values and per-slot sampling. `MaterialDocument` and Hazelnut's `MaterialPanel` own history and edits. `ProjectAssets` owns native dependency resolution and texture realization. |
| Surface sampling | `Renderer3D` binds per-draw geometry, uniforms, textures and immutable Metal resource versions. `ForwardPBR`, `DepthPBR` and `MotionPBR` share mesh position and base alpha semantics. SceneRenderer uses depth for shadow atlases and occlusion, and motion for TAA and the physical shutter. |
| Lighting and reflection | `ForwardPBR.glsl` owns directional, local and image-based BRDF evaluation. Prepared environment and static probe resources supply linear irradiance and GGX-prefiltered radiance. SceneRenderer schedules fixed-step SSR and its composite. SSR replaces the forward pass's eligible single-scatter specular contribution. FP32 probe captures reuse the forward path. |
| Presentation | SceneRenderer owns HDR, scene depth/picking, optical processing and display output. Metal artifacts are generated offline from shared shaders and checked against reflection/source identity. OpenGL 4.1 lowers the shared GLSL through Hazel's compatibility path. |

## Texture bindings

The current OpenGL specialization, Metal material descriptor table and native
resource measurements are recorded in [Forward material shader variants](material-shader-variants.md).
The earlier slot experiments below describe the path to this design.

The five core material roles each bind an image and sampler. Core import
preserves 8-bit encoded channels and alpha at full decoded
resolution. Base and emission use sRGB RGB sampling with straight linear alpha.
Normal, metallic/roughness and occlusion use linear channels. GPU mip creation
belongs to the backend and samples the role-appropriate pixel format. Retain
this ownership as coordinates and material roles grow.

Add UV sets to cooked geometry and choose UV set, scale, rotation and offset
per texture binding. The effective coordinates are `offset + R * (scale * uv)`.
Positive rotation turns the coordinates counterclockwise in the top-left UV
domain. `KHR_texture_transform` can override the
core `texCoord`. Carry the base-color selection through depth, shadow and motion
as well as forward shading. Keep Mikk tangents for the compatible existing
UV0 path. For normal maps with a different chart, evaluate a frame from the
effective chart and surface derivatives, with an explicit degenerate-chart
fallback and a numerical handedness comparison on both backends. Inspect
derivative behavior at divergent alpha coverage and mirrored world transforms.

Considered baking transforms into geometry and resampling images. Geometry
baking would need a separate coordinate stream for each distinct binding
transform and material override. Resampling changes data texels, wrap behavior
and independent mip signals. Per-binding transforms preserve one geometry and
authored texture generation across overrides. Version native codecs when needed,
retain original reads and emit original bytes for unextended data, including
the canonical reimport material keys. Start with two UV sets and report higher
indices explicitly. Compare the additional vertex and uniform traffic against
matched legacy draws before changing vertex stream layout further.
[Khronos texture transform](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_texture_transform/README.md)
[Khronos rotation clarification](https://github.com/KhronosGroup/glTF/issues/1563)

## Shared opaque BSDF

Resolve material properties once per fragment into a surface with a geometric
normal, resolved shading frame, base metallic/roughness lobe and explicit
optional layers. Give the base lobe the same Fresnel endpoints and angular
energy in direct lighting, global and local IBL, and the specular weight written
for SSR. Keep `GGX-MS_v2` and current arithmetic for legacy materials. The
two Schlick table coefficients generalize to `F0*A + F90*B` without rebaking
the underlying integrals. An RGB `F0` and scalar `F90` cover glTF's weighted
dielectric and conductor mix. At glTF defaults `F0=mix(.04, base, metal)` and
`F90=1`. In the dielectric term, square the normal-incidence IOR ratio, multiply
by specular color, clamp the result to one, then apply specular weight to both
endpoints. Blend with the conductor using metalness. Handle glTF's special
`ior=0` constant-Fresnel mode explicitly.

For general Schlick endpoints, use `Favg = F0 + (F90-F0)/21` in the existing
Kulla–Conty repeated-bounce term. Derive reciprocal diffuse from
`q(mu)=1-max(F0*A(mu)+F90*B(mu)+C*d(mu))`, where `d=1-A-B` and `C` is the
repeated-bounce Fresnel weight. Evaluate the residual using nonnegative terms
and an analytic limit near unit reflectance. A dielectric with zero specular
weight must leave a Lambertian base across direct and IBL. Verify held-out
normal, roughness, direction, furnace and colored-environment cases apart from
the existing frozen white-furnace and direct controls.

Add clearcoat with its own frame and roughness. A coat both contributes reflected
radiance and reduces energy available below it. Use masking and angle-dependent
transmission through the coat in the direct lobe, and qualify its directional
energy approximation in the IBL. Keep the coat and base probe contributions
independent. SSR presently owns only one reflection direction and replacement
weight, so replace only the represented lobe and leave the other lobe's probe
contribution in the HDR target. Extend the representation only when measurements
justify a second ray or a different reflection scheme. Anisotropy requires a
tangent-aware distribution and an independently checked IBL approximation.
Sheen needs its own roughness and energy allocation. Iridescence alters the
Fresnel response and requires wavelength/reference integration before the
split-sum fit can be accepted.

Filament's lit model separates the base, sheen and coat and specializes material
features. Retain the shared forward pipeline and compare a uniform branch per
draw with a small feature family. Avoid compiling every combination. OpenGL PBR
uses 15 of the 16 fragment texture units on the tested Apple driver. The
specular factor and color can first qualify without new texture units. The
textured form requires both inputs at once, with independent UVs, dimensions,
addressing and mip behavior.

For the textured step, evaluate storing the existing pair of local probe cosine
cubes in one OpenGL cube-map array. Both prepared images have one mip and
power-of-two edges. Place each cube at the integer mip matching its native
resolution, preserving image texels and hardware cube filtering. Cache the
pair by accepted generation, budget storage for both layers and any allocated
intermediate mips, and sample each probe with its layer and authored base
resolution. Keep the individual bindings if this path fails the two-probe,
different-resolution, frozen-reference and memory checks. A variant which
reuses a slot when a probe is absent cannot cover the full two-probe case.
Packing specular strength into specular color alpha would only preserve fidelity
when the two sampling contracts match. Bindless textures or a deferred G-buffer
would introduce new platform dependencies before establishing their benefit.
Measure default and enabled uniform and texture bindings, per-light work,
shader variant pressure and IBL sampling costs.
[Filament materials](https://google.github.io/filament/Materials.md.html)
[Filament rendering model](https://google.github.io/filament/main/filament.html)
[Khronos IOR](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_ior/README.md)
[Khronos specular](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_specular/README.md)
[Hazel multiscattering baseline](ggx-multiscattering.md)

## Transmission and qualification order

Introduce a scene-linear opaque radiance and coverage source before transmissive
surfaces. Reuse an immutable view of the opaque image or copy/resolve it into a
separate sampled texture when the backend requires it. Prevent a transmissive
draw from sampling its own target. Classify transmissive draws independently from
alpha coverage. Start with one resolved transmissive layer and an off-screen
lighting fallback, and compare against ordered per-layer capture if the visor
and overlapping glass tests require it. Own visible-surface depth, picking and
motion even if the light source comes from behind the surface. Probe bakes need
defined off-screen transmission semantics. Add thickness and Beer–Lambert
attenuation once thin transmission passes. Finish the material gallery with
official known-angle controls and qualify the retained Pavilion tour in motion.

Every native feature needs parser-to-package tests, independent numerical
evidence where relevant, and Apple OpenGL/Metal renders at the same resolution.
Record source/cooked input identity, shadow and picking coverage, editor
history, static capture, HDR rendering, cost, resource lifetime and matched
visuals before declaring each stage qualified. Keep the historical CSM
stress-parity and `IBLQuality_v2` reference limitations in their design records.

## Checkpoint 1.1 — Emissive strength and full-resolution GLB textures

The semantic pass now extracts declared material extension values into an
owned, source-indexed list. The core parser still skips generic extension
values and extras. Required declarations must be a unique subset of optional
usage declarations. Supported lit materials preserve the authored emissive
factor and native multiplier separately. The same material file and runtime
uniform feed the existing factor × texture × gain expression. The importer
retains Hazel's [0, 1000] native range and reports out-of-range values.

The GLB decoder retains at most 256 MiB of exact RGBA8 texels. Geometry and
images together are bounded at 320 MiB. Embedded source framing and individual
decoder limits retain their existing bounds. The publisher hashes each packed
image once for source identities, even when multiple materials or ORM slots
refer to it. Native image paths, mip policy, texture binding, shader interfaces
and the `.hmat` schema are compatible with existing assets.

| Gate | Result |
| --- | --- |
| Debug and Release producer/editor builds on Apple Silicon | PASS. No new first-party compiler warnings in changed files. |
| Native source and material document tests | PASS in Debug and Release. The frozen Import_v1 corpus retains its original expectations. Tests cover optional and required emissive strength, absent/zero/fractional values, invalid ranges and standalone material Save/Undo/Redo. |
| Khronos independent HDR reference | PASS. All five original cubes preserve gains 1, 2, 4, 8 and 16. Metal 4 and Apple OpenGL 4.1 in Debug and Release match FP64 `gain * [0.1, 0.5, 0.9]` within `3.815e-7` per RGB channel. |
| Cooked archive and native resource retirement | PASS. The relocated product resource layout renders the original emissive fixture on both APIs with checkout and SDK reads denied. The Metal run additionally omits shader sources and retires three gated mesh frames. Both live backends passed 60-frame startup, normal shutdown, native dependency closure and signature verification. |
| Source fidelity | PASS. All 15 embedded PNGs are the pinned original bytes. The cooked RGBA8 pixels and dimensions match an independent Pillow decode, including lens image alpha. The faithful GLB remains rejected at the transmission gate. |
| Production scene and absolute visual judgment | The full-resolution texture change was exercised in a scratch Pavilion, with matched Metal/OpenGL captures. The existing showcase still uses its published assets. Full-tour visual review and the transmissive visor remain open. |
| Windows, Linux and Intel GPU | NOT RUN. |

The full-resolution preview retains 204 MiB of decoded images at import.
On the Apple M4, Release imported it in 3.42 s with 391.4 MiB maximum resident
size. The 12 referenced full-resolution textures use approximately 256 MiB
of logical RGBA8 mips, up from approximately 64 MiB. Peak Metal tracked
frame bytes rose by 193.5 MiB, with identical attachment allocation peaks.
Offscreen 1080p Metal GPU medians for the polished scene's Exhibit and Helmet
windows moved from 37.93 and 44.67 ms to 40.05 and 44.93 ms. Apple OpenGL
measured 48.07 and 45.13 ms versus 48.28 and 45.17 ms. OpenGL measurements
are the fixture's synchronized elapsed times. Both Metal arms used 120
completed submissions and retired with zero errors and no live generations.
These measurements compare 1K JPEG source content with the original-resolution
PNG set. Resolution and encoding both contribute to the difference.
[Source hashes, samplers and native timings](evidence/MaterialImport_v1/flight-helmet.json)
[Matched 1080p portrait crop, production on the left](evidence/MaterialImport_v1/helmet-texture-comparison.jpg)

Run the source, schema and native CPU tests independently of the graphics suite.

```sh
python3 scripts/hazel.py build --config Release --tests \
  --target HazelProject --target SpriteAssetAudit --target MigrationSceneFoundationSmoke
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
```

For the FP32 GPU case, cook [the offline fixture](../../tests/fixtures/gltf/NOTICE.md)
to `Imported/EmissiveStrengthTest` in a scratch project and set
`HAZEL_IMPORT_EMISSIVE_PROJECT` to its descriptor. Run `--renderer3d-parity`
through `MetalRenderer2DQuadSmoke` or `MigrationRenderer2DSmoke`, using the
respective backend's ordinary resource environment. The unchanged frozen
lighting runs are invoked without that variable.

## Checkpoint 1.2 — Secondary UVs and texture transforms

Each of the five core texture bindings preserves its effective coordinate set
and its own signed scale, rotation and offset. The importer admits required
and optional `KHR_texture_transform` and supports material bindings to UV0
or UV1. It rejects a binding if the selected channel is absent on a referenced
primitive. Coordinates, samplers and image identity remain independently
editable and serialize through the existing material document history.

Geometry v2 appends UV1 to the v1 vertex record and labels the chart used for
tangents per primitive. Material v3 adds coordinates per binding. Existing
geometry and materials with default coordinates still use the original
versions. The GPU vertex stream grows from 64 to 72 bytes. The forward material
constants grow from 80 to 240 bytes, with a 112-byte coverage shader prefix.
Forward shading, shadow/depth and motion use one affine convention for alpha
coverage and picking. The forward shader evaluates the transformed UV gradients
before discard and uses them for mapped roles. The normal path uses the cooked
Mikk chart when compatible and a derivative-based frame for rotated, reflected
or alternate charts, with a fallback for degenerate gradients.

The first native presentation of the original Khronos arrow fixture exposed
an inverted rotation. Hazel now follows the convention used by the fixture
and the Khronos clarification. A positive quarter-turn maps `(u, v)` to
`(v, -u)` before the offset. Native regressions independently check sampled
texels, normal direction, mirrored addressing and the alpha silhouette.
[Khronos rotation clarification](https://github.com/KhronosGroup/glTF/issues/1563)
[Offline fixture provenance and licenses](../../tests/fixtures/gltf/NOTICE.md)

| Gate | Result |
| --- | --- |
| Import, archive closure and editor document | PASS in Apple Silicon Debug and Release. The Khronos transform fixture preserves its six authored transforms. The MultiUVTest mesh preserves its independent base and emission charts. The original MultiUVTest GLB stops at its embedded camera. The mesh-only qualification derivative removes the camera definitions and node bindings, leaving the mesh and texture bytes intact. Tests cover required UV overrides, signed scale, material Save/Undo/Redo, and existing native codecs. |
| Native VAO/Metal ABI, sampler and coverage | PASS on both Apple APIs in Debug and Release. The analytic texel, mirrored-repeat, transformed minification and tangent-frame checks pass. Forward, depth, picking and motion agree on the fixture's alpha silhouette. The maintained Metal suite also retires three pending mesh/material versions. |
| Frozen default-material regression | PASS. Both native backends pass 135 captures in Debug and Release with zero picking differences. All 135 Release captures on each backend match the previous Release binary byte for byte when both runs use the same committed snapshot. |
| Source-free packaged runtime | PASS. Both backends render the relocated native fixture with identical 960×540 captures. The Metal archive probe has no shader sources. Both live Nutella backends pass 60 frames and guarded normal shutdown with checkout and SDK reads denied. |
| Windows, Linux and Intel GPU | NOT RUN. |

The 1080p five-window Pavilion portrait comparison is byte-identical per
backend. Median frame times moved by +0.91 to +1.59 ms on Metal and by −0.28 to
+0.78 ms on Apple OpenGL across these runs. Metal peak tracked frame memory
increased by 610,560 bytes, with identical 548,823,552-byte attachment peaks.
All 120 Metal submissions completed with zero backend errors or pending bytes.
Metal forward-pass medians increased by 0.67 to 1.24 ms. These figures compare
separate runs on the same M4. OpenGL values are synchronized elapsed times.
The visual review covers the Khronos fixture and the matched Pavilion portrait.
Full-tour temporal research remains deferred.
[Archived Khronos UV and transform capture](evidence/MaterialUV_v1/khronos-uv-samples.jpg)
[Native parity, package and Pavilion measurements](evidence/MaterialUV_v1/qualification.json)

Run `scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke`
and its Debug equivalent. Run `scripts/macos/metal_m4.py` against the prepared
ordinary resource directory and set `HAZEL_RENDERING_REFERENCE_PROJECT` to
a committed snapshot of the rendering reference project. The native
coordinate oracle runs before the 135 parity captures.

## Checkpoint 2.1 — Dielectric index of refraction

The GLB semantic pass admits `KHR_materials_ior` on lit materials, including
required declarations. The scalar defaults to 1.5. Hazel supports zero for
the glTF constant-Fresnel compatibility mode and finite IOR in [1, 1000000].
The native writer preserves version 1 bytes for default materials and writes
version 2 with `IndexOfRefraction` for nondefault values. Hazelnut exposes the
scalar and constant-Fresnel mode through the normal material history path.

`Renderer3D` computes the normal-incidence dielectric reflectance from IOR in
FP64 and uploads the resulting FP32 value. The forward pass evaluates the same
mixed dielectric/conductor Fresnel for each light, both IBL paths and the
single-scatter weight used by SSR. Zero maps to unit dielectric Fresnel across
all angles. The existing Schlick, GGX and Kulla–Conty model supplies the angular
and multiscatter terms. The checked std140 forward block grows by 16 bytes and
reuses the existing bindings, render passes and shader variant. The depth and
motion shaders consume the original prefix.
The compiled Metal package is generated from the production GLSL.

The source control is Khronos `IORTestGrid.glb` at revision
`4995a638c96dbc94376d3d6164e70fee3ac7f7a2`, SHA-256
`863cf24d0e48892ec830a7c712e4eb8bf5c0fd6cc2ae2f34d213b216f0bd6c12`.
The original grid includes transmission, volume and specular. The qualification
derivative keeps the five `_Black_R0_M0_T0_S1` materials and their corresponding
meshes and nodes from the original BIN. It removes the zero-transmission,
inactive-volume and identity-specular records and requires IOR. Its cooked
values are 1.0, 1.33, 1.5, 1.76 and 2.42. The importer rejects the original
multi-extension file before publication.
[Khronos IOR grid and CC0 credit](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/IORTestGrid)

| Gate | Result |
| --- | --- |
| Producer, editor and native codecs | PASS in Apple Silicon Debug and Release. The original native files round-trip, future/malformed versions reject, and emissive strength and IOR survive material Save, Undo and Redo. Builds recorded no new first-party warnings in the changed files. |
| Direct FP64 and reciprocity | PASS on Metal 4 and Apple OpenGL 4.1. The 90 light/view, roughness and metalness cases give maximum RGB error `1.150e-5`. Swapping the view and illumination and removing the incident cosine gives maximum BRDF error `1.129e-7`. |
| Colored global IBL, local probe and white furnace | PASS on both APIs. Maximum RGB errors are `9.807e-8`, `1.133e-7` and `5.030e-8`, respectively. |
| Frozen default materials and native parity | PASS in Debug and Release. The 135 reference captures per API and configuration meet the original color, depth and picking limits. Compared with the prior Release runs, 135 Metal and 129 OpenGL files are byte-identical. The largest GL color difference is `0.0001221`, with zero depth and picking changes. |
| Packaging and native lifetime | PASS on both Apple APIs. Relocated signed Nutella loads the v2 source-free project, renders and shuts down normally from an unrelated working directory with the checkout and SDK denied. Supplemental archive probes render both IOR arms. Metal omits GLSL and MSL sources in those probes. The three-gated-frame test releases immutable mesh, material and attachment generations. |
| Visual comparison | The archived IOR sample uses the original opaque Khronos spheres under the frozen Photo environment. The pane on the left uses IOR 1.5 for all five spheres. The right pane uses authored IOR 2.42, 1.76, 1.5, 1.33 and 1.0 from top to bottom. The environment is Studio Small 09 by Sergej Majboroda, Poly Haven CC0. |
| Windows, Linux and Intel GPU | NOT RUN. |

[Matched archived Metal sample](evidence/MaterialIOR_v1/khronos-ior-comparison.jpg)

The five-window default-material Pavilion comparison used 1920×1080, six
warmups and 18 timed samples per window. Release Metal median differences
ranged from −0.98 to −0.65 ms and OpenGL synchronized elapsed medians from
+0.25 to +1.24 ms. Draw counts and Metal peak tracked frame and attachment
bytes matched. These are separate runs on the same M4. The Metal portrait
is byte-identical and the OpenGL portrait differs by one display code in
three pixels. The explicit IOR and default IOR paths use the same arithmetic
and bindings.
[Numeric, parity and timing results](evidence/MaterialIOR_v1/qualification.json)

Reproduce the frozen native gate with `scripts/macos/metal_m4.py --config
Release --resources <prepared-resource-root> --output <new-directory>` and
the same command for Debug. Point `HAZEL_RENDERING_REFERENCE_PROJECT` to the
immutable reference project used by the camera checkpoint. The IOR cases run
inside the maintained Renderer3D parity executable with the existing controls.
The historical CSM stress-parity and `IBLQuality_v2` limitations remain recorded
with their original gates.

## Checkpoint 2.2 — Dielectric specular factors

The producer preserves the `KHR_materials_specular` scalar weight and linear
RGB color multiplier, including color components above one. The semantic gate
accepts required declarations for factor-only materials and rejects either
specular texture before publication. Native version 4 material files carry
nondefault factors, with older written versions unchanged. Hazelnut exposes
the factors through its material document and history.

The shared forward lobe clamps the tinted IOR-derived dielectric F0 before
applying weight. F90 carries the weight. Both endpoints blend with conductor
Fresnel by metal fraction. These endpoints feed directional and local lights,
the existing Kulla–Conty term, global and local IBL, and the SSR
single-scattering replacement coefficient. The diffuse residual uses
nonnegative contributions and remains reciprocal. Materials with default
factors use the existing residual formulation. The forward material block
grows by 16 bytes. Coverage layouts, texture bindings and pass scheduling
stay compatible.

The source visual control is the Khronos `SpecularTest` fixture. The factor
derivative drops the three texture-only rows and retains all 20 original
factor material entries, sphere meshes and PNGs. It requires
`KHR_materials_specular` and retains the original white, yellow and HDR
ramps. The unmodified fixture remains available for a later full texture
qualification. [Source and attribution](../../tests/fixtures/gltf/NOTICE.md)

| Gate | Result |
| --- | --- |
| Import and material document | PASS in Apple Silicon Debug and Release. The importer checks all 20 source values, rejects textured and malformed cases before publication, and audits the cooked closure after removing the source GLBs. Native material Save, Undo, Redo and edit cancellation preserve v4 values. |
| Native direct and reciprocity | PASS on Metal 4 and Apple OpenGL 4.1. The 72 FP64 cases cover grazing views, extreme color, zero weight, IOR, metal fraction and roughness. Maximum RGB error is `1.104e-5`, with reciprocity error below `6.27e-8`. |
| Colored global IBL, local probe and white furnace | PASS on both backends. The weighted dielectric checks use the existing BRDF basis and an independent FP64 residual. White furnace total energy stays within one and weight zero produces a Lambertian surface. Maximum RGB error is below `9.0e-8`. |
| Frozen references and resource retirement | PASS in Debug and Release. All 135 default Release captures match the UV checkpoint byte for byte on each backend. The Metal run retires all 445 submissions without backend errors or pending resources. |
| Source-free archive and desktop | PASS on both Apple APIs. The relocated, signed product renders 60 frames and shuts down normally with the checkout and SDK denied. The Metal capture also omits GLSL and MSL. The 1280×720 archive renders differ by one display code in three pixels. |
| Linux, Windows and Intel GPU | NOT RUN. |

The Release performance stress arm applies weight 0.375 and linear color
`[0.25, 1, 4]` to all 32 lit Pavilion materials in a scratch project.
The matched default and stress arms retain the published geometry, camera
poses, attachments and draw counts. With six warmups and 18 timed frames per
window, Metal medians changed by −0.03 to +0.07 ms and Metal forward medians
by −0.02 to +0.03 ms. OpenGL synchronized elapsed medians changed by −0.77
to −0.10 ms. Both Metal arms had identical memory peaks. These differences
are from separate runs and do not establish a speedup.

The archived sample shows a black zero-weight sphere, grazing highlights on
black-tinted dielectric spheres, yellow normal-incidence highlights, and
the high reflectance of the largest HDR factor. The prepared lighting is
Studio Small 09 by Sergej Majboroda, Poly Haven CC0.
[Khronos factor rows rendered by Hazel](evidence/MaterialSpecular_v1/khronos-specular-factors.jpg)
[Native numeric results and performance](evidence/MaterialSpecular_v1/qualification.json)

## Checkpoint 2.3 — OpenGL probe texture units

The OpenGL forward shader now binds one cube-map array for the two local
cosine kernels. Each accepted image goes into the layer for its probe
and the mip matching its native resolution. Texels, face orientation and
hardware cube filtering are preserved. The array is cached by the two
accepted generation identities. The cache shares the existing 128 MiB
probe resource budget and OpenGL state restoration includes array bindings.
Metal still binds two individual cosine textures. Slots 9 and 15 are
available for the upcoming OpenGL specular maps.

An independent Apple OpenGL 4.1 prototype compared 20 face, seam and corner
directions from 16- and 4-texel cubemaps with the same inputs in the array.
The results match exactly. The integrated native oracle exercises overlapping
probes with different resolutions and a swap in slot assignments. Both native
backends pass the frozen 135-capture Debug and Release suite. All 135 Release
files per backend are byte-identical to the previous matched runs. Metal
retires all 448 submissions in each parity run. The packaged forward shader
passes its offline compile, ABI and identity checks.

In 1080p matched Pavilion sampling, whole-frame median differences range
from +0.00 to +0.13 ms on Metal and +0.19 to +0.63 ms on OpenGL. Peak
tracked Metal storage is unchanged. OpenGL same-resolution pairs use the
same logical backing as two individual cubes. Mismatched pairs allocate
additional layer and mip backing within the shared cache budget. The
standalone 16/4 prototype's conservative RGBA32F estimate is 64,512 bytes
for the array and 26,112 bytes for the independent sources. Native Windows
and Linux execution is untested for this change.

## Checkpoint 2.4 — Specular weight and color maps

The native GLB importer now implements both texture bindings in
`KHR_materials_specular`. The weight map contributes linear alpha and the
color map contributes sRGB-decoded RGB. Each multiplies its corresponding
material factor before the common dielectric energy calculation. Each image
has its own UV selection, transform, addressing, filter and mip chain. A
shared source image can be bound to both roles with different sampling.
Version 5 material files encode the new roles, and prior versions retain
their canonical representation. Hazelnut exposes each binding in the
Material panel. Coverage shaders still use only the base-color map.

OpenGL uses fragment texture units 9 and 15 for the new material maps.
Metal uses dynamic samplers 8 and 9. Its two former sampler users were
integer-coordinate texel loads, so the AO image and light tile data move
to samplerless texture indices 17 and 18. Native capability and reflection
checks distinguish the texture table from the dynamic sampler limit. The
forward block adds 64 bytes for the two coordinate transforms. Shader variants,
passes and attachments stay the same. Legacy materials skip both map fetches.

| Gate | Result |
| --- | --- |
| Khronos fixture and cooked closure | The unchanged SpecularTest imports all 20 qualified factors and the three original texture rows. A required-extension derivative retains both uses of a shared source image and its independent signed UV1 transform. Source-free closure and material document history are covered by the native CPU gate. |
| Native texture oracle | Point-sampled alpha and sRGB inputs with independent coordinates are compared with an FP64 BRDF. The ignored channels contain unrelated values. Maximum linear RGB error is under 0.000001 on both Apple backends. |
| Frozen rendering controls | PASS in Debug and Release on Metal 4 and Apple OpenGL 4.1. The 135 Release captures are byte-identical to checkpoint 2.3 on each backend. In both configurations Metal completes all 449 submissions with zero errors and pending bytes. |
| Relocated package | The signed Nutella product runs at least 60 frames on each backend with the checkout and SDK denied. The Metal offscreen package probe also runs without GLSL and MSL source. Native 1280×720 output differs by one display code in five pixels. |
| Linux, Windows and Intel GPU | NOT RUN. |

The 1080p Pavilion performance fixture binds both 2×2 maps to all 32 lit
materials in a scratch project. Across five tour windows, each with six
warmup frames and 18 measured frames, Metal forward medians increase by
0.09–0.13 ms. Whole-frame Metal median differences range from −0.65 to
+0.18 ms. OpenGL synchronized elapsed median differences range from −0.24
to +0.52 ms. The Metal attachment and allocator peaks match between arms.
Tracked peak frame residency grows by 512 bytes for the two small images.
That memory measurement is specific to the fixture's small maps.

Reproduce the CPU qualification with `scripts/hazel.py test --config Release
--suite cpu --only SceneFoundationSmoke` and repeat with Debug. Use
`scripts/macos/metal_m4.py` with the matching backend resources and the frozen
reference project used at checkpoint 2.3. Qualification of later layers
continues independently.

[Khronos SpecularTest rendered in the relocated archive](evidence/MaterialSpecularTextures_v1/khronos-specular-test.jpg)
[Native numerical, timing and residency results](evidence/MaterialSpecularTextures_v1/qualification.json)
[Specular extension](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_specular/README.md)
[Test asset and attribution](../../tests/fixtures/gltf/NOTICE.md)

## Checkpoint 2.5 — Clearcoat weight and roughness

Use a dielectric isotropic coat with fixed IOR 1.5. Give it its own normal
and roughness and reuse the GGX split-sum basis. The first vertical slice
supports coat weight and roughness without maps, and uses the unperturbed
surface normal for the coat. A mapped coat needs three independent texture
bindings and a tangent frame from its own chart. The importer must reject
coated materials whose maps the active implementation cannot preserve.

For direct lighting, define `R(mu)` as the coat's directional hemispherical
reflectance, including its single and multiple scattering. Multiply the
base by `(1 - weight*R(mu_view)) * (1 - weight*R(mu_light))` and add the
weighted coat BRDF. Both factors travel with the corresponding direction,
which preserves reciprocity. At each view angle the remaining base energy
is bounded by one minus the reflected coat energy. Use the outgoing
factor for emission and apply the same attenuation to the base reflection
weight and fallback radiance written for SSR.

Convolve the coat independently for global and local IBL. Approximate the
incoming base transmission by the cosine-weighted coat mean for diffuse
and multiscattering, and interpolate between the reflected base direction
and that mean for single scattering. This approximation needs FP64 and
photographic-environment comparisons. The coat keeps its IBL/probe
contribution while the existing SSR pass can replace only the represented
base lobe. No new pass, target or screen-space ray is needed in this slice.

The public reference models use cheaper angular attenuation and differ
on internal IOR treatment. An FP64 Lambertian furnace prototype compared
the view-only macro Fresnel complement with the integrated coat lobe. Its
maximum was 1.00095 over the tested roughness, view and coat weights.
Reciprocal directional attenuation yielded a maximum of 0.994875 for the
same cases. The 256-to-512 integration delta stayed below 8.0e-9. These
are model checks preceding native implementation.

The full mapped implementation needs an explicit binding budget.
Checkpoint 2.6 makes three dynamic samplers available on Metal. Evaluate
shared OpenGL specular cube and shadow atlas storage against the current
native resolutions and memory budgets. Preserve separate authored texture
filters, extents and transforms, including simultaneous coat and base
maps. Qualify proposed packing and bindings before admitting the maps.
An Apple OpenGL 4.1 prototype renders three depth regions directly into
one `DEPTH_COMPONENT32F` texture. All 5,120 GPU `texelFetch` comparisons
match independent depth targets, including boundaries. A separate layout
enumeration covers 359 legal combinations of current directional, point,
and spot extents. The largest selected side is 6,656 texels, and packed
rectangles can use up to 16 MiB more than separate targets. The engine
still needs a production layout, resource integration and shadow
regression qualification for this approach.
[Khronos clearcoat specification](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_clearcoat/README.md)
[Filament clear coat model](https://google.github.io/filament/main/filament.html#materialsystem/clearcoatmodel)

Native material version 6 stores coat weight and perceptual roughness. The
editor exposes both values and uses material document history. Files without
authored coat properties keep their canonical encodings. The unmodified
Khronos ClearCoatCarPaint imports with both required extensions. Its
transformed base normal retains the flake pattern under a smooth coat.
ClearCoatTest receives a diagnostic for its unsupported coat maps before
the importer publishes assets.

Metal uses one offline library and two forward pipeline specializations.
The draw packet selects its pipeline using the owned copy of its material
uniform. Unlit and uncoated materials reuse the disabled specialization.
OpenGL 4.1 uses the same GLSL and selects the coat with a uniform branch.
No additional material samplers are needed in this checkpoint.

The gallery uses the photographic Studio Small 09 environment, by Sergej
Majboroda under CC0. Left to right, it shows the textured paint, the
unchanged Khronos coated material, and the clearcoat reflection reference
on a black dielectric. The middle highlight preserves both the base
metallic texture and the sharp reflections of the outer layer.
[Native gallery](evidence/MaterialClearcoatFactors_v1/car-paint-layers.jpg)
[Khronos assets and attribution](../../tests/fixtures/gltf/NOTICE.md)

| Gate | Result |
| --- | --- |
| Cooking and authoring | PASS in Debug and Release. The official GLB retains its base normal and both coat factors. Native material Save, Undo and Redo preserve v6 factors alongside older specular bindings. |
| FP64 direct lighting | PASS on Metal 4 and Apple OpenGL 4.1. The 36 cases include grazing views and reversed light/view pairs. Maximum RGB error is 0.00000121 and maximum reciprocity error is 0.0000000203. |
| Furnace and reference radiance | PASS on both Apple backends. Maximum aggregate error in the coat and Lambertian substrate contributions is 0.0000237. The separate colored global and local probe comparison has maximum RGB error 0.000000259 and includes the diffuse-cube endpoint. |
| Frozen controls | PASS for 135 captures per backend in Debug and Release. The previous checkpoint comparison has 135 byte-exact Metal captures and 133 byte-exact OpenGL captures. The two OpenGL differences are a sub-`6e-8` FP32 direct-light difference and one pixel differing by one FP16 step. IDs and depth match in the two files. |
| Frame lifetime and product | Metal completes all 509 submissions per configuration with zero errors and pending bytes. Signed Nutella launches from a relocated archive on both backends, renders at least 60 frames and closes normally with the checkout and source SDK denied. The archive omits source GLBs and HDRIs. |
| Other GPUs and operating systems | NOT RUN. |

The Release performance fixture uses five 1080p Pavilion tour windows
with six warmups and 18 measured frames each. It disables SSR in each
scratch arm and leaves authored lighting, local probes, XeGTAO and regular
Metal TAA active. The baseline shader uses the same enlarged uniform
layout with no coat evaluation. The first dynamic version added
0.91–1.78 ms to the Metal forward pass on uncoated content. The specialized
version changes the forward medians by −0.09 to +0.22 ms in the same
uncoated comparison. Setting coat weight 0.65 and roughness 0.22 across
the scratch project's 40 lit material definitions raises Metal forward
medians by 3.36–8.45 ms and whole-frame GPU medians by 3.67–8.08 ms against
the disabled arm. Metal frame, attachment and allocator storage match in
all three arms. OpenGL whole-frame medians change by +0.31–2.43 ms for the
disabled arm against baseline and +0.32–3.05 ms for enabled against disabled.
The separated runs include ordinary timing variation.

Reproduce the import and material history gates with `scripts/hazel.py test
--config Release --suite cpu --only SceneFoundationSmoke` and repeat for
Debug. The native cases run in `scripts/macos/metal_m4.py` using the prepared
shader resources and the frozen RenderingReference project.
[Native numerical, timing and residency results](evidence/MaterialClearcoatFactors_v1/qualification.json)

## Checkpoint 2.6 — Metal shadow texture bindings

Forward PBR fetches directional, spot and point shadow depths as integer
texel coordinates. Metal now declares those textures without samplers at
texture indices 19–21. The frame argument table owns the texture bindings
for the accepted shadow attachments or their existing fallbacks. Indices
10–12 are available for material samplers and textures. OpenGL still binds
its three depth atlases individually.

The offline SPIR-V and Metal reflection checks validate the three textures
and their samplerless bindings. Debug and Release combined-shadow runs
retain all 13 Metal and nine OpenGL captures byte for byte against the
previous checkpoint on the respective backend. The moving camera,
light and caster cases pass, including the Metal 3200×1800 case with
Ultra shadows, XeGTAO and TAA. All 135 Release rendering controls per
backend are byte-identical. Metal completes all 509 Release submissions
and all 16 submissions in each combined run with no errors or pending
bytes.

In eight combined-shadow timing groups at 1280 and 1920 pixels wide,
five warmups precede 15 samples at each of four directional resolutions.
The largest candidate median forward increase was 0.018 ms. The timing
comparison uses the saved Debug baseline binary and the Release candidate
with separately captured GPU timestamps, so the evidence does not
establish a speedup. Peak frame and attachment residency match in the
combined capture workload.

The signed relocated archive passes offscreen on Metal and OpenGL with
the checkout and SDK denied. The Metal probe also omits GLSL and MSL.
Its 1280×720 gallery capture differs from OpenGL in two pixels by one
display code. The native desktop rerun was blocked by the locked console.
The desktop pass for the clearcoat factors remains recorded at checkpoint
2.5. The historical CSM stress-parity and `IBLQuality_v2` records retain
their original results.
[Exact capture counts, timing groups and residency results](evidence/MetalShadowInputs_v1/qualification.json)

## Mapped clearcoat and OpenGL binding design

The OpenGL forward program uses all 16 fragment texture units. Keep independent
material image objects and native samplers. Use a view-owned depth texture for
directional, spot and point shadows on OpenGL. Clear it once, render the existing
tiles at allocated integer origins, and apply those origins after each PCF tap
is clamped to its own tile. Metal retains its three samplerless depth textures
and command-buffer lifetime. Store global and local cosine cubes in an OpenGL
cube array, with each source at the mip corresponding to its native resolution.
Use accepted lighting generations in the array cache key. These changes free
three units without adding texture reads or resampling any source data.

Packing authored material maps together would couple dimensions, addressing,
filters or mip footprints. An extra lighting pass would need additional surface
and energy transport data and could not independently reconstruct the existing
SSR fallback. Consolidating read-only lighting resources keeps the current
forward, probe capture and SSR contracts. Further material layers will need a
new binding-budget decision. Metal retains the disabled-coat specialization.

Material v7 adds three linear slots and an independent coat normal scale.
Files using earlier properties keep their existing encodings. Clearcoat uses
its own normal before direct and probe integration. The existing SSR ray still
represents the base lobe through the coat. Coverage and picking keep their
existing material-alpha source. Reverting the binding change requires restoring
the old forward shaders and disabling map admission together.

Adoption gates are combined shadows against the separate-target captures,
including legal atlas dimensions and changes in view size or shadow resolution,
matching IBL and probe controls, and authored clearcoat controls against the
Khronos maps and FP64 factor and normal cases. Compare warmed GPU timings and
allocated bytes in matched mapped and uncoated scenes. The shadow atlas saves
two bindings and can allocate up to 16 MiB of padding in the existing layout
enumeration. The cosine array adds storage at up to three source-grid layers
and retains the existing cache bound. Check both signed relocated products,
including source-free Metal shader artifacts, before marking the checkpoint
qualified.

### Mapped clearcoat qualification

Native v7 materials serialize three independent clearcoat slots and the coat
normal scale. Linear red multiplies weight, green multiplies perceptual
roughness, and RGB supplies the separate tangent normal. An absent weight or
roughness map contributes one. An absent coat normal uses the unperturbed
authored surface even when the base has a normal map. The sampled coat
changes the directional attenuation, emission transmission, and base
reflection weight consistently. SSR uses its existing base-lobe ray.

The [Materials Annex](../../examples/RenderingShowcase/README.md#materials-annex)
includes the unmodified Clear Coat Car Paint and Clearcoat Wicker sources.
The wicker source exercises independent base and coat normal inputs. The
ClearCoatTest source has a separate alpha-blended comparison material.
Hazel rejects the original at the blend gate. The maintained test derives
a packaged diagnostic through a single change to that control's coverage
mode and declares clearcoat required. All four mapped cases retain their
original extension inputs and texture bytes.

The [Clearcoat Diagnostic project](../../examples/RenderingShowcase/RenderingShowcase-ClearcoatDiagnostic.hproj)
ships the cooked comparison grid for offline inspection. At 1920×1080,
the two native backends differ by one 8-bit display code in only five
channels. The middle column shows the partial weight map, the roughness
stripes, and separate or shared normal maps under the same studio lighting.
Both offscreen renderers reproduced the diagnostic from the signed Nutella
archive with the original asset sources, checkout and SDK reads absent.
[Matched native diagnostic capture](../../examples/RenderingShowcase/evidence/material-annex/04-clearcoat-diagnostic.jpg)

| Gate | Result |
| --- | --- |
| Import, native documents and authoring history | PASS in Debug and Release. Schema v1–v6 remain readable. The v7 map bindings and normal scale survive Save, Undo and Redo. The source-free native asset audit passes. |
| Khronos glTF Validator | Zero errors for ClearCoatCarPaint, ClearcoatWicker, ClearCoatTest and the mask derivative. The two Eric Chadwick samples each report one warning. |
| Native mapped-coat FP64 oracle | PASS on Metal 4 and OpenGL 4.1 in Debug and Release. Simultaneous specular inputs, independent R/G channels, zero-weight texels, mirrored and rotated UV1, and negative coat normal scale were exercised. The maximum RGB-vector errors were 3.24e-8 and 3.13e-8 respectively. |
| Forward controls and lighting | PASS. All 135 frozen Release Metal frames match byte for byte. 129 OpenGL frames match byte for byte. Five differ in FP32 direct inspection by at most 9.54e-7 and one displayed frame differs by one FP16 step. Depth and IDs match. Existing independent direct, global/local IBL and furnace oracles pass. |
| Shared shadow storage | PASS on Apple OpenGL 4.1. Nine combined-shadow controls keep the original depth and IDs with maximum RGB difference 3.63e-5. The runtime exercises enablement, moving lights and casters, and a 1080p resize with 2048-resolution cascades followed by return to the original size and image. All 13 Metal shadow captures are byte-exact. The independent spot and point projection, seam, alpha-mask and motion suites pass on both backends. |
| Lifetime | PASS for the offscreen native suite. Metal retired all 510 submissions and three gated mesh/material frames with zero errors and zero pending bytes. |
| Source-isolated relocation | PASS for both offscreen Annex renderers. Signed Hazelnut and Nutella bundles passed archive verification. The relocated Nutella resource layout ran three camera views per backend with original project sources, checkout and SDK reads absent. Metal also omitted shader sources. |
| Native desktop and owner acceptance | BLOCKED for native desktop interaction and presented timings because the Apple console was locked. Live Inspector interaction, actual desktop application launches and owner visual review remain open. |
| Windows, Linux and other GPUs | NOT RUN. |

The 1080p ordinary-material comparison ran five Pavilion windows, six warmups
and 18 measured frames per window. Against the available Debug `545ab99`
host, Metal's median forward times changed by +0.08 to +0.86 ms. The first
OpenGL run had one +10.16 ms outlier. An isolated repeat measured +0.08 to
+1.24 ms across all five windows. The historical host comparison also
includes the OpenGL lighting binding change. These are GPU measurements
from offscreen fixtures.

The 1080p Release Annex comparison isolates the authored wicker coat normal
map by removing that one map in the control. Metal forward medians changed
by −0.05 to +0.06 ms. OpenGL whole-frame medians changed by +0.09 to +0.43 ms.
Metal peak tracked frame storage grew by 1,425,408 bytes with no change in
attachment or allocator peaks. These timings cover the wicker scene with its
normal map. Per-feature map costs for the diagnostic grid remain open.

The tracked ForwardPBR artifact was built separately from the scoped shared
GLSL. The canonical artifact passed all 135 Release forward cases and the
spot and point shadow suites. The combined resize, benchmark and relocation
work used the coexisting worktree shaders with the same material bindings.
The original assets and frozen references retain their recorded digests.

```sh
python3 scripts/hazel.py build --config Release --tests --target HazelProject \
  --target SpriteAssetAudit --target MigrationSceneFoundationSmoke \
  --target MetalRenderer2DQuadSmoke --target MigrationRenderer2DSmoke
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
python3 scripts/macos/metal_m4.py --config Release --resources Hazel/Resources \
  --output build/clearcoat-map-forward
python3 scripts/macos/combined_shadows.py --config Release --resources Hazel/Resources \
  --output build/clearcoat-map-shadows
```

Repeat with Debug and fresh output directories. The [machine-readable
evidence](evidence/MaterialClearcoatMaps_v1/qualification.json) records the
camera groups, archive readbacks, capture differences, and shader identities.

## Compressed material textures

The static producer validates KTX2 transfer metadata against each material
slot before publishing. BC7 and RGBA8 use the same material bindings and
channel interpretation. Base color and emissive use sRGB views. Alpha and
normal, coat normal, anisotropy and packed scalar channels remain linear.
A shared image and transfer view can have independent sampler bindings.
See the [cooked texture architecture and evidence](production-texture-pipeline.md).
