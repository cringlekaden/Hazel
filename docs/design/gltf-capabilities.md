# Hazel glTF 2.0 capabilities

Hazel accepts an embedded GLB 2.0 static-mesh subset and cooks it to native
meshes, materials, images and a prefab. Hazelnut and Nutella render those
assets on Metal 4 and OpenGL 4.1. The native materials are editable and
versioned. A cooked project can run without its authoring GLBs or HDRIs.

Unsupported optional and required extensions receive an explicit diagnostic.
The producer validates framing, ranges, memory limits, and supported semantics
before it publishes a generation.

## Core geometry, images and scenes

| Feature | Importer status | Native/runtime status | Scope and evidence |
| --- | --- | --- | --- |
| GLB 2.0 container | Supported for one embedded buffer | Not applicable | Framing, ranges, counts, MIME and memory budgets are checked. |
| External and data-URI buffers/images, standalone .gltf | Unsupported | Not applicable | Export a self-contained GLB. |
| Static triangle lists | Supported | Supported | Indexed and unindexed, with stable native mesh and material slots. |
| Triangle strips, fans, points and lines | Unsupported | Partial | The importer accepts triangle lists. The editor has separate line APIs. |
| Node hierarchy, TRS and matrices | Partial | Supported for signed TRS | Shared meshes and ordinary hierarchies. Shear and singular elements receive producer diagnostics. |
| Multiple scenes | Partial | One cooked scene per import | Uses the declared default or an explicit scene index. |
| Dense, interleaved and normalized accessors | Partial | Cooked float vertices and indexed draws | FLOAT position/normal/tangent, unsigned normalized UV/color and unsigned indices. |
| Sparse and matrix accessors | Unsupported | Not applicable | Producer-side input gap. |
| Core metallic/roughness PBR | Supported for the static subset | Supported | Base and emission RGB decode as sRGB. Data maps and texture alpha stay linear. Metallic is B, roughness G and AO R. |
| PNG/JPEG and samplers | Partial | RGBA8 cooking and native mips | Full decoded 8-bit dimensions and channel values survive cooking. Samplers keep independent filters and wrap. Authored compressed mip chains are unsupported. |
| UV0, UV1 and tangent frames | Supported | Supported | Per-slot chart and transform. Authored tangent signs survive cooking. MikkTSpace generates missing tangents where applicable. Higher UV sets receive a diagnostic. |
| Opaque, mask and double-sided coverage | Supported | Supported | Base factor, vertex alpha and texture alpha control masks across forward, depth, picking and motion. |
| Core alpha blend | Unsupported | Unsupported for 3D materials | ClearCoatTest contains a separate blended comparison control. |
| Cameras and animation | Unsupported | Partial | Native perspective and orthographic cameras, physical optics and rigid transform motion have separate authoring paths. |
| Skinning and morph targets | Unsupported | Unsupported | No cooked skin, pose or morph representation for imported 3D meshes. |

## Extensions

| Extension | Importer and runtime | Scope and verification |
| --- | --- | --- |
| KHR_materials_unlit | Supported for static meshes | Base color, alpha and vertex color. |
| KHR_texture_transform | Supported for UV0/UV1 | Offset, rotation, signed scale and chart override. Khronos TextureTransformTest and MultiUVTest geometry. |
| KHR_materials_emissive_strength | Supported within the native range | Factor [0, 1000], separate from linear emission RGB. Khronos EmissiveStrengthTest. |
| KHR_materials_ior | Supported for opaque/masked dielectrics | Compatibility value 0 and range [1, 1,000,000]. Direct, global/local IBL and base SSR. |
| KHR_materials_specular | Supported | Factor, color, A weight map and sRGB RGB color map. Tested simultaneously with mapped clearcoat. |
| KHR_materials_clearcoat | Supported for opaque/masked materials | R weight, G roughness, RGB tangent normal with scale and independent chart, filters and wraps. Direct, global/local IBL, shadows and probes. SSR replaces the transmitted base contribution. The coat lobe uses IBL and probes. |
| KHR_materials_anisotropy, KHR_materials_sheen, KHR_materials_iridescence | Unsupported | The base distribution uses isotropic GGX. |
| KHR_materials_transmission, KHR_materials_volume, KHR_materials_dispersion, KHR_materials_diffuse_transmission | Unsupported | The Pavilion Flight Helmet visor still uses its opaque preview. |
| KHR_materials_retroreflection, KHR_materials_scatter, archived KHR_materials_pbrSpecularGlossiness | Unsupported | No native material adapters. |
| KHR_materials_variants | Unsupported | The engine supports native per-slot material overrides. |
| KHR_lights_punctual | Unsupported | Native directional, point and spot lights have separate photometric conventions. |
| KHR_mesh_quantization, KHR_draco_mesh_compression, KHR_meshopt_compression, EXT_meshopt_compression | Unsupported | Producer-side decoding gaps at the mapped-clearcoat checkpoint. |
| KHR_texture_basisu, EXT_texture_webp, MSFT_texture_dds | Unsupported | Producer decoding and source mip import are unavailable for these encodings. |
| EXT_mesh_gpu_instancing | Unsupported | Ordinary nodes can reference shared cooked geometry. |
| KHR_animation_pointer, KHR_node_visibility and other extensions outside the allowlist | Unsupported | See the official registry and the producer for the admission boundary. |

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
