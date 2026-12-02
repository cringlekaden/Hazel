# Production texture milestone qualification

The texture milestone is **INCOMPLETE**. Core producer, checked cooking,
native M4 sampling and relocated package execution have positive evidence.
Interactive editor editing, complete production-map numerical coverage and
the full hosted CI gates require separate evidence.

| Stage | Verdict | Evidence and remaining limits |
| --- | --- | --- |
| T0 | INCOMPLETE | Corrected Windows `near`/`far` preprocessing in production and in the renderer probes. The intermediate texture CI run also exposed the MSVC PCH requirement and the cooked reader now uses `hzpch.h`. The initial exact-head macOS and Linux CPU jobs reached the native closing audit and hit the 60-second process timeout. |
| T1 | INCOMPLETE | Asset ownership and repeated legacy Flight Helmet import are documented. The stage has no pre-change per-operation decode, upload, or transient allocator measurements for the Exhibition. |
| T2 | PASS | Versioned portable file, explicit partial chains, per-level ranges, bounds and rejection of truncated fixture prefixes. Prior TGA and legacy material references continue through their existing path. |
| T3 | PASS | Offline ETC1S, UASTC and Zstandard cases in RGB/RGBA, external/data-URI/embedded resources, optional core fallback, unchanged reimport and invalid assets. The controls cover invalid DFD, transfer, compression framing, sizes and texture type. |
| T4 | PASS | M4 Metal BC7 and Apple OpenGL 4.1 RGBA8, with Metal forced RGBA8 and shared image identity across samplers. Native compressed OpenGL on BPTC hardware has no local GPU result. |
| T5 | INCOMPLETE | Five explicit authored mips sampled in both Apple backends, separate sRGB/linear and alpha controls, and clearcoat, packed and normal textures in the integration scene. Pattern-specific angular errors for natural normals, broader material combinations and anisotropic sampling remain open. |
| T6 | INCOMPLETE | Manifest pins the cooking policy, streaming publication and package closure; Metal BC7, Apple OpenGL fallback and forced Metal fallback run offline from relocated Release. Hazelnut opened and displayed the gallery. Live click-through reached no verified import or Inspector edit, save or undo/redo. |
| T7 | INCOMPLETE | Offline negative cases, explicit GPU LOD, material audit and rendering smoke. The complete expanded corpus, owner visual acceptance and all targeted application comparisons remain independent gates. |
| T8 | INCOMPLETE | Three matched M4 samples show 75.07% lower Metal-reported texture allocation and lower peak RSS in the native compressed mode. The run does not isolate transient allocator residency, upload duration or presentation bottlenecks. |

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
