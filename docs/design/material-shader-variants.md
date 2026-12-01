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

## Metal material table design

Move the forward surface maps into descriptor set 1. Vulkan SPIR-V uses
constant indices by material role, and SPIRV-Cross lowers that set to
a Tier 2 argument buffer with texture handles followed by sampler handles.
Renderer resources keep their existing discrete set 0 bindings. The active
clearcoat and anisotropy flags continue to select cached native pipelines.
Map presence remains draw data on Metal, where the map table is independent of
the per-stage direct sampler count.

Use the draw packet's immutable texture versions to populate the table, with
the same defaults as the original forward path. Pack the handles beside the
draw's existing immutable uniform uploads and retain that upload plus all
referenced textures until completion. Validate member layout using native
pipeline reflection. The table fits in one aligned 256-byte upload for the
current map inventory. Preserve the separate base-map/resolve bindings used by
depth, motion and optical composite. Compare the old and new pipelines on the
same scenes, including cleanup with three in-flight draws and package loads.

The Release Metal pipeline reflected a 176-byte map table at fragment buffer 8.
The eleven 2D texture handles start at byte 0 and the eleven sampler handles
at byte 88. The forward fragment entry point now has twelve direct textures
and four directly bound samplers. The remaining material inputs reside in the
map table. The prior path used 23 direct textures and 15 direct samplers for
the complete forward signature. The clearcoat and anisotropy switch controls
computation and sample execution. The Tier 2 table layout is shared by all the
Metal feature variants. There is no dynamically indexed sampler array in the
GLSL 4.1 path.

The Metal table Release run matched all 135 preceding Metal captures exactly.
It completed 510 submissions with Metal API and shader validation enabled.
The final validation error count, pending bytes and live attachment generations
were all zero. Per-draw packet cost increases by 176 bytes before allocator
rounding. The observed GPU and process costs in the full exhibition depend on
the scene and are measured separately.

## Layered material qualification

Sheen and iridescence join the clearcoat, anisotropy and diffuse-transmission
feature flags. A material's per-texel data, factors and UVs remain draw data.
OpenGL specializes each present map role and reads the five fixed lighting
resources. Metal binds all forward map roles through the same Tier 2 descriptor
table. Its 17 texture handles occupy 136 bytes and the 17 sampler handles bring
the immutable table to 272 bytes, before 256-byte upload alignment. The public
texture and sampler bindings, shadow bindings and optical pass ownership are
unchanged by these material extensions.

| Apple OpenGL forward control | Requested fragment units | Linked active units |
| --- | ---: | ---: |
| Factor-only base, coat, anisotropy or diffuse transmission | 5 | 5 |
| Sheen color and roughness | 7 | 7 |
| Iridescence weight and thickness | 7 | 7 |
| Core, specular, coat and anisotropy maps | 16 | 16 |
| Full stack plus diffuse transmission maps | 18 | 16 |
| Full stack plus both sheen and both film maps | 22 | 16 |

The 22-unit control qualified the complete texture encoding on Metal against
a factor-equivalent encoding. OpenGL explicitly reported its 16-unit limit,
listed each downgraded layer and matched the final untextured-factor control.
It discards map pairs in order of diffuse transmission, sheen, then iridescence
until the layout fits. The separate specular transmission/volume pass is
unaffected. On the full-stack GL draw all three groups required fallback.
The reduced request reused the same linked program, with one reported
program creation for the effective layout. Replacing texture identities or
factor values reused the existing specialization. Fallback is visually lossy
and must be identified as such when auditing source fidelity.

The instrumented M4 Release test reported 113 ms for a warm-cache iridescence GL
program and 662 ms for the mixed effective program. The Metal test created three
forward pipelines. The default and iridescent controls took 54–55 ms, and the
first all-layer pipeline took 1.29 s. The latter remains a material-switch
latency risk if a scene encounters that state for the first time mid-tour.
The Metal compiler packs the complete shader into a 499,293-byte artifact.
The device keeps its compiled programs in process. Per-program native driver
heap size is unavailable in the sampled reports. The standard three-pending-frame
mesh/material retirement control passed on the updated binary. The new mixed
control measures binding equivalence after changing material maps. It is a
separate check from the three-pending-frame lifetime control.
