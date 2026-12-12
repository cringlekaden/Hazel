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

`native` uses the current desktop/driver. macOS accepts only this profile: run both configurations with `--profile native`, using the real Apple OpenGL driver. The generated `MacOSQualification` aggregate builds applications, service/SDK checks and the maintained regressions. Its runner also prepares a private copy of the committed UI tutorial and requires positive authoring evidence. Linux `gl41` forces Mesa 4.1/GLSL 410; `software` uses llvmpipe with two workers. Windows `software`/`gl41` use an isolated checksum-pinned test driver, never included in game packages. Headless Linux example:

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

Build the UI fixture scripts in a private copy. On Linux, run

```sh
tutorial_check=$(mktemp -d /tmp/Hazel-tutorial-check.XXXXXX)
# The archive excludes working-tree drafts.
git archive HEAD:tests/fixtures/Tutorial | tar -x -C "$tutorial_check"
python3 scripts/hazel.py script-build "$tutorial_check/Tutorial.hproj" --config Release
HAZEL_FINAL_UI_PROJECT="$tutorial_check/Tutorial.hproj" \
HAZEL_SAVE_ROOT="$tutorial_check/private-saves" \
python3 scripts/hazel.py test --config Release --profile gl41
```

The native check makes another private project copy, selects `UI Tutorial.hazel` there, edits the actual Inspector, interleaves property/structural Undo, instantiates a prefab, saves/reopens and repeats Play/Stop/exit. It does not rewrite the original startup scene. With the selector present, the Python runner requires the exact native tutorial PASS marker; a skipped hook cannot count as qualification. Windows and Linux CI select this hook in the Release GL4.1 suite after Release scripts are ready.

## Canonical CI

The [workflows](../.github/workflows) run independently on master and feature/3d-foundations pushes, pull requests and manual dispatch. Each uses one Release configuration by default. Select Debug manually for diagnosis. Reproduce the stages in a clean recursive checkout with the platform prerequisites.

```sh
python3 scripts/ci.py build Release
python3 scripts/ci.py test Release
# Windows and Linux only, after the tests
python3 scripts/ci.py package Release
```

Windows Server 2022 and Ubuntu 24.04 run the CPU suite, game models and workflows, software graphics and GL 4.1 graphics including tutorial authoring. Extracted package checks exercise both profiles. On the Apple Silicon Xcode 27 runner, CPU, service and managed tests run independently of graphics. Both product launchers must reject conflicting backend requests. The job probes basic Metal queue submission, Metal 4 support, MetalFX temporal support, OpenGL shader compilation and the accelerated pixel format required by GLFW separately. The Apple paravirtual GPU can expose a basic context without a usable accelerated drawable. Each available backend must launch both products explicitly. An unavailable backend leaves that gate open. Hosted results cannot qualify hardware performance or visual quality.

Jobs share pinned SDK and generator caches and use Premake's existing bounded parallel builds. Compiler objects remain local to each job. Only trusted successful Release validation reaches preview upload. Check the summary for the command that failed.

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

Sheet/image/scene arguments are asset-relative; use a disposable project for write commands. `slice-sheet` refuses existing files; normal edits should preserve region IDs in Hazelnut. `measure-scene` is a **maintainer CPU diagnostic**: metadata parse, ten YAML dirty snapshots and one hundred exact authored snapshots. It does not measure GPU rendering, whole frames or interactive editor-open latency. `--contract` is the internal creation readiness handshake; `--import-contract` identifies the matching native asset importer. Native import records supported semantics and acceptance rules.

The existing `import-glb` and `reimport-glb` command aliases remain available.
The glTF capability matrix lists supported assets and encodings.
The [texture compression fixture](../tests/fixtures/TextureCompression/README.md)
shows how to create, inspect and export an authored-mip project.
For mesh-only scenes, `measure-scene --resolve` also measures native CPU
asset validation. Scene resources that need a graphics context require
an application run.

SpriteAssetAudit validates package metadata and dependencies during packaging.

## Troubleshooting

| Symptom | Action |
| --- | --- |
| Missing pkg-config module/compiler/targeting pack | Install the named prerequisite from [getting started](getting-started.md#prerequisites-installed-by-you); setup never installs system packages |
| Script readiness rejects selected Mono | Inspect the explicit prefix/missing-file list; provide compiler + 4.7.2 reference profile, not only a runtime. `HAZEL_MONO_SDK` is authoritative; it is not silently replaced |
| Editor tools not found | Select the source checkout root, not bin/Resources. Build the editor's configuration and run `python3 scripts/hazel.py authoring-preflight --config Debug --operation scripts` (or Release). Export separately needs prepared Release products; see the Mac SDK workflow |
| Project script class/module missing | Build matching project scripts; inspect Console, descriptor ScriptModulePath and typed field/class diagnostics. `run` does not compile |
| Wrong/missing resource after relocation | Keep the complete archive layout; inspect `LAUNCH.txt`, Resources/mono roots and project-relative references. Do not add a source-tree fallback |
| GLFW cannot open display | Provide X11/Xwayland or Xvfb; retain `-noreset` for repeated CI client lifecycles |
| Unsupported GL feature | Report GPU/driver/version and effective capabilities; GL4.1 minimum does not make every optional sample/line/debug feature available |
| Save/open/asset replacement rejected | Preserve original bytes/draft; use the operation's diagnostic and explicit repair/reload workflow. Do not delete profile or save directories |

Compiler/test logs are in the invoking terminal and `build/testing/logs/`; game/package evidence uses `build/testing/games/` and `build/testing/packages/`. Check the **first failing CI step** before diagnosing skipped later gates. Report a minimal reproduction using [Contributing](../CONTRIBUTING.md).

## Experimental Metal shader resources

Use the [Mac prerequisites](getting-started.md) and build the Release applications through Premake. The build stages matching shader libraries beside each executable. Use explicit `--metal` when checking native changes and `--opengl` for the Apple compatibility path. Keep the staged resources together when [packaging](packaging.md).
