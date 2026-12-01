# Sheen materials

Hazel imports Khronos sheen independently of the metallic-roughness substrate.
Material v14 stores a linear fiber color, its sRGB RGB map, perceptual roughness,
and its independent linear alpha map. Both slots share the existing UV0/UV1,
texture transform and sampler contract. Black fiber color selects the original
forward shader behavior.

## Lighting and resources

The direct layer uses the Charlie distribution and correlated masking fit from
Conty Estevez and Kulla. The directional albedo integral attenuates the layers
below sheen using the smaller of the two directional transmittances. This keeps
the direct layer reciprocal. Clearcoat covers the combined response. Back-side
diffuse transmission retains the sheen attenuation on the exit side.

The environment implementation evaluates the integrated fiber albedo and samples
the existing global or local prefiltered radiance along the first incident
direction moment. The length of that moment selects the radiance mip. This
preserves energy under a constant environment and approximates angular response
under structured lighting. It is a single-lobe approximation to a dedicated
Charlie convolution. Specular transmission retains the view-dependent base
throughput. SSR replaces the existing base lobe with its attenuated weight.

The prototype used an embedded GLSL lookup array. That cost approximately 2.6 s
for a cold cloth variant on Apple OpenGL under concurrent qualification load.
The shipping layout places the table below the existing isotropic BRDF rows and,
for the joint atlas, below the anisotropy tiles. The renderer binds one selected
atlas per draw through the same lighting slot. The non-sheen and standalone
anisotropy resources retain their existing layouts. This keeps the five fixed
OpenGL lighting bindings and adds two optional material maps. Metal snapshots
the map handles using its existing per-draw Tier 2 argument buffer and three-frame
retirement. The energy atlas is renderer-owned through shutdown.

The table uses independent FP64 half-vector quadrature. Its asset contains
24 view nodes spaced in square-root cosine and 16 perceptual-roughness nodes,
with energy and the tangent and normal components of the incident moment.
Rebuild with `scripts/generate-sheen-albedo.cpp`. Native tests compare against
incident-space quadrature and check white-furnace accounting.

[Khronos specification](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_sheen) ·
[Production Friendly Microfacet Sheen BRDF](https://fpsunflower.github.io/ckulla/data/s2017_pbs_imageworks_sheen.pdf)

## Apple M4 qualification

- The Release renderer matches independent direct and hemispherical FP64
  controls, including sRGB and alpha maps, global and local constant IBL,
  base-layer furnace energy, picking and depth. Both Apple backends passed.
- The textured cloth links seven active OpenGL fragment samplers. Omitting the
  color map links six. The table atlas reduced measured cold program creation to
  373 and 340 ms respectively. These measurements include shader translation and
  native linking on the instrumented Apple M4 checkout.
- The Khronos CompareSheen and required-extension SheenTestGrid GLBs cooked
  unmodified. The two texture roles and native authoring use the generic
  Material panel edit path. Live editor interactions, expanded combination
  sweeps and broader hardware qualification remain open.
