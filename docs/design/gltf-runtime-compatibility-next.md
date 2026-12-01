# Next glTF runtime and asset compatibility milestones

The material model now has layered sheen, thin-film iridescence and diffuse
transmission in the static glTF path. Keep those material controls and the
frozen exhibition comparisons running as the asset pipeline expands.

1. **KTX2 and BasisU.** Add bounded decoder admission and preserve supplied
   mips, transfer function, alpha and per-slot sampler semantics through
   cooking. Carry encoding and compatible texture format choices independently
   from material shader keys. Qualify a fallback for devices without the
   selected native format and verify identical archive dependency closure.
2. **meshopt and Draco.** Decode at the producer boundary before the existing
   accessor validation and mesh preparation. Keep deterministic geometry,
   slot identity, index bounds, quantization and tangent handedness tests.
   Test malformed compressed input and source-free loading of native cooked
   geometry with no decoder dependency in Nutella.
3. **GPU instancing.** Model instance transforms and identity in the shared
   scene submission. Reuse geometry and material resources, cull instances
   and preserve selection IDs, previous transforms, shadow submission and
   mirrored handedness on Metal and OpenGL.
4. **Animation, skinning and morphs.** Establish reusable animation channels,
   interpolation and deterministic time first. Qualify CPU poses, joint
   weights and inverse bind transforms against portable Khronos samples.
   Add deformed positions and normals, bounds, motion vectors and picking
   before optimizing palettes or moving deformation onto the GPU.

Khronos emissive strength is already imported, editable and rendered within
Hazel's native [0, 1000] range. The schema has no maximum. Expanding the
accepted range requires tests of scene-linear storage and exposure with very
bright emitters. The existing Khronos EmissiveStrengthTest remains the
regression control.

Khronos retroreflection is ratified and remains unimplemented. It can reuse
the compact material layout with one linear red weight map. Its Minimal
Retroreflective Microfacet model reflects the view direction about the surface
normal when evaluating the base lobe, including anisotropy and thin-film
Fresnel. The direct and indirect paths need a separate reciprocal reference,
including the optical and diffuse transmission exclusions. IBL needs the
retroreflected lobe direction and SSR needs explicit replacement semantics
for the ordinary lobe. A complete vertical slice can qualify independently
of the next asset decoders.

[glTF compatibility matrix](gltf-capabilities.md) ·
[Khronos retroreflection specification](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_retroreflection) ·
[Khronos emissive-strength schema](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_emissive_strength/schema/material.KHR_materials_emissive_strength.schema.json)
