# Advanced glTF materials

The production baseline is the polished Pavilion on `72216a9`. It uses ordinary
Metal TAA, full-rate XeGTAO and fixed-step SSR. The warmed native presentation,
camera, package and frozen lighting controls are recorded independently.
[Pavilion desktop qualification](pavilion-production-polish.md)
[Camera qualification](camera-system-qualification.md)
[Flight Helmet source audit](../../examples/RenderingShowcase/GLTF-AUDIT.md)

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

Existing material textures bind an image and sampler to one of five semantic
roles. Core import preserves 8-bit encoded channels and alpha at full decoded
resolution. Base and emission use sRGB RGB sampling with straight linear alpha.
Normal, metallic/roughness and occlusion use linear channels. GPU mip creation
belongs to the backend and samples the role-appropriate pixel format. Retain
this ownership as coordinates and material roles grow.

Add UV sets to cooked geometry and choose UV set, scale, rotation and offset
per texture binding. The effective coordinates are `offset + R * (scale * uv)`
in Hazel's top-left image convention. `KHR_texture_transform` can override the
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
draw with a small feature family. Avoid compiling every combination. Existing
OpenGL PBR uses 15 of the 16 texture units on the tested Apple driver. For the
two specular textures, compare color-correct texture packing when sampling
contracts match and a dedicated advanced variant that can rebind another input
under a declared tier. Preserve independent UVs and samplers. Bindless GPU-only
storage or a deferred G-buffer replacement would impose a new backend or
coverage contract before the material bottleneck is measured. Measure uniform
and texture bindings, direct evaluations, shader variants, pressure and IBL
fetches separately for default and enabled materials.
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
| Cooked archive and native resource retirement | PASS. The relocated product resource layout renders the original emissive fixture on both APIs with checkout and SDK reads denied. The Metal run additionally omits shader sources and retires three gated mesh frames. The live desktop launch of this specific export was blocked by the locked screen. |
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
