# Static glTF modernization

## A0 baseline and admission audit

Starting branch `feature/3d-foundations`, local and remote HEAD
`1c2b4071be3e8e826b512725719b10e6ab5f0587`. Host Apple M4, 16 GiB,
macOS 27.3 build 26C5056a. The working tree already contained renderer,
showcase and test changes. Local evidence is under `build/static-gltf/`;
`initial-status.txt` and `initial-owner.patch` describe the tracked
differences. Historical committed-source results use the tree specified in
their own manifest.

The implementation references the published [glTF 2.0.1 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html)
at `8e798b02d254cea97659a333cfcb20875b62bdd4` and the
[Khronos extension registry snapshot](https://github.com/KhronosGroup/glTF/blob/c995323e16cccb299298dfa07697b0e39be76517/extensions/README.md)
at `c995323e16cccb299298dfa07697b0e39be76517`.
[KHR meshopt](https://github.com/KhronosGroup/glTF/blob/c995323e16cccb299298dfa07697b0e39be76517/extensions/2.0/Khronos/KHR_meshopt_compression/README.md)
is a release candidate. Its v1 vertex coding and COLOR filter extend the
[ratified EXT extension](https://github.com/KhronosGroup/glTF/blob/c995323e16cccb299298dfa07697b0e39be76517/extensions/2.0/Vendor/EXT_meshopt_compression/README.md).

| Source capability at A0 | Operational scope | Existing qualification |
| --- | --- | --- |
| GLB 2, embedded buffer, embedded PNG/JPEG | One BIN resource. Upstream TinyGLTF also exposes URI parsing, which Hazel's admission gate excludes. Standalone glTF, external and data URIs are absent from the producer workflow. | Both Apple backends render ordinary native output. Source-free Exhibition package exercises native resources. |
| Accessors | Bounded interleaved, normalized and sparse scalar/vector data, including sparse zero bases. Matrix data outside admission. | Native CPU, sparse and quantized images compared on both Apple backends. |
| Primitives | Indexed and implicit triangles, strips and fans. Points and lines rejected. | Native CPU and both Apple backends for static triangles. |
| Hierarchy and scenes | Shared meshes, signed local TRS and decomposable matrices, one default or selected scene per import. Selected tree checked for repeated nodes and depth. | CPU prefab/scene tests and existing Exhibition. |
| Core PBR, unlit, emissive strength, texture transform, IOR, specular, clearcoat, anisotropy, sheen, iridescence, transmission, volume, dispersion and diffuse transmission | Operational with UV0/UV1, transfer interpretation and samplers per slot, and documented optical approximations. Emission gain limited to 1000. | Per-extension gates in the [capability matrix](gltf-capabilities.md) and [advanced materials](advanced-materials.md). Metal argument buffers retain expanded map combinations. Apple OpenGL has a documented 16-unit fallback. |
| BasisU/KTX2 and WebP | Absent from producer admission and native imported texture cooking. | No qualification. |
| Quantization | Required extension, static attribute decoding to native float vertices. | CPU and Apple Metal/OpenGL comparisons. |
| EXT/KHR meshopt, Draco | Absent from integrated producer. A pre-existing untracked meshoptimizer v0.25 snapshot is available for provenance verification. | No qualification. |
| EXT GPU instancing | Absent. Shared mesh resources already serve ordinary nodes. | No qualification. |
| Material variants | Absent. Native per-slot editable overrides exist. | No qualification of source mapping or selection. |
| Punctual lights, core cameras | Source admission excludes these. Native editable components already exist. | No qualification of source projection or photometric conversion. |
| Retroreflection | Absent. Registry lists it as ratified. | No qualification. |
| Animation, skinning, morphs and animation pointer | Outside static source admission. | Deferred. |

Producer data travels from `GLBSemantics.h` and `GLB.cpp` through
`ImportedSceneData.h` to `Cooking.cpp` and transactional publication in
`Import.cpp`. Native prefab, mesh, geometry, material and TGA output enters
the same scene and asset system in Hazelnut and Nutella. Publication stages
a detached generation and accepts it by exclusive directory publication or
atomic manifest replacement. Existing cooked asset identifiers and material
slots are retained on an unambiguous reimport. Packaging follows the native
asset closure. The player does not link TinyGLTF. The Metal mesh cache
already has a retained-byte budget.

### Baseline evidence

Reuse the [Layered Exhibition qualification](layered-exhibition-qualification.md)
and its manifest for committed-source native builds, native material checks,
package execution after relocation, resource pressure and the 206-second
presentation study. The historical Release Metal run reached the tour in
about 32 seconds, admitted 175 mesh references, and peaked at 1,537 MiB
(High) or 1,602 MiB (Ultra) of native device allocation. The material
Inspector click-through remained open. The 2.21-second gap is an
observation from the Ultra trace and has no assigned cause.

Refresh the producer baseline with the following commands for Debug and
Release. These runs use the working tree with the recorded owner changes.

```sh
python3 scripts/hazel.py build --config Release --tests --target HazelProject \
  --target SpriteAssetAudit --target MigrationSceneFoundationSmoke
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
```

The local Flight Helmet trial uses three fresh destinations and
`/usr/bin/time -lp` around the Release helper. It includes parse, cook,
staged publication and validation. Peak RSS is process-wide, including
loaded code. Cold process runs share the filesystem cache. Retain separate
measurements for cooked reload, GPU residency and actual presentation.

### Implementation plan and migration

- **Source and validation.** Keep TinyGLTF behind the producer. Validate
  document declarations, hierarchy and stream layout before canonical
  conversion. Source URI admission must enforce bounded local resolution
  and include external dependency bytes in reimport identity and publication.
  Keep support for explicit scene selection and retain native asset IDs.
- **Geometry codecs.** Insert a once-per-view meshopt expansion after buffer
  metadata and before accessor loads. Draco needs a primitive-level adapter
  that maps decoded attributes back to ordinary Hazel vertices and indices.
  Compare against equivalent uncompressed sources. This boundary preserves
  native geometry and material schemas. Reconstructing an intermediate GLB
  would copy unrelated bytes and duplicate framing.
- **Texture codecs.** Evaluate Basis Universal and KTX-Software for a single
  producer-side transcoder and libwebp for WebP. Keep per-use semantics and
  authored mip chains in an engine-owned representation. Evaluate
  backend-targeted blocks and a portable fallback before freezing a format.
  Check transfer, channels, lossy error and actual native residency.
- **Scene data and draw submission.** Add variants, light and camera semantics
  to canonical data before prefab construction. Version persistent selection
  and projection data where the existing representation cannot express it.
  GPU instancing needs native instance data across passes, signed winding
  groups, selection and motion history. The transparent path must preserve
  ordering. Measure grouping and culling against equivalent separate nodes.
- **Cache and package.** Carry old schemas forward where they retain their
  meaning. Incompatible representations need explicit versions and safe
  recooking. Reuse publication and closure checks. Attribute startup costs
  with phase data before modifying scheduling. No new codec belongs in
  Nutella unless a chosen packaged representation actually needs it.
- **Acceptance.** Exercise equivalent controls and malformed inputs, then
  native Metal/OpenGL, real editor workflows, relocated source-free rendering
  and frozen Exhibition views. Record costs and visual evidence separately
  from software checks. Animation and temporal shimmer remain deferred.

Both baseline configurations built and passed the native CPU suite. Flight
Helmet source SHA-256 was
`a598e844355040c01c0d14426a09bd0a20b34143c18f99523f7dd88695f30ab8`.
Three Release imports took 1.32, 1.09 and 1.09 seconds, with peak RSS
115.13 MiB at the median. A representative accepted folder used about
73 MiB on disk including the source, of which about 60 MiB was decoded TGA.
The baseline combines newly measured import and existing native runtime data.
Phase-by-phase GPU transfers and cold-cache timing were not measured.

## A1 GLB framing and static graph checkpoint

The producer ignores unknown GLB chunks after the known chunks and rejects
duplicate JSON/BIN or misplaced BIN. It validates every scene root and the
document's node forest before allocating native scene entities. A node may
be a root in multiple scenes. Duplicate roots within a scene, child nodes
used as roots, multiple parents and cycles in unused nodes are rejected.
Selections continue to produce one native prefab with source node keys.

Unsupported required and optional declarations now report their respective
admission reason. Unsupported deformation reports the affected capability
and resource where applicable. The producer currently rejects unsupported
optional extensions until their fallback behavior has been verified.

Debug and Release `SceneFoundationSmoke` passed. Its new fixtures cover
unknown and duplicate chunks, default versus explicitly selected scenes,
a repeated root in an unused scene, an orphan cycle, and deformation and
extension diagnostics. Logs are in `build/static-gltf/a1-*-scene-foundation.log`.
The checkpoint retains the existing native cooked representation. GPU
and editor interaction were not exercised for this change.

## A1 glTF resource bundle checkpoint

The source adapter reads both JSON glTF and GLB through the same bounded
validation and canonical conversion. TinyGLTF reads buffers and the producer
decodes embedded, base64 or external images. Local paths are percent-decoded,
checked against portable path rules, and resolved beneath the source
directory. The producer rejects network and absolute references and symlinks
that escape that directory. The 64 MiB source-file limit, 64 MiB aggregate
external byte budget, 1 MiB JSON string limit and existing decoded budgets
bound memory.

An import snapshots local dependencies beside its retained source document,
under `source/` in the native import folder. Existing self-contained GLBs
retain their `Source.glb` location. Sorted dependency paths and content hashes
join the source hash and the producer rechecks the inputs at acceptance.
Native geometry, materials, prefab and package dependency formats are the
same. Existing imports with no sidecars retain their original hash contract.

Release Hazelnut, HazelProject and SceneFoundationSmoke built. The Release
CPU workflow passed mixed local buffers/images, base64 buffers/images,
Unicode and percent-encoded paths, unchanged and changed dependency
reimport, and rejected missing, traversal and network dependencies without
publication. The test reorganizes the checked-in Khronos
TextureTransformTest GLB under a single selected root, with no network
retrieval. Evidence is in `build/static-gltf/resources-release-*.log`.

## A2 WebP checkpoint

The producer resolves `EXT_texture_webp` per texture, validates the RIFF
container and static dimensions, and decodes with a pinned libwebp subset
directly into the canonical RGBA8 allocation. Source images that are shared
by several texture slots decode once. An unused core fallback is retained in
the source bundle but its pixels are not decoded or cooked. Optional malformed
WebP reports the resource and uses its declared usable core image. Required
malformed WebP rejects the import. The archive uses existing native textures
and generated mips. WebP is source compression and this representation does
not reduce GPU texture allocation.

The deterministic CLI test checks exact BGRA bytes against independent
authored RGBA values, including alpha, and tests external and embedded images,
optional fallback, and a truncated required source. BasisU/KTX2 and native
compressed texture residency remain separate A2 gates.

## A3 meshopt checkpoint

Hazel decodes both `EXT_meshopt_compression` and the Khronos release candidate
in an import-owned buffer-view table. Embedded and local source buffers share
the same bound checks. Required placeholder buffers reserve a declared
logical range without allocating uncompressed source data. Each expanded view
is decoded once, with a 128 MiB aggregate expansion limit and bounded
temporary index storage. Attributes, triangle lists and index sequences
converge on existing accessor reads. EXT accepts v0 vertex blocks and the EXT
filters. KHR also accepts v1 and the COLOR filter. Vendor filter inputs are
checked before in-place filtering, and narrow indices are checked before
conversion from the decoder's full width.

The v0.25 meshoptimizer files match their pinned upstream sources byte for
byte. The MIT license remains with the producer dependency. Native mesh,
material and prefab formats are unchanged. A malformed optional stream may
use a resident validated core buffer, with a diagnostic. A malformed
required stream rejects the source.

Release SceneFoundationSmoke passed byte-identical geometry comparisons for
both extension families and both index modes, optional fallback, and
required malformed bitstreams and layouts. Native CLI import of the
Khronos MeshoptCubeTest KHR fixture also succeeded after removing its
rotation animation, with its 35 static meshes and compressed views retained.
The original and the static derivative are recorded separately.
The initial static DragonAttenuation KHR and EXT attempts reached the common
mesh cooker and failed at the existing zero-area triangle gate. The fixture
artifacts and checksums are under `build/static-gltf/corpus/`, pinned to
glTF-Sample-Assets `e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea`. Draco remains
outside this checkpoint.

## A7 cooked validation and export checkpoint

Scene loading validates each unique mesh binding against its accepted
geometry and material slots once per load. Previously each binding also
re-read and revalidated every sibling geometry in its import. Full package
audits still check the entire accepted import. This keeps missing or corrupt
bound resources actionable, while eliminating sibling work during scene
open. The change uses a load-local map. Runtime cache keys, byte budgets and
GPU ownership are unchanged.

For the 36-mesh compatibility demo, three Release headless scene loads with
resource resolution took 265.3, 257.0 and 259.4 ms before, and 100.6, 69.6
and 69.3 ms after. Median 259.4 → 69.6 ms. These are new processes using
the same assets and OS file cache. This measures CPU parsing and validation.
Run `HazelProject measure-scene PROJECT.hproj SCENE_ASSET --resolve`
with a mesh-only scene. Full Exhibition's font resources require an app
context, so those headless measurements were rejected.

The original 1080p Ultra presentation log locates the 2,211.58 ms gap
between submissions 1133 and 1135. CPU frame 1135 spent 2,152.46 ms in
scene work and submitted GPU frame 1134. That GPU work took 47.02 ms and its
presentation callback reported zero. The next frame used 39.24 ms of GPU
execution and presented. The queue was without running GPU work for about
2,126 ms after submission 1133 completed. The preceding 958.17 ms gap
also coincided with 988.07 ms on the CPU scene path. The trace does not
resolve individual operations inside scene work. The new scene-load
optimization concerns initial validation, so its speedup does not establish
a fix for the later presentation gap.

The common producer now discards zero-area triangles with a mesh/primitive
diagnostic and retains material slots and visible winding. All-zero
primitives and drawable triangles below the native geometry precision limit
remain explicit errors. The static DragonAttenuation derivatives both
cooked after dropping two zero-area triangles. Their authored variants were
removed from these derivatives and remain an unsupported source feature.

Nutella export excludes the accepted import's source snapshot and sidecars.
Hazelnut keeps these files for reimport. Native package auditing checks the
remaining references. The demo archive carried 36 cooked meshes and their
images but no glTF, buffers or WebP originals. On Apple M4, the signed
Release package ran from a Unicode path with source/SDK reads denied and
fresh private profiles. Metal presented 60 frames and completed 65
submissions with zero validation errors and zero pending bytes. OpenGL
completed 60 frames with 2,160 engine draw submissions. The package used
a working-tree runtime build with the pre-existing owner renderer edits.
Owner approval and a committed-source visual comparison are separate gates.

Raw logs, archive, native dependency mappings and the exact project
inventory are retained in `build/static-gltf/`.

## A5 and A8 static corpus checkpoint

Core rigid animation clips are admitted with an explicit static-pose
diagnostic. Authored node transforms remain the input to the native prefab.
Skin and morph deformation still reject. Optional
`KHR_materials_variants` validates the root variant table and per-primitive
mappings and keeps the default materials. Required variants continue to
reject. This checkpoint does not add a switching interface, imported cameras,
punctual lights or an animation system.

The original Khronos MeshoptCubeTest is checked in with source hashes and
license. The CPU suite uses local files and verifies all 35 meshes, both
vertex encoding versions and meshes exercising every meshopt filter.
Its independent uncompressed control uses the original resident fallback
buffer with the compression extension removed. All vertex components,
material-slot structure, primitive bounds, and wound triangle multisets
match exactly. 23 of 35 index arrays match byte for byte. The other 12
contain the same wound triangles in a different order or with a different
first corner. The result does not require a lossy tolerance.

The two original DragonAttenuation arms now import with the source default
materials and an explicit optional-variant diagnostic. The earlier
zero-area and extension rejections remain in the corpus record. See the
[qualification and limits](static-gltf-qualification.md).
