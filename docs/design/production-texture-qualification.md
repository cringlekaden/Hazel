# Production texture milestone qualification

This record preserves the original texture qualification and adds the
stabilization checkpoint beginning at `a9ebba9f72a68ad02fd9ce864b2e17aacc97a820`.
The overall milestone remains **INCOMPLETE** pending the full hosted matrix
and owner visual acceptance. Native Apple and hosted evidence cover separate
gates.

| Stage | Verdict | Evidence and remaining limits |
| --- | --- | --- |
| T0 | INCOMPLETE | The audit timeout and both frozen IBL fixture and readback defects have local reproductions and verified corrections. The linked exact-code hosted run covers the remaining platform checks. |
| T1 | INCOMPLETE | Asset ownership and repeated legacy Flight Helmet import are documented. Closure adds current producer and runtime phase traces. Historical per-operation allocator and upload data are unavailable. |
| T2 | PASS | Checked portable schema, partial chains and terminal block rounding. One and two complete 4K dual chains cooked successfully. A third in the same import, an 8K dual chain and a file over 256 MiB were rejected. Legacy TGA remains supported. |
| T3 | PASS | ETC1S, UASTC and Zstandard, RGB and RGBA, external/data-URI/embedded inputs, optional core fallback, unchanged reimport and invalid-source controls. An incompatible reimport preserved the accepted generation after material editing. |
| T4 | PASS (Apple) | M4 Metal BC7, forced Metal RGBA8 and Apple OpenGL 4.1 RGBA8 with image sharing across independent samplers. Native compressed OpenGL on BPTC hardware remains platform-limited. |
| T5 | PASS (tested mixed selection) | Authored mips and nine original-vs-Basis-vs-native production maps, with oblique native Metal sampling at 1× and 8× anisotropy and matched material views. Three source encodes exceeded the declared limits and retained uncompressed inputs. The native anisotropic sampler probe is independent of Hazel's material sampler controls. |
| T6 | INCOMPLETE | Live Hazelnut imported the Basis glTF, showed its prefab hierarchy and BC7 texture details, changed texture/scalar/sampler values, exercised Undo/Redo and saved. The project relaunched from disk. OpenGL ran the fallback. The reopened material panel and edited scene placement need an additional live pass. Source-free package execution is tracked separately. |
| T7 | INCOMPLETE | Offline negative cases, explicit GPU LOD, resource lifetime and matched native material renders. Owner visual acceptance and production-map playback remain open. |
| T8 | INCOMPLETE | The three historical runs measured a 75.07% Metal allocation reduction. New traces measure codec phases, selected mip reads, upload calls and engine-owned staging payload. Driver-private staging and missing historical phase data remain unmeasured. |

## Stabilization evidence

- The closing audit did quadratic sibling-geometry validation within
  each accepted import. Shared materials also caused repeated legacy
  decoding. On the M4 Debug corpus, the original auditor completed two
  invocations in 43.8 and 43.0 seconds. Instrumented starting code read
  and validated 11,117 geometries totalling 476,044,752 bytes and decoded
  1,390 legacy images totalling 606,874,108 file bytes. The audit-local
  context reduced those counts to 307 geometries and 110 legacy decodes
  (9,057,256 and 41,060,412 bytes). The clean Debug audit phases totalled
  about 1.47 seconds. The 60-second timeout remains, with flushed phase
  diagnostics. The dependency set matched the baseline byte for byte on
  the same Unicode-path project. The maintained test also removes owned
  authoring bundles and rejects missing and corrupt resources.
- The original IBLQuality_v2 material checksum came from `9a3af2d`.
  The one mismatching file at `a9ebba9` was
  `Reference/IBLQuality_v2/Materials/M0R3.hmat`. The expected SHA-256
  was `da104e331b0cb02bdc17d215903903d0463b69b464ed4613936950145ebb6623`.
  The actual SHA-256 was
  `cd46e0bdeed723b167fa8da46654748b4c71a51d12e8a16813da7c42b6c8510a`.
  `4e01c5c` carried in a base-color edit. The file was byte-preserved
  by Git attributes. The repair restores the original fixture and
  reference checksum. The OpenGL regression now reads the diffuse
  irradiance cubemap array used by the renderer. A fresh focused native
  OpenGL run passed the frozen files, all face/mip readbacks and lighting
  checks.
- The live editor test found two defects. Opening Import glTF from the
  Assets root generated a destination with a rejected `./` prefix.
  Closing the Material panel called the synchronous close handler before
  the same frame had finished accessing the document. The editor now
  proposes a legal root-relative destination and ends the material UI
  frame before a close callback can dispose of the document.
- The nine-map numerical corpus draws from Poly Haven Concrete Floor 02,
  Khronos Clearcoat Wicker, Flight Helmet lenses, Anisotropy Barn Lamp and
  Iridescence Lamp. See the existing [source credits](../../examples/RenderingShowcase/NOTICE-Pavilion.md).
  Relative to the original images, UASTC effort 2 exceeded the limit for
  wicker base-normal maximum angle (38.53°), wicker packed-channel p99
  (0.0392) and the lamp's anisotropy maximum angle and strength error
  (43.77° and 0.1608). All nine passed the separate additional BC7
  sampling limits. The 0.5 lens-coverage test changed classification on
  0.231% of texels in the encode and a further 0.042% in BC7 sampling.
  Retain the original uncompressed inputs for those three maps. The
  matched mixed material frame improved the Metal p99 display-code
  difference from 20 to 15 relative to the uncompressed render. Mixed
  Metal versus Apple OpenGL had p99 2 and max 113 display codes over
  the selected foreground. Preserve those tail errors when evaluating
  cutout and minification. The capture uses identical scene-referred
  exposure, studio IBL, directional light and oblique geometry.

The previous [exact-head failure](https://github.com/cringlekaden/Hazel/actions/runs/46872603937)
contains the Windows and macOS audit timeouts and the Linux software
graphics IBL checksum failure. The [stabilization code run](https://github.com/cringlekaden/Hazel/actions/runs/47027571199)
identifies the exact `c35b696` code tree. Job conclusions and raw logs are
also retained in the local closure record.

## Hardware and commands

The local target is Apple M4 arm64, 16 GiB unified memory. OpenGL reported
`Apple M4; Version: 4.1 Metal - 91.7`. The local Debug and Release targets
include both apps, the importer, the package auditor and both native probes.
The [texture example](../../examples/TextureCompression/README.md) has the
build, generation, editor and package commands.

```sh
python3 scripts/hazel.py test --config Debug --suite cpu
python3 scripts/hazel.py test --config Release --suite cpu
python3 tools/agents/check_public_docs.py --root .
```

An explicit LOD is read by a compute shader on Metal and a fragment shader
on Apple OpenGL. Run the probes against a 16 × 8 fixture import's
`images/0.htex` from the Hazel root. Set `HAZEL_FORCE_RGBA8_TEXTURES=1` for
the forced comparison on Metal. Substitute Debug for Release in the paths
to run the other configuration.

```sh
export DYLD_LIBRARY_PATH="$PWD/build/dependencies/mono/macos-arm64/sdk/lib"
export HAZEL_RESOURCES="$PWD/Hazel/Resources"
bin/Release-macos-arm64/MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke \
  "$HAZEL_RESOURCES" build/TextureProbe --cooked-texture /absolute/path/to/0.htex
bin/Release-macos-arm64/MigrationRenderer2DSmoke/MigrationRenderer2DSmoke \
  --cooked-texture /absolute/path/to/0.htex
```

The CPU corpus includes controls for PNG, JPEG and WebP decoding,
meshopt geometry, original Khronos layered materials, native import
generation, source-free package dependencies and file corruption.
The fixture-specific tests select expected outcomes before execution.
The source encodings, authored colors and fixture hashes are in the
[offline fixture directory](../../tests/fixtures/gltf/BasisTextures/README.md).

## Local evidence paths

Qualification work products are rooted at
`/Volumes/External/kadencringle/Projects/Hazel/build/texture-pipeline/`.
The branch retains the reproducible sample and qualification commands.
These larger local outputs stay outside Git.

The closure evidence is in `closure/`. The local `FinalQualification.md`
records exact heads, completed hosted results, per-gate verdicts and the
reproduction paths. See `closure/production/semantic-results.json`,
`closure/production/render-comparison.png`, `closure/limits/limits.json`,
`closure/performance/`, `closure/native-Debug/` and
`closure/native-Release/` for the numerical and native qualification.

| Deliverable | Relative path below the evidence root |
| --- | --- |
| Owner state at startup | `initial-status.txt`, `initial-owner.patch` |
| Candidate build and tests | `final-debug-build.log`, `final-release-build.log`, `focused-debug.log`, `focused-release.log`, `final-release-cpu.log` |
| GPU numerical samples | `native-debug/`, `native-probe/` |
| Demonstration | `Demo/TextureCompression.hproj` |
| Release archives | `packages/` |
| Relocation logs, library mappings, project inventory | `relocated/` |
| Editor launch logs | `editor-evidence/` |
| Stress source recipe and measurements | `prepare-stress.py`, `measure.py`, `benchmarks/samples.json` |
| Exhibition data and captures | `exhibition-stills/`, `exhibition-runtime/` |

The original [baseline CI](https://github.com/cringlekaden/Hazel/actions/runs/46778243618),
[Windows macro correction rerun](https://github.com/cringlekaden/Hazel/actions/runs/46780467561)
and [initial producer CI](https://github.com/cringlekaden/Hazel/actions/runs/46866736618)
apply to those revisions. Hosted macOS jobs exercise build and CPU/service
checks. Local Apple GPU checks and hosted build results are independent.

Draco, GPU instancing, material variant selection, imported lights and
cameras, retroreflection, imported animation, skinning, morph targets and
temporal shimmer research remain deferred to their own checkpoints.
