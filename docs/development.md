# Development, testing and troubleshooting

Use [setup/build](getting-started.md), [settings/resources](settings-and-resources.md) and the [dependency ledger](platforms-and-dependencies.md). Premake is the build system; builds are incremental with **two compiler jobs**. Keep Debug/Release outputs and platform caches separate.

Mac CLI builds use checkout-local `build/DerivedData`, isolating disposable
qualification checkouts from the canonical workspace and global IDE settings.
Xcode GUI builds use the IDE-selected location. Both use configuration-specific
intermediate directories. Switching Debug/Release should
retain each configuration's native objects. Generated project files remain
Premake-owned; do not maintain separate manual build-setting fixes in them.

## Iterate on a change

Build the affected configuration with `python3 scripts/hazel.py build --config Debug --tests` (Windows: `python`). Run a focused existing check for the changed behavior before milestone qualification. `hazel.py test --only Renderer2DSmoke` selects a maintained check; `--only` is repeatable. `--suite cpu` selects the display-free subset. Both report excluded coverage explicitly and do not qualify the full suite.

Useful targets include `MigrationGameUIModelSmoke` (CPU layout/routing), `MigrationTypographySmoke` (CPU shaping), `MigrationFontSmoke` (font admission/pages), `MigrationSceneSmoke` / `MigrationSceneGPUSmoke` (scene/managed/serialization), `MigrationRuntimeSessionSmoke` (session transitions) and `MigrationEditorSmoke` (actual authoring/history). Direct graphics/managed invocations need the runner's Resources, Mono, private project and fixture arguments; inspect [the runner](../scripts/internal/tests.py) instead of launching with the checkout as writable cwd. The [typography fixture guide](../tests/fixtures/typography/README.md#run-the-cpu-check) gives a complete display-free invocation.

For milestone checks after a completed implementation:

```sh
python3 scripts/hazel.py build --config Debug --tests
python3 scripts/hazel.py test --config Debug --profile native
python3 scripts/hazel.py build --config Release --tests
python3 scripts/hazel.py test --config Release --profile gl41
```

`native` uses the current desktop/driver. macOS accepts only this profile: run both configurations with `--profile native`, using the real Apple OpenGL driver. The generated `MacOSQualification` aggregate builds applications, service/SDK checks and the maintained regressions. Its runner also prepares a private committed Sandbox tutorial and requires positive authoring evidence. Linux `gl41` forces Mesa 4.1/GLSL 410; `software` uses llvmpipe with two workers. Windows `software`/`gl41` use an isolated checksum-pinned test driver, never included in game packages. Headless Linux example:

```sh
xvfb-run -a -s '-screen 0 1600x1000x24 -noreset' python3 scripts/hazel.py test --config Debug --profile software
```

Do not overlap build/test campaigns or modify the user's examples/profile/saves. Existing test runners create private working directories; set isolated application/save roots for manual probes. Automated checks, physical GPU/controller/DPI use and competent-reader typography acceptance remain separate evidence.

Mac package qualification also runs the actual products' bounded `--smoke-test`
diagnostic: 60 normal frames with engine draw submissions, an accepted ordinary
close request and complete teardown. It requires explicit absolute `HAZEL_DATA`
and `HAZEL_SAVE_ROOT`; missing storage or a blocked document guard fails. This
does not simulate gameplay or prove physical dialogs/clipboard. The separate
rendering regressions check pixels/picking. See [bundle qualification](packaging.md#macos-bundle-qualification).

## Tutorial authoring qualification

Build matching Sandbox scripts first. Select a **private tracked copy** of Sandbox for local work; never regenerate the owner's startup scene. For example, on Linux:

```sh
tutorial_check=$(mktemp -d /tmp/Hazel-tutorial-check.XXXXXX)
# The archive excludes working-tree drafts.
git archive HEAD:examples/Sandbox | tar -x -C "$tutorial_check"
python3 scripts/hazel.py script-build "$tutorial_check/Sandbox.hproj" --config Release
HAZEL_FINAL_UI_PROJECT="$tutorial_check/Sandbox.hproj" \
HAZEL_SAVE_ROOT="$tutorial_check/private-saves" \
python3 scripts/hazel.py test --config Release --profile gl41
```

The native check makes another private project copy, selects `UI Tutorial.hazel` there, edits the actual Inspector, interleaves property/structural Undo, instantiates a prefab, saves/reopens and repeats Play/Stop/exit. It does not rewrite the original startup scene. With the selector present, the Python runner requires the exact native tutorial PASS marker; a skipped hook cannot count as qualification. CI selects this hook in each platform's Release GL4.1 suite after Release scripts are ready.

## Canonical CI

[C/C++ CI](https://github.com/cringlekaden/Hazel/actions/workflows/c-cpp.yml) is the single maintained workflow. It runs on **push to master**, **all pull requests**, and **manual dispatch**. Topic pushes alone do not duplicate a PR's full builds. For a feature checkpoint without a PR, dispatch once from Actions → C/C++ CI → Run workflow, selecting the branch, or:

```sh
gh workflow run c-cpp.yml --ref feature/runtime-ui-hardening
```

Linux and Windows remain separate jobs; their existing identities are retained:

- **Windows Debug, Release and extracted binaries** (`windows-build`).
- **Linux Debug, Release and extracted binaries (Ubuntu 24.04)** (`linux-build`).
- **macOS arm64 builds and CPU/service/managed subset** (`macos-build`), on the explicit `xcode-27` preview runner. It builds Debug/Release at deployment target 27.0. This does not qualify Apple GPU rendering or interactive desktop behavior; those remain local gates. No self-hosted runner or older deployment floor is substituted.

### Coverage retained and added

| Coverage, on both OSes | Before consolidation | Canonical workflow |
| --- | --- | --- |
| Debug / Release native products + tests | Both workflows built both, sometimes duplicating PR builds | One sequential two-job-compiler build per configuration/platform |
| General Debug software regressions | Main + editor workflows | Retained |
| General Release software regressions | Main | Retained |
| General Release GL4.1 regressions | Editor workflow | Retained in main |
| Native tutorial authoring | Hook unselected; runtime tutorial checked separately | **Added explicit selector + required positive evidence** in Release GL4.1 |
| Managed models, native game rules, example scripts | Main; five projects, both configurations | Retained |
| Real editor/history/prefab and source-game checks | General/source-game suites | Retained |
| Relocated applications, checksums/notices/native and managed closure | Main software + GL4.1 | Retained |
| Five relocated game packages, source/SDK/GAC-hidden runtime | Main software + GL4.1 | Retained; all five downloadable after gates |

The general runner currently executes 18 sequential executables; managed models and native example-game checks are additional layers. Counts in dated milestone records describe their revisions. Product artifacts upload **after all qualification steps in their platform job**; testing evidence uploads on failure too. Select successful whole runs for downloads. A skipped downstream gate is not a pass, and one successful platform job is not success for the other.

`editor-usability.yml` is retired. Its old check names were **Linux Debug / Release, bounded editor checks** and **Windows Debug / Release, bounded editor checks**. A read-only API inspection on 2026-10-28 found master and `feature/runtime-ui-hardening` unprotected and no repository rulesets; no settings were changed. Administrators using an external/other-branch policy that requires either retired check must replace it with the corresponding retained job above. Generation of VS projects is local configuration evidence, not Windows compilation.

## Native tools

Run `bin/Debug-linux-x86_64/HazelProject/HazelProject --help` after building (Windows: `bin/Debug-windows-x86_64/HazelProject/HazelProject.exe`). Maintained commands:

```text
create --name NAME --identifier ID --destination FOLDER --templates FOLDER
validate PROJECT.hproj
import-gltf PROJECT.hproj SOURCE.gltf|SOURCE.glb ASSET_FOLDER [--scene INDEX]
reimport-gltf PROJECT.hproj ASSET_FOLDER/Import.himport
slice-sheet ASSETS_ROOT SHEET IMAGE TILE_SIZE
add-clip ASSETS_ROOT SHEET NAME DURATION ORDINALS_CSV
set-region ASSETS_ROOT SHEET REGION_ID X Y WIDTH HEIGHT NAME
measure-scene PROJECT.hproj SCENE_ASSET [--resolve]
```

Sheet/image/scene arguments are asset-relative; use a disposable project for write commands. `slice-sheet` refuses existing files; normal edits should preserve region IDs in Hazelnut. `measure-scene` is a **maintainer CPU diagnostic**: metadata parse, ten YAML dirty snapshots and one hundred exact authored snapshots. It does not measure GPU rendering, whole frames or interactive editor-open latency. `--contract` is the internal creation readiness handshake; `--import-contract` identifies the matching native asset importer. [Native import](design/3d-import-stage2.md) records supported semantics and acceptance rules.

The existing `import-glb` and `reimport-glb` command aliases remain available.
The [glTF capability matrix](design/gltf-capabilities.md) lists supported assets and encodings.
The [texture compression example](../examples/TextureCompression/README.md)
shows how to create, inspect and export an authored-mip project.
For mesh-only scenes, `measure-scene --resolve` also measures native CPU
asset validation. Scene resources that need a graphics context require
an application run.

`SpriteAssetAudit` is the native package metadata/dependency authority, invoked by packaging; it is not an alternative authoring path. Historical Lightkeeper generators and migration comparison tools are described in [history](history.md#historical-tools), not required by setup/build/export.

## Experimental Metal shader resources

![Native Metal Renderer2D world and screen UI offscreen readback](images/metal-renderer2d-readback.png)

Native Apple M4 offscreen rendering of the example. Window presentation and
physical input are separate [M3 qualification gates](design/metal-m3.md).
The historical M2-C window capture remains in its integration record.

On `feature/3d-foundations`, Nutella can explicitly request Metal 4 through Automatic when available; explicit backend overrides remain supported.
**M3 is locally qualified on Apple M4**, including independent coverage/IDs,
cross-backend comparisons, Debug/Release native 1×/2× lifecycle, real Nutella OS
input/camera and an extended visible session. Windows/Linux/Intel execution is
not established by these results. The approved
[shared line contract and evidence](design/metal-m3-deterministic-lines.md)
intentionally replace legacy OpenGL smoothed-line output.
**M4 is locally qualified on Apple M4** for cooked meshes/materials and prepared PBR/IBL through the existing Renderer3D path. See [M4 numerical, native runtime and timing evidence](design/metal-m4.md).
Hazelnut and ordinary Nutella launches still default to OpenGL.
Requires Metal 4 Apple Silicon, native arm64 macOS 27+, Xcode and the optional
Apple Metal Toolchain. Follow [build prerequisites](getting-started.md) first.
To check out this development branch, use
`git clone --branch feature/3d-foundations --recurse-submodules https://github.com/cringlekaden/Hazel.git`.

Build the player and produce artifacts from the canonical GLSL offline:

```sh
python3 scripts/hazel.py build --config Debug
python3 scripts/macos/metal_shaders.py --config Debug --build --output Hazel/Resources/shaders/metal
HAZEL_RESOURCES="$PWD/Hazel/Resources" python3 scripts/hazel.py run Nutella --config Debug --metal-renderer2d --project examples/Sandbox/Sandbox-Renderer2D.hproj
```

Use `Release` consistently for Release. The content-only example includes
animated textured sprites, translucent overlaps, a circle, Unicode MSDF world
text and a screen-space button. Click the button or use Tab to inspect focus.
Add `--inspect-camera` for RMB + WASD/Q/E movement, Home reset and Escape release;
the inspector uses the same Renderer2D text path. Close normally to drain work.
`--metal` selects the native backend; `--metal-renderer2d` remains an alias for existing commands. The older temporary `--metal-quads` flag is removed.
For the qualified 3D example, use the same command with `--metal --project examples/RenderingReference/RenderingReference-IBLQuality-Photo.hproj`.

![Native Metal Nutella PBR/IBL with mixed world 2D and screen UI](images/metal-m4-player.png)
`HAZEL_METAL_TRACE=1` prints completion, presentation, timing and memory counters.
A completed command or zero presentation timestamp does not prove visible output.

| Capability | Metal runtime status |
| --- | --- |
| Normal 20,000-quad batches, texture-slot flushes, ordered mixed runs | Implemented; native offscreen gates |
| Tinted/textured sprites, circles, MSDF font/atlas pages | Implemented; native numerical comparisons |
| Lines | Shared expanded triangles, analytical pixel-area AA, physical-pixel widths, exact signed picking; independent/native offscreen gates |
| Source-over RGB/alpha, clipping, passive picking, signed IDs | Native numerical and OpenGL comparisons |
| World HDR/Neutral/exposure, screen UI, display conversion | Locally qualified M4 shared 3D/world 2D/screen UI path |
| Cooked static meshes/submeshes, material maps, one direct key, prepared PBR/IBL | M4 locally qualified: numerical/visual parity, Debug/Release native windows ([record](design/metal-m4.md)) |
| Hazelnut Metal editor / ImGui | M5 **PASS — Apple M4 local qualification**, Debug/Release, multiple detached windows on one display ([gates and evidence](design/metal-m5.md)) |
| Production native color compute pass | Focused render→compute→render/readback and lifetime gates pass; no new rendering effect or generalized scheduler |
| Metal application/game packaging | M6 implementation and qualification in progress; [exact gates and results](design/metal-m6.md) |

For explicitly selected Hazelnut Metal integration on this branch, produce the shaders above,
then launch the staged editor (its staged resources include the editor icons):

```sh
python3 scripts/hazel.py run Hazelnut --config Debug --metal --no-restore --project examples/RenderingReference/RenderingReference-IBLQuality-Photo.hproj
```

An explicit Automatic request selects an available native Metal 4 device on supported Apple Silicon/macOS; OpenGL remains the default pending native qualification. The pinned ImGui core/GLFW/OpenGL backends are unchanged;
M5 backports the official Metal 4 renderer with Hazel-owned queue/slot/consumer
retirement. This branch has local M5 qualification on Apple M4; it is not a release.
See the [M5 record](design/metal-m5.md) for tested configurations, failed attempts
and the explicit platform/execution limits. [M6](design/metal-m6.md) separately
tracks application packaging and platform readiness.

Targets remain single-sample RGBA32F / R32Sint / Depth32Float, 1..4096 per axis,
at most 8,388,608 pixels. Submitted attachment generations retire after GPU
completion and feedback. Window output omits full-frame CPU readback.
RGB8 font atlases expand to native RGBA8; RGBA8 linear/sRGB and generated RGBA32F
textures support alpha; prepared BRDF inputs use RG32F and accepted RGB cubes expand to RGBA32F without reducing radiance precision. Every prepared cube mip uploads explicitly. Ordinary nearest/linear/mipmap sampling and repeat,
clamp or mirrored-repeat use immutable texture versions. Mips generate on the
native queue before first sampling. Renderer2D line widths are physical framebuffer
pixels (default 2), including fractional and wide strokes; the raw backend native
line-width limit does not constrain them. Lines have butt caps and no implicit
joins. Rectangles are four independent segments, with source-over corner overlap.
Transparent/numerically zero-coverage fragments claim no IDs; passive masks keep
the earlier ID. UI logical scaling changes endpoint positions, so callers wanting
a logical-pixel width explicitly multiply by the backing ratio. This intentional
OpenGL output change preserves the existing acceptance thresholds and legacy
captures. Native 1×/2× presentation and lifecycle are qualified on the recorded Apple M4 host.

The producer reuses valid packages and rebuilds stale/corrupt ones. Generated
`.hzmetal` packages contain validated libraries; runtime needs no developer
compiler or GLSL/MSL source. Place them under the configured resource root's
`shaders/metal` directory. M2-C versions the artifact profile to reject stale
final-output orientation in source-free packages. Regenerate older packages.
On this branch macOS packaging produces and validates the ten engine artifacts
and `ImGui.metallib` offline, then includes them in both bundles. It does not
select Metal by default. Source launches still require the production command
above and staging its output under `Resources/shaders/metal`. Application
packaging acceptance is tracked separately in [M6](design/metal-m6.md).

The existing offscreen and native window runners reuse M2-B4 fixtures and M1's
window/lifetime tests (use fresh output directories):

```sh
python3 scripts/macos/metal_m3.py --config Debug --build --resources Hazel/Resources --output build/metal-m3-offscreen-debug
python3 scripts/macos/metal_m1.py --config Debug --build --renderer2d Hazel/Resources --output build/metal-m3-window-debug
python3 scripts/macos/metal_m1.py --config Debug --renderer2d Hazel/Resources --hidpi --output build/metal-m3-window-debug-2x
```

The native runner requires an unlocked console. `--hidpi` temporarily selects an
advertised native 2× display mode and restores the original mode. Only the
explicit Metal framebuffer profile implements asynchronous readback operations;
existing OpenGL framebuffer workflows are unchanged. Historical
[B1 artifacts](design/metal-m2b1.md), [B2 sampling](design/metal-m2b2.md),
[B3 ordered flushes](design/metal-m2b3.md) and [B4 ownership](design/metal-m2b4.md)
records describe those earlier qualified revisions.


## M6 production-readiness checkpoint

The [M6 record](design/metal-m6.md) and [machine-readable matrix](design/metal-m6-results.json)
separate native Apple M4 Debug/Release, extracted dual-backend app packages,
clean-source onboarding, hosted CPU/build CI, Windows/Linux software checks and
unavailable physical Intel HD 4000. Its feature-branch baseline Actions run is
[44168056768](https://github.com/cringlekaden/Hazel/actions/runs/44168056768).
[M6 candidate run 44212291235](https://github.com/cringlekaden/Hazel/actions/runs/44212291235)
tests `35e4f4116cba7bc57a12e4451bdf293acc2c5cf3` and is in progress at handoff.
The owner requested no wait for CI; its results remain unverified.
Master's badge and master push/PR/manual workflow policy are unchanged.

The existing matched runtime benchmark also records process-to-scene-ready startup,
CPU loop pacing and resource/RSS observations. GPU timer-query and Metal feedback
intervals have different presentation-synchronization boundaries; production HDR
formats also differ. Compare the recorded scopes and sample counts before drawing
performance conclusions; no backend speedup is established by these observations.

## Troubleshooting

| Symptom | Action |
| --- | --- |
| Missing pkg-config module/compiler/targeting pack | Install the named prerequisite from [getting started](getting-started.md#prerequisites-installed-by-you); setup never installs system packages |
| Script readiness rejects selected Mono | Inspect the explicit prefix/missing-file list; provide compiler + 4.7.2 reference profile, not only a runtime. `HAZEL_MONO_SDK` is authoritative; it is not silently replaced |
| Editor tools not found | Select the source checkout root, not bin/Resources. Build the editor's configuration and run `python3 scripts/hazel.py authoring-preflight --config Debug --operation scripts` (or Release). Export separately needs prepared Release products; see the [Mac SDK workflow](design/macos-port.md#source-sdk-integration-repair--2026-10-29) |
| Project script class/module missing | Build matching project scripts; inspect Console, descriptor ScriptModulePath and typed field/class diagnostics. `run` does not compile |
| Wrong/missing resource after relocation | Keep the complete archive layout; inspect `LAUNCH.txt`, Resources/mono roots and project-relative references. Do not add a source-tree fallback |
| GLFW cannot open display | Provide X11/Xwayland or Xvfb; retain `-noreset` for repeated CI client lifecycles |
| Unsupported GL feature | Report GPU/driver/version and effective capabilities; GL4.1 minimum does not make every optional sample/line/debug feature available |
| Save/open/asset replacement rejected | Preserve original bytes/draft; use the operation's diagnostic and explicit repair/reload workflow. Do not delete profile or save directories |

Compiler/test logs are in the invoking terminal and `build/testing/logs/`; game/package evidence uses `build/testing/games/` and `build/testing/packages/`. Check the **first failing CI step** before diagnosing skipped later gates. Report a minimal reproduction using [Contributing](../CONTRIBUTING.md).


## Renderer verification tiers

Use the [backend policy guide](backend-selection.md) and
[current checkpoint](design/metal-default-qualification.md). Ordinary iteration
can build affected Premake targets and select maintained tests:

```sh
python3 scripts/hazel.py build --config Release --tests --target MigrationSceneFoundationSmoke
python3 scripts/hazel.py test --config Release --only SceneFoundationSmoke
```

Explicit `--only` reports that global launcher/SDK/authoring acceptance checks are
not executed. Full and CPU suites retain them. The `graphics` partition runs the ten maintained graphics executables; it must be paired with the eight CPU executables for full coverage. No selected executable loses its
assertions, independent oracles or fixtures. Test setup/per-executable wall times
are saved under `build/testing/logs/*-timings.json`; package/product launches have
separate logs. Use fresh evidence directories.

On an unlocked native Apple Silicon desktop:

```sh
python3 scripts/macos/qualify_renderer.py --tier fast --config Release --output build/renderer-fast
python3 scripts/macos/qualify_renderer.py --tier integration --config Release --output build/renderer-integration
python3 scripts/macos/qualify_renderer.py --tier full --output build/renderer-full
```

Fast builds the policy regression and both applications. Integration builds once,
then runs maintained OpenGL, M3/M4 numerical, shader/cache/source-free, M5 editor/
compute/lifetime and both-backend/Automatic product checks. Full defaults to both
Debug and Release, adds native 2x, extended 3D lifecycle and complete relocated
Release packages. Exhaustive GPU/lifecycle work is explicitly selected with Full;
it is not required for every edit. Clean source acquisition and Windows/Linux/
hosted macOS CI remain separate full qualification requirements. Windows/Linux CI runs Debug CPU/policy checks immediately after the Debug build, then the graphics partition, before Release and packaging. Release still runs the full suite. This preserves all 18 executables without repeating the Debug CPU partition. Hosted macOS keeps its CPU subset. These local tiers do not
claim unexecuted CI jobs or unavailable hardware.

The runners keep native GPU launches serial. Independent read-only comparisons
use two worker processes (`--comparison-workers 1` restores serial comparison),
with unchanged numerical calculations, exact ID checks, frozen references and
all capture cases. Corruption, cold-producer and source-free tests intentionally
retain their independent setup rather than borrowing artifacts that would mask
those failures. GPU traces remain explicitly selectable with `metal_m1.py --capture`.
No fixed endurance wait was shortened.

For diagnostic timing with FP32 display attachments on both backends:

```sh
python3 scripts/macos/metal_m4_runtime.py --config Release --resources bin/Release-macos-arm64/Hazelnut/Resources --matched-formats --output build/renderer-fp32-timing
```

This uses the same authored photographic scene/camera/quality and common CPU-loop
boundary. Depth formats and GL elapsed-query versus Metal whole-commit timing
boundaries still differ: do not label those GPU observations a backend speedup.
Ordinary application target formats remain unchanged.


### XeGTAO qualification

The native Metal 4 XeGTAO implementation, controls and separate demonstration
scene are described in the [contact study](../examples/RenderingReference/README.md#xegtao-contact-study-metal-4).
The [implementation record](design/xegtao.md) distinguishes focused native checks
from complete feature acceptance. Offline shader production also emits
`DepthPBR.hzmetal` and `XeGTAO.metallib`; exported Metal applications load those
artifacts without developer shader compilers. The Intel MIT notice ships with
the shader resources and distribution licenses.

Focused native checks (after building the maintained test targets and artifacts):

```sh
python3 scripts/macos/xegtao.py --config Debug --resources Hazel/Resources --output build/xegtao-debug-fresh
python3 scripts/macos/xegtao_benchmark.py --config Release --resources Hazel/Resources --project examples/RenderingReference/RenderingReference-XeGTAO.hproj --output build/xegtao-benchmark-fresh
```

The benchmark serializes AO off and all four presets at 720p/1080p, excludes
warmup/tail samples, and requires positive presentation timestamps for GPU data.
Do not run other native qualification or change display modes concurrently.
`HAZEL_TEST_EXAMPLE_REVISION=<commit>` optionally selects an explicitly logged
private example snapshot for regressions; it never changes the working examples.
Use it only when reproducing a declared input baseline, and record the selected
commit separately from the tested engine tree.

### Runtime BRDF maintenance

The current GGX model ships `Hazel/Resources/BRDF/GGX-MS_v2.hlight` and its
provenance JSON. Runtime and environment preparation never silently rebake it.
Maintainers can generate a **new output** with the native `HazelProject
prepare-runtime-brdf OUTPUT.hlight 256` command (after building HazelProject);
existing outputs are refused. A new active version requires independent numerical
qualification and intentional visual-change evidence. Historical environment
LUTs, bake identities and frozen references remain immutable. See the
[GGX model record](design/ggx-multiscattering.md).
