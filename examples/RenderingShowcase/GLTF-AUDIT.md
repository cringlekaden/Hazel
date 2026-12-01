# Pavilion glTF fidelity audit

The main Pavilion uses imported architecture and the Flight Helmet.
The Materials Annex also uses the Khronos Clear Coat Car Paint and Clearcoat
Wicker sources. The helmet's [download ledger](Assets/Pavilion/asset-downloads.json) pins the
Khronos source to `4995a638`. I inspected both original JSON and the GLB JSON/BIN
chunks, and followed the compiled mesh slots into their native material files.
The authoring contract is [GLBSemantics.h](../../tools/HazelImport/GLBSemantics.h),
the adapter is [GLB.cpp](../../tools/HazelImport/GLB.cpp), and shading is owned
by [ForwardPBR.glsl](../../Hazel/Resources/shaders/ForwardPBR.glsl).
TinyGLTF's ability to decode a field does not confer admission or render support.

Ultra and High now use `Pavilion/FlightHelmetOriginal`. Its GLB contains all
15 pinned PNG payloads and the original six material objects. Independent RGBA8
decodes match all cooked textures at source resolution. The lenses retain
opaque coverage, optical transmission factor 1 and the original base, normal
and packed occlusion/roughness/metallic inputs. The earlier checks below
describe the retained bronze comparison generation and its development.
[Optical transmission qualification](../../docs/design/optical-transmission.md)

## Asset inventory

| Source | Geometry and hierarchy | Image, sampler and material mapping |
| --- | --- | --- |
| Original Flight Helmet | Six named roots, six indexed triangle meshes, identity node transforms. POSITION, NORMAL, TANGENT and TEXCOORD_0. No skins, morphs, animations, cameras or compression. `extensionsUsed` contains only `KHR_materials_transmission`. `extensionsRequired` is absent. | Six opaque materials. The hose is double-sided. Hose and stand share three textures. The four remaining sets each have base color, tangent-space normal and ORM (shared occlusion and metallic/roughness). One sampler uses linear magnification and trilinear minification, default repeat. Fifteen external PNGs, twelve 2048² and three 1024². The lens base image is RGBA. Transmission factor is 1 on the lens, with no dedicated transmission map. |
| Retained bronze comparison GLB | Six roots and original geometry attributes. Both extension arrays are absent. Native prefab adds a detached parent. Scene placement adds a metre-scale world transform. | Embedded 8-bit JPEG at 1024². Five textured materials retain UV0 semantics and sampler policy. The lens uses opaque metallic bronze with roughness .16 and metallic .82, without its original three maps. Native authored references retain twelve RGB PNGs. The GLB retains the three unused lens images. RGBA was converted to RGB at the conversion step. The original lens was opaque for alpha coverage, with transmission carried independently by the extension. |
| Pavilion architecture GLB | 21 indexed triangle mesh nodes, positioned in shared architectural coordinates except the local ring parts. POSITION, NORMAL, TEXCOORD_0. Hazel cooks Mikk tangents. No extension lists or deformation, cameras, animations or compression. | The GLB contains no images or explicit materials. The authoring script supplies native material overrides, photographs and generated signage by slot. The courtyard grass mask is a native alpha-cutout override. The title fascia repair resides in scene transforms and an extra native cube binding. |

The JPEG conversion is lossy even for normal and ORM maps. Comparing Pillow's
decoded JPEG to a Lanczos-resized original gave **0.98–2.37 RGB code values
of mean absolute error** across the twelve referenced images. Decoder rounding
can differ. This comparison measures conversion loss and does not compare full
shading outputs. Native RGB storage and bindings separate sRGB base color from
linear normal and ORM reads. The existing
[import qualification](../../docs/design/3d-import-stage2.md) documents
geometry and tangent, signed transform and image-channel tests.

## Capability matrix

“Rejects” means the native GLB semantic gate explicitly declines the input,
including an unsupported optional extension. “Native only” identifies an
engine feature with no current glTF translation.

| Feature | Present in Pavilion source? | Hazel importer | Runtime | Fidelity/loss | Priority |
| --- | --- | --- | --- | --- | --- |
| Core metallic/roughness, base, ORM, normal, emissive | Helmet base/ORM/normal | Admitted static subset, UV0 and UV1 | GGX, correlated visibility, multiscattering, diffuse/specular IBL | Original RGBA8 texels are preserved in the active Pavilion helmet | Maintain |
| Color, alpha, mip/wrap | Helmet RGB maps and one RGBA lens map | Embedded PNG/JPEG. Opaque and mask, repeat/clamp/mirror | Slot-specific linear/sRGB sampling and mip generation | Opaque ignores texture alpha for coverage. Mask uses base color factor, vertex color and sampled alpha | Maintain |
| Tangents and geometry | Helmet supplied, architecture missing | Preserved or generated with Mikk. Float/static and supported normalized attributes | Signed transforms, mirrored winding, tangent frames | Native representation, no deformation | Maintain |
| Node hierarchy and transforms | Independent source roots | Signed TRS and decomposable affine matrices | Native hierarchy | Detached root. Shear and singular inputs rejected | Maintain |
| Double-sided and alpha mask | Hose double-sided. Grass native mask | Admitted for core materials | Raster, masked depth/shadows and picking | Retained | Maintain |
| Alpha blend | Clearcoat alpha coverage diagnostic | Admitted | Sorted scene-linear source-over with read-only depth | Primitive-level sorting and nonzero-alpha picking | Maintain |
| `KHR_materials_unlit` | Absent | Admitted | Unlit material | Core static support | Maintain |
| `KHR_materials_emissive_strength` | Absent | Admits the native range [0, 1000], including required declarations | Scene-linear factor and emissive texture multiplication | Qualified with the official five-gain fixture on Metal 4 and OpenGL 4.1 | Maintained |
| `KHR_texture_transform`, UV0 and UV1 | Absent | Admits per-slot UV choice and affine transforms | Forward, shadow/depth and motion use the transformed coordinates. Normal maps use the matching tangent frame. | Static GLB supports two UV sets | Maintained |
| UV2 and higher | Absent | Rejects | Two native channels | Additional authored charts need a wider geometry and shader contract | P1 |
| `KHR_materials_variants` | Absent | Rejects | Native slot replacements, no named glTF switch set | Variant identity and mappings unavailable | P1 |
| `KHR_lights_punctual` | Absent | Rejects | Native directional, point and spot lights | Need glTF units/range/intensity mapping | P1 |
| Embedded cameras | Absent | Rejects | Perspective/orthographic and physical camera | Projection and hierarchy need adapter | P1 |
| `KHR_materials_ior` | Absent | Admits lit GLBs with IOR 0 or [1, 1000000] | Native per-material dielectric Fresnel in direct, global/local IBL and SSR weighting | Qualified against opaque Khronos grid cases and independent FP64 oracles | Maintained |
| `KHR_materials_specular` | Absent | Scalar weight, linear RGB multiplier, linear alpha weight map and sRGB RGB color map, with independent sampler/UV state | Weighted dielectric Fresnel in direct light, global/local IBL and SSR weighting | Original Khronos SpecularTest imports with all three textured rows | Maintained |
| `KHR_materials_transmission` | Flight Helmet visor and Annex glass | Factor and linear red map | Thin transmission over opaque HDR | One visible optical interface per pixel | Maintain |
| `KHR_materials_volume` | Barn Lamp glass and Annex diagnostics | Thickness, map, attenuation color and distance | Projected exit, RGB absorption and environment fallback | Authored slab thickness bounds the screen-space approximation | Maintain |
| `KHR_materials_clearcoat` | Materials Annex | Admits weight, roughness and independent normal maps with their own sampler and UV state | Independent clearcoat GGX lobe and base attenuation in direct and image-based lighting | ClearCoatCarPaint and ClearcoatWicker are unchanged sources. The ClearCoatTest comparison derivative uses a mask for its separate blend control. | Maintained |
| `KHR_materials_anisotropy` | Barn Lamp and Khronos diagnostics | Strength, radians and independent linear RGB direction/strength map | Elliptical direct GGX, global and local probe IBL | All 11 texture decodes match original texels across the three GLBs | Maintain |
| `KHR_materials_sheen` | Absent | Rejects | No Charlie fabric lobe | Fabric receives core roughness only | P3 |
| `KHR_materials_iridescence` | Absent | Rejects | No thin-film Fresnel | No angle-dependent interference color | P3 |
| `KHR_texture_basisu` | Absent in selected source | Rejects | No KTX2 transcode path in native project loader | Upstream alternate helmet is a separate asset | P1 |
| `KHR_draco_mesh_compression` | Absent | Rejects | Uses cooked geometry | Producer decoder gap | P1, after corpus |
| `EXT_meshopt_compression` | Absent | Rejects | Uses cooked geometry | Producer decoder gap | P1, after corpus |
| Animation, skinning, morphs | Absent | Rejects | Runtime transforms and sprite animation exist. No imported 3D clips, skin palettes or morph buffers | Rigid motion supported. No deformation or historical deformed vertices | Separate milestone |

## Historical implementation sequence

1. **Translation gaps.** Add emissive strength first, using the native scalar
   to retain scene-linear ratios through the HDR and bloom passes. Validate
   absent/present defaults, texture multiplication, invalid ranges, archive
   survival and parity with equivalent authored material. Test
   [EmissiveStrengthTest](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/EmissiveStrengthTest).
   Aim for identical runtime GPU cost because the native multiplier is already
   part of material submission.
2. **Asset inputs.** Version texture bindings for UV set and affine transforms,
   including correct derivatives and tangent basis for transformed normals.
   Test TextureTransformTest and MultiUVTest with CPU UV probes, mirrored charts
   and equivalent rasterized references. Separate named variants and camera/light
   translation from this shader change. Verify punctual photometric units and
   spotlight half-angles before mapping them to Hazel's relative calibration.
   Keep Draco and meshopt decode in the producer with allocation limits,
   malformed corpora, cancellation and native digest equivalence. Qualify
   BasisU separately with linear/sRGB target format selection, normal errors,
   mip isolation and measured transcode, upload and residency.
3. **Dielectric foundation and layering.** Introduce IOR/specular without
   changing default F0 or frozen GGX/Kulla–Conty references. Test FP64 Fresnel,
   reciprocity, smooth/grazing limits and white-furnace energy for direct, global
   and local IBL. Clearcoat then needs Fresnel attenuation of the base, an
   independent coat normal/roughness, and reflection handling for two lobes.
   Benchmark added BRDF evaluations, map traffic and IBL fetches by feature
   and with disabled materials. Use Khronos IORTest and ClearcoatNormalTest.
4. **Thin transmission for the helmet.** Model reflection plus transmission,
   use Snell and dielectric Fresnel with total internal reflection, and
   explicitly own a pre-transmission scene color/depth source and off-screen
   fallback. Validate sorted coverage, picking, shadows, SSR coexistence,
   TAA/motion and probe capture contracts. Test TransmissionTest before
   adding volume thickness and Beer–Lambert attenuation with VolumeTest.
   Profile full-resolution copies/resolve, extra samples and overlapping
   layers at 1080p/4K. Keep alpha blend as a separately qualified coverage
   model with ordering, HDR composition and explicit depth rules.
5. **Further BSDFs and deformation.** Anisotropy needs energy-aware elliptical
   GGX, stable tangent direction and an IBL approximation qualified against
   integrated angle sweeps. Sheen needs a fabric lobe with base attenuation.
   Iridescence needs thin-film Fresnel with verified wavelength/color
   integration. Each gets independent furnace, colored environment, shadow,
   motion and memory gates. For deformation, qualify authored-time
   interpolation, bounded sparse/layered data, normals and previous deformed
   positions across shadow, picking, TAA and shutter passes before expanding
   runtime support.

Filament's current published support includes core glTF and many of these
extensions, with separate material-system contracts for layering, anisotropy
and transmission. Its support list is implementation evidence for Filament's
own pipeline. Use feature-specific Khronos cases to qualify Hazel.
[Filament input support](https://github.com/google/filament/blob/main/README.md) ·
[Filament materials](https://google.github.io/filament/Materials.md.html) ·
[Khronos glTF specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html) ·
[Extension registry](https://github.com/KhronosGroup/glTF/blob/main/extensions/README.md)

See the [current importer and runtime capability matrix](../../docs/design/gltf-capabilities.md).

## Historical source-fidelity preparation checkpoint

`tools/prepare_flight_helmet.py` verifies the pinned Khronos asset ledger and
emits two study GLBs alongside the existing license. The faithful GLB embeds
all 15 original PNG payloads byte for byte at their original dimensions.
It keeps the original material JSON, including the visor's transmission.
The 1K opaque preview keeps the earlier sampling footprint and compatibility
finish. It retains the resized source texels as PNG, including the lens base
map's alpha channel. Both variants reproduced byte-identically with the
same source and Pillow version.

Hazel's GLB importer rejected the faithful dispatch at the transmission
extension gate, as expected. A full-resolution opaque preview also exceeded
the 64 MiB decoded image budget. The 1K preview fits the existing bound.
Reimport into the old folder rejected changed material semantics and
preserved existing authored materials. A fresh import accepted all 15
textures. The six scratch-scene mesh references were mapped by the import
manifest's source keys. Vertex/index and primitive data matched the
baseline after excluding import IDs and their dependent payload checksum.
Material fields, slot texture indices and sampler settings agreed after
normalizing the texture storage paths.

All 15 cooked RGBA images matched the independently resized source texels.
Opaque RGB source images gained only alpha 255 during cooking. The new
preview removes the previous JPEG error at that footprint. Metal 4
rendered five native motion clips with API and shader validation using
relocated resources. Apple OpenGL 4.1 completed a native Pavilion
benchmark with the new asset generation. This checkpoint establishes a
reproducible data-fidelity candidate. The published showcase and its frozen
controls use the previous asset generation. The faithful visor still
requires a qualified transmissive BSDF and runtime path.
[Image and geometry measurements](../../docs/design/evidence/PavilionSource_v1/flight-helmet.json)
[Khronos glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html)

From the repository root, use a Python environment with Pillow and supply the
files pinned by the download ledger. The destination is a new study folder.
The final command admits the texture preview into a separate staged project.

```sh
python3 examples/RenderingShowcase/tools/prepare_flight_helmet.py \
  build/pavilion/source /var/tmp/helmet-source-study
python3 examples/RenderingShowcase/tools/study.py stage \
  --output /var/tmp/helmet-preview-project
bin/Release-macos-arm64/HazelProject/HazelProject import-glb \
  /var/tmp/helmet-preview-project/RenderingShowcase.hproj \
  /var/tmp/helmet-source-study/FlightHelmet-opaque-preview.glb \
  Pavilion/FlightHelmetPreview
cp /var/tmp/helmet-source-study/LICENSE.md \
  /var/tmp/helmet-preview-project/Assets/Pavilion/FlightHelmetPreview/LICENSE.md
```

The current producer also accepts the full-resolution opaque preview. Pass
`--full-resolution-preview` to emit `FlightHelmet-opaque-full-resolution.glb`.
It preserves the original PNG payloads and 15 native RGBA8 images and uses the
same opaque compatibility finish as the 1K preview. The recorded comparison
measures the cost of restoring the opaque texture set.
[Material import qualification and matched crops](../../docs/design/advanced-materials.md)

## East wing source and cooked fidelity

| Asset | Source geometry | Imported material behavior | Hazel authoring |
| --- | --- | --- | --- |
| Car Concept | 101 nodes, 97 meshes and 213,347 indexed triangles. The modified GLB retains 213,139 triangles, including the cabin, dashboard, windshield, brakes and wheel geometry. | The pinned Carmine configuration uses clearcoat, emissive strength, optical transmission and per-slot texture transforms. Eleven retained PNGs match the cooked RGBA8 pixel for pixel. | The prepared GLB removes three trademark textures, removes 208 zero-area triangles, and fixes the car to the source Carmine assignment. Original Pearl and Graphite variants require iridescence and a variant switcher. The gallery applies separate paint, rim and tinted glazing overrides. |
| Glass Vase with Flowers | 4 nodes, 3 meshes and 10,218 triangles across both source variants, with instanced flowers. | Optical transmission, absorption, mask coverage on flowers and the source alpha-blend comparison. All four source images retain their dimensions and alpha. | The showcase displays the source transmission vase and one flower arrangement. |
| Diffuse Transmission Teacup | 2 nodes, 2 meshes and 28,184 indexed triangles. | Authored diffuse transmission reads the alpha channel of each ceramic map. The six images retain their dimensions and alpha. | The backlit comparison places the source cup and an opaque copy on the same plinth. |

The independent image audit decoded embedded PNG and JPEG payloads against
native TGA maps. The PNGs match exactly. Comparison between Pillow's
JPEG decoder and the producer found rounding differences in RGB on the
vase and teacup. The retained source payloads are byte-identical to the
upstream downloads. The exhibit project does not depend on them at runtime.
[Evidence](../../docs/design/evidence/Exhibitions_v1/assets.json) ·
[Attribution](NOTICE-Pavilion.md#automotive-gallery-and-east-wing)

## Layered Materials Collection additions

Both objects were created by Eric Chadwick for Wayfair, LLC. They come from
glTF Sample Assets revision `e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea`.

| Exhibit | Source and redistribution | Pavilion import and evidence |
| --- | --- | --- |
| Mystere Mango Velvet | Sheen Chair model assets under CC0 1.0. Metadata and license documentation under CC BY 4.0. Marks excluded. [Pinned source and terms](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SheenChair) | The default Mango fabric and Brown wood assignments, 39,808 of 39,936 source triangles, and all five referenced original textures. The unshipped label accounts for 128 triangles. The preparation tool also removes alternate variants and their unused image data. The pavilion authors the transform and illumination. UV0/UV1, signed transform data and sheen factors are native. |
| Thin-film glass and metal | Iridescence Lamp under CC BY 4.0. [Pinned source and terms](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/IridescenceLamp) | Original GLB and all 18,866 triangles. Three original 2048 × 2048 images. Native IOR, transmission, volume and iridescence. The pavilion authors the pedestal, scale and oblique key light. |

Every retained embedded PNG matched the corresponding cooked TGA in all RGBA8
channels and dimensions. The cooked asset paths, source hashes and decoded image
comparisons are recorded in the [provenance report](../../docs/design/evidence/LayeredExhibition_v1/assets.json).
