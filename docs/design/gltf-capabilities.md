# Hazel glTF 2.0 capabilities

Hazel accepts a glTF 2.0 static-mesh subset in .gltf and .glb and cooks it to native
meshes, materials, images and a prefab. Hazelnut and Nutella render those
assets on Metal 4 and OpenGL 4.1. The native materials are editable and
versioned. A cooked project can run without its authoring GLBs or HDRIs.

Unsupported optional and required extensions receive an explicit diagnostic.
The producer validates framing, ranges, memory limits, and supported semantics
before it publishes a generation.

## Core geometry, images and scenes

| Feature | Importer status | Native/runtime status | Scope and evidence |
| --- | --- | --- | --- |
| GLB 2.0 container and standalone .gltf | Supported for the static subset | Native cooked assets | GLB accepts a single BIN chunk and can reference additional local resources. |
| Local external and data-URI buffers/images | Supported with bounded local resolution | Source bundle used for authoring and reimport | Keep resources beside or below the source document. Portable percent-encoded paths and base64 data URIs are accepted within producer limits. |
| Static triangle lists, strips and fans | Supported | Supported as triangle lists | Indexed and unindexed. The producer expands strips and fans, skips zero-area triangles, and preserves visible winding and material slots. A primitive must retain drawable geometry. |
| Points and lines | Unsupported | Partial | The editor has separate line APIs. |
| Node hierarchy, TRS and matrices | Partial | Supported for signed TRS | Shared meshes and ordinary hierarchies. Shear and singular elements receive producer diagnostics. |
| Multiple scenes | Partial | One cooked scene per import | Uses the declared default or an explicit scene index. |
| Dense, interleaved and normalized accessors | Supported for static triangles | Cooked float vertices and indexed draws | Core float attributes, normalized unsigned UV/color, unsigned indices, and typed quantized attributes with the required extension. |
| Sparse accessors | Supported for static attributes and indices | Decoded into ordinary cooked streams | Sorted replacements over a dense or zero-initialized base. Khronos SimpleSparseAccessor and a synthetic zero/dense-base fixture. |
| Matrix accessors | Unsupported | Not applicable | Producer-side input gap. |
| Core metallic/roughness PBR | Supported for the static subset | Supported | Base and emission RGB decode as sRGB. Data maps and texture alpha stay linear. Metallic is B, roughness G and AO R. |
| PNG/JPEG and samplers | Supported for the static subset | RGBA8 cooking and native mips | Full decoded 8-bit dimensions and channel values survive cooking. Samplers keep independent filters and wrap. Authored compressed mip chains are unsupported. |
| UV0, UV1 and tangent frames | Supported | Supported | Per-slot chart and transform. Authored tangent signs survive cooking. MikkTSpace generates missing tangents where applicable. Higher UV sets receive a diagnostic. |
| Opaque, mask and double-sided coverage | Supported | Supported | Base factor, vertex alpha and texture alpha control masks across forward, depth, picking and motion. |
| Core alpha blend | Supported | Back-to-front source-over in linear HDR | Uses per-primitive bounds sorting, read-only opaque/optical depth, and nonzero-alpha picking. Editable in the Material panel. [Coverage model](alpha-coverage.md) |
| Cameras | Unsupported | Native camera authoring | The producer does not import glTF projections. |
| Core rigid transform clips | Authored static pose import | Playback deferred | The producer reports the static pose. Skins and morph targets still require deformation support. |
| Skinning and morph targets | Unsupported | Unsupported | No cooked skin, pose or morph representation for imported 3D meshes. |

## Extensions

| Extension | Importer and runtime | Scope and verification |
| --- | --- | --- |
| KHR_materials_unlit | Supported for static meshes | Base color, alpha and vertex color. |
| KHR_texture_transform | Supported for UV0/UV1 | Offset, rotation, signed scale and chart override. Khronos TextureTransformTest and MultiUVTest geometry. |
| KHR_materials_emissive_strength | Supported within the native range | Factor [0, 1000], separate from linear emission RGB. Khronos EmissiveStrengthTest. |
| KHR_materials_ior | Supported for lit materials | Compatibility value 0 and range [1, 1,000,000]. Direct, global/local IBL, base SSR and optical throughput/refraction as applicable. |
| KHR_materials_specular | Supported | Factor, color, A weight map and sRGB RGB color map. Tested simultaneously with mapped clearcoat. |
| KHR_materials_clearcoat | Supported for opaque/masked materials | R weight, G roughness, RGB tangent normal with scale and independent chart, filters and wraps. Direct, global/local IBL, shadows and probes. SSR replaces the transmitted base contribution. The coat lobe uses IBL and probes. |
| KHR_materials_anisotropy | Supported | Strength, rotation and a linear RGB map. Elliptical direct GGX, directional energy and approximate global/local IBL. Anisotropic base reflection uses IBL and probes for surfaces that would otherwise use isotropic SSR. [Design and evidence](anisotropic-materials.md) |
| KHR_materials_sheen | Supported within backend map budget | Imported and editable linear color and roughness, independent sRGB RGB and linear A textures, including UV transforms. Native material v14. Charlie direct lighting and approximate global/local IBL under clearcoat. Qualified on M4 Metal 4 and OpenGL 4.1 in Debug and Release. [Model and evidence](sheen-materials.md) |
| KHR_materials_iridescence | Supported within backend map budget | Imported and editable film weight, IOR and thickness endpoints. Independent linear R and G maps, each with UV transforms. Native material v15. Spectral Fresnel for direct lighting and split-sum global/local IBL. Qualified on M4 Metal 4 and OpenGL 4.1 in Debug and Release. [Model and evidence](iridescent-materials.md) |
| KHR_materials_transmission | Supported for opaque and masked materials | Factor and linear red map. Nearest thin optical interface over opaque HDR, including source-authored Pavilion Flight Helmet lenses. Editable in the Material panel. [Architecture and qualification](optical-transmission.md) |
| KHR_materials_volume | Supported with transmission, opaque or mask coverage | Mesh-space thickness, linear green map, world-space attenuation distance and linear RGB attenuation. Front-face projected slab model with one screen-space exit and environment fallback. Native Material panel. [Architecture and qualification](optical-transmission.md#volume-extension-design) |
| KHR_materials_dispersion | Supported with volume | `20 / Abbe` scalar, editable in the Material panel. Three screen-space slab rays for RGB with per-path absorption. [Dispersion model](optical-transmission.md#rgb-dispersion) |
| KHR_materials_diffuse_transmission | Supported for thin lit surfaces within the active backend resource budget | Linear A weight texture, sRGB color texture, independent UV/sampling, front/back diffuse partition, direct and global/local IBL. Editable in the Material panel and serialized as native v13. OpenGL uses factor-only diffuse transmission with a diagnostic when the full map stack exceeds its fragment limit. [Model and evidence](diffuse-transmission.md) |
| KHR_materials_retroreflection | Unsupported | Ratified. Native MRM reflection, independent energy/reference qualification and IBL/SSR integration are pending. |
| KHR_materials_scatter, archived KHR_materials_pbrSpecularGlossiness | Unsupported | No native material adapters. |
| KHR_materials_variants | Optional default-material fallback | The producer validates mappings and reports that it used the default materials. Variant selection and required variant assets are unsupported. |
| KHR_lights_punctual | Unsupported | Native directional, point and spot lights have separate photometric conventions. |
| KHR_mesh_quantization | Supported for static triangles | Bounded interleaved input, signed and unsigned position/UV conversions, normalized signed normals and tangents, and preserved node and texture transforms. Uses the existing cooked vertex format. |
| EXT_meshopt_compression | Implemented for static mesh input | Decodes v0 attributes, triangles and index sequences to ordinary native geometry. |
| KHR_meshopt_compression | Implemented for static mesh input against the Khronos release candidate | Also accepts v1 attribute coding and the COLOR filter. Required placeholder and optional resident core buffer paths share the bounded view decoder. |
| KHR_draco_mesh_compression | Unsupported | Producer-side decoding gap. |
| EXT_texture_webp | Supported for static 2D images | Local, embedded or base64 WebP. The producer cooks decoded RGBA8 and keeps per-slot transfer and sampler semantics. An optional unusable WebP source may use its core PNG/JPEG fallback with a diagnostic. |
| KHR_texture_basisu | Implemented for static 2D LDR textures | ETC1S BasisLZ and UASTC with or without Zstandard. Local, embedded and base64 resources. Portable cooked authored mips select BC7 on capable devices or RGBA8. Optional unusable sources may use a valid core fallback with a diagnostic. |
| MSFT_texture_dds | Unsupported | DDS producer admission remains outside the supported source formats. |
| EXT_mesh_gpu_instancing | Unsupported | Ordinary nodes can reference shared cooked geometry. |
| KHR_animation_pointer, KHR_node_visibility and other extensions outside the allowlist | Unsupported | See the official registry and the producer for the admission boundary. |

[Layered Exhibition qualification](layered-exhibition-qualification.md) and
[next runtime milestones](gltf-runtime-compatibility-next.md) describe the current
material evidence and the transition to broader asset compatibility.

Implementation ownership, qualification, and performance are recorded in the
[advanced material design record](advanced-materials.md). See the producer's
[semantic gate](../../tools/HazelImport/GLBSemantics.h),
[adapter](../../tools/HazelImport/GLB.cpp), and
[cooking](../../tools/HazelImport/Cooking.cpp). The [Pavilion source
audit](../../examples/RenderingShowcase/GLTF-AUDIT.md) records remaining asset
differences. The [Pavilion guide](../../examples/RenderingShowcase/README.md)
maps engine features to demonstrations.

[Khronos glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html) ·
[Khronos extension registry](https://github.com/KhronosGroup/glTF/blob/main/extensions/README.md)

## Static geometry interoperability qualification

The bounded GLB producer decodes each legal static quantized attribute into
the existing float vertex representation. It distinguishes normalized code
values from unnormalized coordinates and retains source node transforms and
per-slot texture transforms for dequantization. It projects quantized tangents
back onto the decoded normal plane and preserves the authored handedness sign.
Alignment checks apply to the extended formats. Quantization must be
declared required. Geometry v1/v2, runtime vertex layout, material and shader
interfaces stay compatible with earlier cooked assets.

The importer expands indexed and implicit triangle strips and fans into the
existing triangle-list representation. Strip parity controls winding, including
after repeated-index bridge triangles. The expanded position/index payload is
checked before allocation. Points and lines still have an explicit diagnostic.

- Debug and Release SceneFoundationSmoke pass. The interleaved validation
  fixture exercises unsigned-short positions, signed normalized byte UVs,
  normals and tangents, both indexed topologies, an implicit strip, required
  extension admission, buffer bounds and portable geometry round-trip.
- Khronos glTF Validator 2.0.0-dev.3.10 reports zero errors and zero warnings
  for the synthetic static fixture. Six informational items identify unused
  tangent and UV attributes.
- At 1280×720, Metal 4 and Apple OpenGL 4.1 Release each produced a
  byte-identical displayed image to a separate FLOAT/TRIANGLES export with
  mathematically equivalent geometry, frames and transforms. Both arms
  use the same cooked draw layout, shader path, vertex and index counts.
- No runtime time or memory increase is expected from the source encoding
  itself. The tested path expands strip/fan indices during cooking, and trading
  original strip index count for ordinary native triangle draws can increase
  the cooked index footprint relative to the source. No new draw or pass was
  introduced. Windows, Linux and alternate GPUs were not exercised.

```sh
python3 scripts/hazel.py build --config Release --tests --target HazelProject \
  --target SpriteAssetAudit --target MigrationSceneFoundationSmoke
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
```

[Khronos mesh quantization specification](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_mesh_quantization/README.md)

## Sparse accessor qualification

The producer validates the count, strictly increasing indices, packed
buffer views, alignment and ranges before decoding. An omitted base view
starts at zero. The decoder references the validated source spans and uses
the existing typed component conversion for each substituted element. It
avoids allocating a second dense source buffer. The cooked index and vertex
formats are unchanged.

- Debug and Release SceneFoundationSmoke pass for zero and dense bases,
  duplicate, descending and out-of-range override indices, a truncated
  value span, and the original malformed fixture in Import_v1.
- The maintained CLI test imports and audits Khronos SimpleSparseAccessor
  using the original data buffer embedded in a GLB. glTF Validator
  2.0.0-dev.3.10 reports zero errors, zero warnings, and one hint about
  the original base view's absent target.
- An independently expanded dense representation and the sparse source
  render byte-identically at 1280×720 on both Apple backends in Release.
  This verifies the cooked path without adding a sparse runtime input.

[Khronos sparse accessor specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#sparse-accessors)

[KTX2 and cooked texture architecture](production-texture-pipeline.md) records
transfer and channel validation, sampler and authored mip behavior, migration,
hardware coverage and evidence.
