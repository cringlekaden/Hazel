# Static glTF compatibility qualification

**Milestone verdict: INCOMPLETE.** This checkpoint adds static glTF
source admission, WebP and meshopt cooking, faster mesh validation, and
source-free Nutella export. The [design and evidence record](static-gltf-modernization.md)
and [capability matrix](gltf-capabilities.md) describe the implemented boundaries.

## Stage verdicts

| Stage | Verdict | Evidence and remaining work |
| --- | --- | --- |
| A0 audit and baseline | INCOMPLETE | Audit and design committed. Targeted Debug and Release baseline, historical Exhibition qualification, and three Release Flight Helmet imports. Per-resource GPU allocations and phase-by-phase cold-load baselines remain incomplete. |
| A1 source correctness and hierarchy | INCOMPLETE | Debug and Release CPU tests cover .gltf, GLB, local sidecars, base64, sparse and quantized geometry, scene selection and invalid graphs. One selected scene is cooked per import. Additional UV sets, matrix accessors, lines, points and editable scene workflow qualification remain open. |
| A2 textures | INCOMPLETE | WebP exact-pixel and alpha tests cover embedded and local resources and optional fallback. Nutella renders the cooked RGBA8 scene on both Apple backends. BasisU, KTX2, authored compressed mips and native GPU compression remain open. |
| A3 geometry compression | INCOMPLETE | EXT and KHR meshopt implemented and CPU tested. KHR demo rendered on Metal and Apple OpenGL, including in the relocated package. Draco remains open. |
| A4 GPU instancing | INCOMPLETE | Existing shared meshes retain their native ownership. No source instancing extension, native instance buffers or scaling measurements landed. |
| A5 variants, lights and cameras | INCOMPLETE | Optional variants use validated source defaults. Variant switching, required variants, imported lights and imported cameras remain open. The demo uses a native Hazel camera and light. |
| A6 interoperability and material gaps | INCOMPLETE | Existing texture-transform and emissive-strength source checks reran, including advanced material fixtures. Retroreflection is ratified. The distinct direct MRM lobe, independent energy, IBL and SSR qualification are deferred. |
| A7 asset lifecycle | INCOMPLETE | Scene-local binding validation and source-free export landed. The historical gap is localized to CPU scene work. Its underlying operation, native compressed caches, asynchronous import and new GPU cache measurements remain open. |
| A8 corpus and final integration | INCOMPLETE | Native demo and Exhibition smoke, validator corpus and isolated Release demo export passed. Matched Exhibition footage, live Inspector edits and full portability evidence remain open. |

## Native and package evidence

The Apple M4 host ran macOS 27.3 with 16 GiB of unified memory. Local
product builds used the working checkout, including the owner's pre-existing
renderer experiments. The committed checkpoint changes no shaders or
Exhibition art. Results are native smoke evidence for the tested assets.

| Workload | Metal 4 | Apple OpenGL 4.1 |
| --- | --- | --- |
| Nutella demo Debug | 60 completed positive presentations, 66 completed submissions, no validation errors | 60 frames, 2,160 draw submissions |
| Nutella demo Release | 60 completed positive presentations, 66 completed submissions, no validation errors | 60 frames, 2,160 draw submissions |
| Hazelnut demo Release | Native application smoke passed | Native application smoke passed |
| Full Exhibition checkout project Release | Tour ready in 16.95 s. 63 completed positive presentations. | Tour ready in 16.53 s. 60 frames. |
| Full Exhibition cooked staging Release | Tour ready in 16.63 s. 62 completed positive presentations. | Tour ready in 17.08 s. 60 frames. |
| Relocated Nutella demo Release | 60 completed positive presentations, no Metal validation errors or pending bytes | 60 frames, 2,160 draw submissions |

The relocated, ad-hoc signed demo ran from a Unicode path using private fresh
profiles. The launch denied access to the checkout, developer SDK and Homebrew.
The verifier checked the native mappings, intact signature and actual rendered
frame gate. Its project archive contains 36 native geometries, the accepted
manifests and prefabs, cooked material definitions, and 11 TGA images. It omits
all glTF documents, WebP originals and source buffers. Runtime libraries and
system graphics frameworks are listed in the archive's `build.json` and the
native-mapping logs. The package and Metal trace show draw/resource execution.
Color readback and visual equivalence have separate gates.

The live Hazelnut application showed the imported meshopt grid, the
hierarchy and Content Browser. Content Browser navigation changed. The
glTF dialog, Inspector edit/save/reload and Undo/Redo were not successfully
exercised. The screen-recording command could not capture the package
window. The historical 206-second tour footage is retained, with no new
matched footage or owner acceptance claimed.

## Corpus

| Case | Result |
| --- | --- |
| Frozen Import_v1 cases | Existing accepted imports and diagnostic rejections retained. ExtraUV and AlphaBlend use the repository's previously expanded acceptance. |
| Khronos EmissiveStrengthTest, TextureTransformTest, ClearCoatCarPaint, ClearCoatTest, SpecularTest and SimpleSparseAccessor | CPU qualification passed. |
| Khronos MultiUVTest | Full source rejects its unsupported camera. The mesh-only control passes independent UV binding checks. |
| Original Khronos MeshoptCubeTest required and optional KHR arms | Both pass with authored static pose. The deterministic offline suite uses the required arm. |
| MeshoptCubeTest uncompressed control | All 35 meshes match decoded attributes, bounds, primitive structure and wound triangles. |
| Original Khronos DragonAttenuation EXT and KHR arms | Both pass with an explicit source-default variant diagnosis. Initial attempts failed at strict variant admission or, after stripping variants, zero-area geometry. |
| External/base64 texture-transform fixture and 2 × 2 WebP | Exact RGBA results for the WebP control. Core fallback and source bundle recooking qualify. |
| Missing URI, encoded parent traversal, network URI, truncated WebP, bad meshopt bitstream/layout, malformed sparse values/index order, duplicate roots/chunks and orphan cycles | Diagnostic rejections for required or malformed inputs. Optional malformed codec fixtures exercise their resident core fallback. |
| Rigid clips, skins and morph targets | Authored rigid pose imports with a notice. Skin and morph controls reject. |

glTF Validator 2.0.0-dev.3.10 reported zero errors and warnings on the local
Khronos originals, their static derivatives, the uncompressed control and the
WebP demo source. It reported informational unsupported-extension entries on
the meshopt samples. Native negative tests and matched controls exercise
the codec bitstreams independently.

## Performance

| Measurement | Baseline | Candidate |
| --- | ---: | ---: |
| Flight Helmet Release cold-process import with shared OS file cache | 1.09 s median, approximately 115 MiB median peak RSS | 1.20 s median, approximately 119 MiB peak RSS, with a concurrent build |
| Flight Helmet Release unchanged reimport | Unmeasured | 0.52 s median, approximately 112 MiB peak RSS, with a concurrent build |
| Same 36-mesh demo CPU scene parse and resource resolution | 259.4 ms median | 69.6 ms median |
| MeshoptCubeTest Release import | 0.29 s original optional KHR arm | 0.30 s required KHR arm |
| DragonAttenuation Release import | Initial derivative failed at zero-area geometry | 0.90 s each original EXT and KHR arm on this run |
| Demo geometry and textures | Common native formats | 45,080 bytes vertex/index payload and 1,310,736 bytes base-level pixel payload |
| Full Exhibition Release startup | Historical committed-source Release about 32 s | 16.5–17.1 s in the working-tree checkout and cooked tests |

The candidate Flight Helmet timings were collected during compilation. An
idle-host comparison is needed to attribute the observed difference. The
Exhibition timing conditions also differ. The 1080p 180 Hz historical
timing study is preserved. Its 2.21 s
tail event coincided with a 2.15 s CPU scene phase, an idle GPU interval and
a zero presentation callback. The measured CPU validation change concerns
scene load. New full-tour GPU and presentation intervals, texture residency
by format, asset-cache pressure and instancing scaling were not measured.

## Reproduction and artifacts

```sh
python3 scripts/hazel.py build --config Release --tests --target HazelProject \
  --target SpriteAssetAudit --target MigrationSceneFoundationSmoke \
  --target Hazelnut --target Nutella
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
python3 scripts/hazel.py run Hazelnut --config Release --metal --no-restore \
  --project build/static-gltf/Demo/StaticCompatibility.hproj
python3 scripts/hazel.py package --app Nutella --name StaticCompatibility \
  --project build/static-gltf/Demo/StaticCompatibility.hproj \
  --output build/static-gltf/packages
```

Repeat the build and CPU test with Debug for the second configuration.
The checked-in fixtures run offline. The local `build/static-gltf/`
directory contains the demo project, `corpus/source-manifest.json`,
`corpus/validator-results.json`, `corpus/meshopt-native-comparison.json`,
`native-app/measurements.json`, `package-native/`, the
`runtime-resolve-*.log` trials and the signed archives under `packages/`.
The scripts in that local evidence directory reproduce the demo launch and
native package isolation. The public documentation checker reported zero
findings.

The next engine milestone is a portable cooked texture representation with
authored mip chains, producer-side KTX2/BasisU admission, and native compressed
format selection plus a quality-preserving fallback on each backend.
