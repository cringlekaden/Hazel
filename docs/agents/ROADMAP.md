# Hazel rendering roadmap

Build a maintainable C++ engine with convincing, stable real-time image formation and authoring. Filament is a long-term reference for material capability and engineering quality.

## Current branch capabilities

The shared Hazelnut/Nutella scene path includes static cooked GLB meshes, scene-linear forward PBR with GGX multiscattering, directional/point/spot lights and shadows, prepared global IBL, local static probes and fixed-step screen-space reflections with probe fallback. Metal 4 adds tiled light culling, XeGTAO and TAA. The OpenGL 4.1 tier evaluates the local light loop and supports the shared PBR, shadow, reflection and camera contracts where available. The physical camera has exposure, depth of field, motion blur, bloom, flare and dirt, grading/LUT and tonemapping paths.

Metal M1–M6 are historical checkpoints. Apple Silicon Automatic Metal qualification and its platform limits are in [metal-default-qualification.md](../design/metal-default-qualification.md). Consult [PROJECT.md](PROJECT.md) for the historical Windows gap. Later feature and regression records have their own evidence scope.

## Active production program

1. **Pavilion production polish.** Use authored geometry, lighting, photographic camera settings and measured drawable cadence to improve the 80-second tour. Retain ordinary Metal TAA and full-rate XeGTAO. The previous spatial and rendering investigations remain available as research controls. [Production record](../design/pavilion-production-polish.md) [Stage 1 investigations](../design/rendering-production-recovery.md)
2. **glTF and materials.** Native GLB supports emissive strength, dielectric IOR, textured specular and clearcoat, UV0/UV1 transforms and the Helmet's full-resolution opaque texture preview. The Materials Annex presents coated and uncoated airfoils, the original Khronos car paint and independently normal-mapped wicker. The visor depends on qualified transmission. [Materials implementation and qualification](../design/advanced-materials.md) [Importer and runtime matrix](../design/gltf-capabilities.md) [Pavilion asset audit](../../examples/RenderingShowcase/GLTF-AUDIT.md)

For the base M4 Pavilion, prefer a well-paced 30 FPS. A demanding Ultra
configuration can qualify at approximately 20–30 FPS with convincing
motion quality. Report physical output and internal resolution, p95/p99,
deadline misses and latency. Higher frame rates stay relevant to
optimized tiers and faster hardware. See the
[native performance audit](../design/pavilion-stage1c.md).

[RENDERING_PROGRAM.md](RENDERING_PROGRAM.md) describes implementation and evidence requirements. Each milestone has its own gates. The program requires owner-reviewed motion for final visual acceptance. Historical CSM parity and IBLQuality_v2 results retain their original verdicts.

## Future capabilities

Evaluate area lights, additional environment effects, compression, deformation and animation against real content needs. Maintain portable cooked assets, explicit GPU completion and bounded memory. At stable integrated checkpoints audit [public docs](PUBLIC_DOCS.md) and source-free distribution.
