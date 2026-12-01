# Forward material shader variants

## Ownership and migration

At c9172d5 the forward renderer submits a shared material uniform block for each
primitive. The role determines independent image decoding, sampling, UV chart
and transform. Its original OpenGL program links every material map regardless
of which are bound in a draw. Shadow, lighting and texture branches depend on
uniforms. Metal uses offline metallibs with function constants for clearcoat and
anisotropy and caches graphics pipeline states. Its direct function argument
indices still come from the superset shader. Field values, image identities and
UV transforms do not participate in either program identity.

The OpenGL variant takes a bitmask of enabled, present map roles and two flags
for the existing clearcoat and anisotropy lobes. Resolve against the accepted
material at draw submission so overrides and document revisions use the same
path as imported assets. Five lighting resources remain fixed across the
variants. The variant uses the remaining units in ascending order, binding
each texture to the unit assigned to its role. The shader uses a unit value of
one as the default sample for an absent multiplicative map. Existing normal-map
presence bits still control tangent-space reconstruction. Optical resolve, depth,
motion and sky keep their own programs and binding namespaces. The shared material
ABI and prepared assets require no migration.

The OpenGL program cache lives for the renderer lifetime. It compiles only keys
used by submitted draws. The existing SPIR-V disk cache hashes the exact stage
sources, including fragment definitions. All material keys share the vertex
stage digest. The sampler diagnostic checks native link results on the GLSL
4.1 path. If the renderer cannot accommodate a layout, its error names the
material, key and required capacity before linking. The current map inventory
fits the measured OpenGL device, including the full existing extension stack.

## Alternatives and next backend step

Runtime texture arrays require matching storage formats and filtering across
their layers. The existing light probes have enough structure for an array.
Independent glTF images and sampler settings generally do not. Reserving more
fixed slots would carry the same problem into the next extension. Filament
specializes material packages based on shader features and accounts for
renderer and per-material samplers separately. Its budget depends on feature
level and variant filtering. Hazel can use the same separation while keeping
one shared forward shader and native asset format.
[Filament material sampler budget](https://google.github.io/filament/main/materials.html#sampler-usage-in-materials)

Metal currently has separate texture and sampler namespaces. AO, light tiles
and three shadow images are texel loads. The BRDF and cosine lookup resources
use fixed sampler states. Metal 4 supports 128 direct texture entries and
16 direct sampler entries per graphics function. The device reports Tier 2
argument buffer support. The next Metal slice should test a Tier 2 material
argument buffer carrying texture and sampler identities, with encoder-lifetime
retention of both the descriptor upload and its referenced resources. That
would avoid expanding the direct sampler table when the extension inventory
grows. The current Metal path retains all its binding and retirement behavior.
[Apple Metal feature set tables](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf)

Check frozen HDR, picking and depth, native reflection, resource retirement,
source-free relocation, compiler cost and warm draw cost. Per-draw uniform size
and attachment memory stay constant in this OpenGL change. Cold program creation
adds CPU work for each distinct layout. Steady-state work includes a lookup only
when the requested key changes, and binds only the active maps. Compiled programs
increase persistent memory in proportion to distinct layouts.

## Apple M4 Release measurements

A native core context queried through CGL returned OpenGL 4.1, 16 fragment
units, 16 vertex units and 80 combined units. Twelve or more active material
maps with all five lighting resources exceed the fragment limit even if the
texture unit indices fit within the combined range. The old single forward
shader has eleven material maps and five lighting samplers. Optical resolve is
a separate draw with eleven sampler inputs, including the scene depth and HDR
source, transmission, thickness and base maps, and the volume environment.

| Linked OpenGL forward variant | Active fragment samplers | Unit budget left |
| --- | ---: | ---: |
| Factor-only opaque PBR | 5 | 11 |
| Base and normal PBR | 7 | 9 |
| Specular weight and color | 7 | 9 |
| Factor-only clearcoat | 5 | 11 |
| All three clearcoat maps plus both specular maps | 10 | 6 |
| Factor-only anisotropy | 5 | 11 |
| Anisotropy direction and strength map | 6 | 10 |

The existing regression runner linked seven OpenGL layouts. Warm SPIR-V cache
hits still run GLSL generation and native linking. On the M4 those seven
program creations took 60–84 ms each. Two layouts introduced by the anisotropy
control took 251 and 270 ms with a cold fragment cache. These are startup
latencies before the first draw that needs each program. GPU and CPU warm draw
performance and process memory still need matched measurements. The sampled
programs log their native counts and compilation times with
`HAZEL_FORWARD_VARIANT_REPORT=1`.

All 135 Release readbacks on each backend matched the existing
`build/anisotropy-work/regression-release` controls byte-for-byte, including the
linear HDR, picking and depth channels. Metal passed the gated three-frame
mesh/material retirement control. The isolated OpenGL anisotropy FP64 direct,
reciprocity, furnace and overlapping-probe cases passed. The current mixed
Clearcoat + Anisotropy + core inventory has a maximum of 16 calculated slots.
Future two-map sheen and iridescence each cost two additional units with those
maps present. These counts are projections until those shaders are implemented
and linked.
