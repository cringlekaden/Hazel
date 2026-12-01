# Editor authoring milestone

> **Historical scope — marked 2026-10-28.** This record describes its named checkpoints, including features absent or pending then. It is not current setup, support status or a new feature roadmap. Use the [current guides](README.md) and [history index](history.md).

Historical milestone record: commands, counts and download evidence below describe
its original checkpoint. For current prerequisites, command semantics, Release
export and snapshot/download selection, use [Getting started](getting-started.md).
Current runtime UI and tutorial are linked from [the root README](../README.md).

Baseline: feature/example-games, 45cac43. MeadowRun and Skybound run on the user's Windows AMD machine. No new hardware verification is implied.

## Audit and implementation order

Source is authoritative. Scene owns registry, UUID map and authored fields. Entity is a borrowed observation; Copy keeps UUIDs for Play but clears physics/native owners. Duplicate creates a new UUID. SceneSerializer stages all resources before commit and uses atomic writes. Managed handles belong to the active Mono domain; serialized authored metadata contains no domain pointers. RuntimeSession owns transitions and cancels them at Stop. Dynamic physics is synchronized between callbacks and physics steps, but managed iteration was over the live registry and managed cleanup had no OnDestroy callback.

Projects stage scene/assembly/browser before replacing the session. Paths resolve against explicit project asset roots; legacy absolute resources are readable but cannot be exported. There is no asset database or hierarchy. Existing prefab-like content is fixed named entities. Skybound's fit camera expands the visible height while its ground remains at an authored Y and nine-unit pipes extend below it. MeadowRun has one expedition scene. Existing ImGui settings are in platform user data, seeded once from resources; preserve this migration and existing layout. Script inspector exposes only floats and a free-form class name. Project New is an in-memory object, not a creation workflow. The canonical Premake Python command already owns managed compilation, build locks, atomic assembly deployment, dependency closure and transactional packages. Tests include real Application/ImGui and platform desktop input, plus Linux/Windows Debug/Release and extracted archives in CI.

Order: shared process/toolchain discovery and authoring services; preferences/project configuration and responsive jobs; bounded single-entity prefab and callback-safe lifecycle; editor workflows; example migration/presentation/levels; service/UI/platform/package verification; review and push.

## Navigation and scopes

File: New/Open/Recent projects, Save project, scene operations. Project: Settings, Create Script, Build Scripts, Export Game, Open Folder, Reload Scripts. Edit: Preferences. Content Browser: assets and prefab inspection. Entity inspector: class chooser, authored fields, Create Prefab. Prefab inspector: detached entity properties, dirty/save, transform and Instantiate. View > Console: shared logs, diagnostics and structured operation status.

Preferences follow the user: external editor, SDK, Python, UI scale, collider visibility and recents, versioned under platform user data/Hazel/Hazelnut. Project descriptor: portable display name, startup scene, assets and assembly. Existing descriptors default to version 1. Layout remains in the existing imgui.ini; no new workspace taxonomy. Writes occur on explicit Save/Apply, not every frame. Capabilities are read-only. No machine paths in descriptors.

## Bounded scope

Single-entity detached prefabs reuse scene serialization, reject native scripts and external entity references; self references remap to each instance. No hierarchy, nested prefabs, inheritance, variants or propagation: these require an asset identity/dependency system and are deferred. A typed prefab field is a managed value with a serialized project-relative reference, never an opaque unvalidated string presented as an asset. Managed gameplay remains C#. The editor generates a concise sample and opens sources in the configured application.

Native compilation/export targets the host only, using a configured source SDK. Packaged editing/Play needs no SDK/Python; builds and exports do. SDK discovery now uses an explicit override, an optional application metadata locator, or the exact supported development executable layout; no cwd inference, drive scan, installation or cross-compilation. See [the A1/A2 correction record](design/editor-usability-a1-a2.md#focused-correction-after-linuxwindows-feedback) for SDK files, readiness and reset semantics. Cancellation is deferred for compiler/export jobs because terminating arbitrary build children can leave compiler state; shutdown joins jobs and the UI explicitly states this. Discovery probes time out after five seconds. Every export performs canonical incremental Release builds of engine/runtime and project scripts before packaging.

## Python contract

Priority: explicit Preferences path (invalid means error); intentional SDK tooling interpreter; OS candidates in stable order; PATH supplement. Linux: /usr/bin/python3, /usr/local/bin/python3, supported /opt/python version installations then PATH. Windows: registered PythonCore HKCU then HKLM (64 then 32 bit views, version keys descending), known installer directories descending version, then PATH; WindowsApps aliases rejected. Probe is isolated, bounded to five seconds, requires Python >=3.9 and standard subprocess/pathlib/json functionality, returns real executable and version. Every operation revalidates; diagnostics show source/path/version. Invocation is absolute with separate arguments and explicit cwd. SDK/tool prerequisites are separate diagnostics. No environment mutations unless canonical toolchain requires them.

## Delivered authoring operations

- **File > New Project**: display name, technical identifier, new destination folder, Browse parent, file summary, readiness, Create and Open. A failed build leaves the current project/session and destination unchanged. Destination must not exist. Starter includes camera/text, source example, canonical Premake, and Debug assembly. The shared CLI is `hazel.py new-project --name ... --identifier ... --destination ...`.
- **File > Open Project / Recent Projects**: staged project replacement; missing recent entries are disabled and can be removed. Scene operations and Exit offer Save/Discard/Cancel when authored content would be discarded. Window close uses the same guard. Tool jobs exclude project replacement.
- **Project > Project Settings**: portable display name, read-only technical build identifier, assets folder, startup scene chooser and compiled assembly chooser. Validate/stage the scene, save atomically and reopen through the existing project loader; failed application restores the descriptor/session. Stop Play before applying.
- **Properties > Create Prefab** (also entity context menu): choose a new project asset path or browse its folder. **Content Browser** labels prefabs; click one for **Prefab Inspector**, edit standard components/fields, Save, set initial transform, Instantiate and Select. Drag a prefab onto Viewport to instantiate its authored transform; inspector placement applies to Instantiate and Select. Instances are detached; prefab saves affect future instances only. Invalid/unsupported data is rejected before mutation.
- **Project > Create Script**: class and namespace validation, minimal C# lifecycle/Instantiate/Destroy sample, Create and Open. Select a `.cs` in Content Browser or **Properties > Open Script** to edit. **Properties > Script > Class** lists compiled classes; numeric, bool, vector, entity and typed prefab fields have authored controls. Use C# default clears an override. Unset controls do not claim to show constructor defaults. Unsupported managed types are not advertised.
- **Project > Build Scripts**: preflight, Debug build, streamed diagnostics, automatic assembly reflection/reload when done. Compilation and canonical atomic deployment retain valid assemblies on failure. Stop Play first. CLI uses the same `script-build` service.
- **Project > Export Game**: active project, host platform x64, Release, destination browse, package name, readiness and Export. Orchestrates incremental Release engine/runtime and project scripts, validates resources/assemblies/native closure, publishes the completed archive transactionally. Open Output Folder shows resulting archives/checksums. CLI shares `editor-export`, which calls the existing build/script-build/package implementations under one lock. No second packaging implementation.
- **Edit > Editor Preferences**: machine Python executable with Browse, Auto-detect and Validate; source/configured status, actual path/version/errors; Hazel source SDK override with effective location/source/status, Browse, Validate/Refresh and Use Automatic; external editor; UI scale and collider overlay; Apply and Save and Reset. Detected renderer vendor/device/limits are read-only. Packaged editing/Play remains available without development tools.
- **View > Console**: unified Core/App/Managed/Authoring logs and separate tool stdout/stderr with timestamped selectable summaries, wrapped multiline details, severity/source filters, substring search, Copy > selected/visible and Clear. Ctrl-select collects rows; Ctrl+C copies selected filtered output. Auto-scroll pauses on manual upward scrolling; Latest resumes. Native capture defaults to Info; Console Settings can change admission and explicitly save it. Filters cannot recover records below capture level. Old Output docking settings migrate in memory without overwriting layouts. Failure/status links remain visible when Console is hidden and never steal field focus.
- **Operation details**: actual stage/elapsed time, project/request/Python/SDK snapshot, exit/outcome and accepted build/export artifact; Show operation messages, Copy result and Open output folder. Twenty recent results plus the latest failure are independent of bounded messages. Clear removes queued/retained messages and resets drop/error counts, while preserving operations and the pinned failure until Dismiss failure. Incoming records cap at 1 MiB/1,024; retained at 8 MiB/10,000; individual text at 64 KiB. The status error count includes errors since Clear, even if filtered or dropped.
- **Tool ownership**: workers carry immutable argv/path/generation data, own their process tree and never call ImGui or editor closures. Main-thread completion validates project and session generation before reload/open and continues while minimized, without advancing scene/runtime/render updates. Linux closes unrelated descriptors; Windows inherits only stdin/stdout/stderr. Only one job per editor; canonical SDK CLI locking is unchanged. Normal close waits for completion and offers Keep editor open. Internal teardown cancels, terminates owned descendants and joins without applying editor actions; there is no interactive force-stop button. Python probe timeout remains five seconds and tools sixty minutes. Fair bounded stdout/stderr draining keeps cancellation/deadline checks responsive under floods.
- **Logging lifetime**: the engine's stable distribution sink keeps stdout/other sinks usable in Nutella/tests with no editor observer. Hazelnut attaches a data-only scoped receiver before Application initialization and detaches after tool/script/watcher/renderer shutdown. Existing NativeLog and managed exception records are tagged Managed; general C# Console.Out/Error is not redirected. Compiler file/line navigation and an optional rotating native file sink remain later refinements.

Metadata views pin accepted CPU resources. A rejected replacement reports its
error while retaining that view; **Refresh metadata** is the explicit retry
boundary. Reading a broken file does not recur every frame.

Source copyright/attribution supplied by a GLB is retained in its accepted native
manifest and inspectable under **Source copyright / attribution**. Keep separate
model license files alongside the project assets.

## Runtime contracts

`Hazel.Prefab` is a typed managed asset reference, authored through a prefab chooser. `Entity.Instantiate(prefab, position[, rotation, scale])` validates and loads a one-entity asset before adding it with a fresh UUID. Returned handle is scene-owned and valid immediately; `As<T>()` is available after startup. Position-only placement preserves authored rotation/scale; the full overload replaces them. Initial transform and copied authored values precede physics and exactly-once OnCreate. Callback iterations snapshot UUIDs; created entities start at the safe boundary and receive their first update in a later snapshot. `Destroy()` invalidates immediately, repeated calls are harmless, and OnDestroy/handle/physics cleanup happens outside iteration. A scene identity token prevents stale wrappers from binding a reused authored UUID after transitions. Retired scene/session operations are cancelled at Stop; cleanup and domain replacement reject new instantiation. Assembly replacement cleans up old instances, then restores compatible field snapshots into new instances. Managed threads cannot borrow the main-thread scene. `Scale` supports rendered entities; physics scale must be supplied before startup in the prefab's initial transform.

Rigidbody physics is ready when Instantiate returns, so the caller may set velocity or apply an impulse immediately. Script startup stays deferred to the safe boundary. Missing physics reports a managed exception rather than dereferencing a null native body.

A prefab cannot serialize native factories, body/fixture pointers, Mono handles or outside entity references. Null references stay null; self references remap. Texture and prefab resources must be inside project Assets, including symlink destinations. No instance link is serialized.

## Example design

Skybound retains its parallax cloud scripts and fixed-step fair scoring/restart model. Gameplay gate slots describe bounded simulation state; each new spawn generation destroys the former pipe pair and instantiates new UUIDs from UpperPipe/LowerPipe assets. Ground artwork is flush with the camera's visible bottom, its top defines the collision floor, lower pipes end at that floor and upper pipes end at the visible top. The HUD follows the camera top. Resizing applies before simulation, independently of script iteration order; no filler masks continuing pipe geometry.

MeadowRun now proceeds Camp Meadow → Orchard Paths → Lantern Grove → Trail Restored. Each stage has five lantern seeds, a pond checkpoint preserving collected progress, a north-east exit, current-level restart, and title-menu navigation. Orchard rows and open grove/rock islands change traversal and objective spacing. Seeds use a typed prefab field and are destroyed on pickup. Pond and Tree assets support reuse through detached editor instantiation. No new artwork or license dependencies are introduced.

Build identifier/workspace renaming is deferred: it requires updating custom Premake definitions safely. The identifier is configured in New Project and shown read-only in Project Settings. Changing the display name is supported independently.

## Verification and review evidence

Verification uses native OS input and captures of the real Hazelnut/Nutella windows, plus service regressions. It does not claim physical human testing. Local editor checks isolate resources, preferences, layout and projects under ignored `build/testing/authoring-ui`; the user's existing settings and stashed layout are untouched.

The actual ImGui walkthrough created **MyGame** in `Project space é`, edited its display name to **Garden Studio é**, created/saved/edited `Welcome.hprefab`, instantiated and selected it, created/opened `Game.NewScript` in the configured editor, assigned the compiled class and typed prefab field, built/reloaded and exercised managed creation/destruction in Play. Preferences and project settings survived restart. Save Scene As created Alternate.hazel through the native dialog; Project Settings selected it as startup, saved/applied it and retained that selection after restart, without editing the descriptor. Invalid explicitly configured Python produced an error without fallback, then Auto-detect recovered. Malformed preferences retain their original bytes through project opening until explicit recovery with Apply and Save. A 1.25 UI scale was inspected at 1024 × 768. Export ran through the editor with Python removed from PATH, using absolute `/usr/bin/python3.14` (platform discovery, 3.14.7); child tools resolved to explicit absolute paths. Native desktop helpers remained in a private PATH because GTK's image loader needs its desktop sandbox helper. No Python command or launcher was present there.

Export streamed progress while the editor stayed usable. A window-close request queued exit after the job; Cancel Exit Request kept the editor open. Completion remained visible above the log, with the artifact directory and Open Output Folder. The checksum/inventory-verified package was extracted into a Unicode temporary directory outside the checkout and run from an unrelated working directory with resource/Mono/library overrides removed. A final editor export also preserved the newly selected Alternate startup scene and passed the same relocated runtime check.

Representative example content was verified in the editor: the LanternSeed prefab was inspected, edited and saved; Orchard Tree0 was replaced with a fresh Tree prefab instance at its authored transform and saved through Hazelnut. Semantic comparison preserves all original components and changes only that instance's UUID. Play/Stop returned to the authored scene. The existing serializer writes the scene label as Untitled; scene selection remains filename-based.

Service coverage includes independent prefab identities/fields/self-reference remapping, rejected external references and malformed/missing assets without mutation; immediate body access, deferred startup and first update, repeated/self destruction, cancellation at Stop and cleanup on reload; exclusive project publication and controlled initial-build failure; script validation/no-overwrite/qualified source discovery; preferences defaults, malformed/versioned persistence, preservation through automatic recent-project updates, and safe writes; deterministic Python selection, no-PATH discovery, explicit valid/invalid paths, missing/unsupported/malformed/failed/timed-out probes, Unicode/spaces, removed interpreters and Windows execution-alias rejection; tool/external-editor descriptor isolation. Simulation is also checked to retain unsaved authoring state. Viewport drops are checked against stale inspector placement, and missing SDK diagnostics cannot infer a checkout from the working directory.

Renderer requests remain process initialization policy in the existing RendererSettings API. Persisting per-project texture-slot/shader/debug policy is deferred: safely applying a different budget when switching projects needs renderer batch reinitialization and a runtime package startup contract. Detected capabilities are exposed read-only; no device snapshot is written to a project. Export currently has explicit host/Release defaults and a per-operation package name/output destination; persistent custom export profiles are deferred until there is more than one supported target/configuration. No unsupported profile controls are shown.

Local walkthrough captures and logs remain ignored. CI uploads game screenshots and testing evidence separately from production packages. Final CI/artifact links and remaining platform checks are recorded below.

### Final source, platforms and downloads

The artifact links below are historical snapshots of this authoring milestone,
before the later runtime UI integration. They require GitHub authentication and
expire with Actions retention; use [current download guidance](getting-started.md#choose-a-download-or-a-source-checkout)
when selecting a build. Artifact existence alone is not a whole-run success.

The final implementation checkpoint is **8f07a1ea1e33143da9121540aa82be91dee710f0** on **feature/editor-authoring**, based on **feature/example-games**. Implementation commits are 83e1fe4, b2c3f2b, e45d591, dcecf3c, 0c89f48, 7e77879, ca41f01, e355fc3, 1a22e44, 29521cd and 8f07a1e. The subsequent documentation commit records these immutable results. No merge, force push or release is performed.

[Final CI run 37150634381](https://github.com/cringlekaden/Hazel/actions/runs/37150634381) passed both Windows 2022 and Ubuntu 24.04 jobs. Each builds Debug and Release with Premake and at most two compiler jobs, runs thirteen regression executables per configuration, exercises both games in Hazelnut and Nutella, and tests extracted Release applications/games with source resources and SDK unavailable. Explicit OpenGL 4.1 and software graphics profiles passed; captured Skybound sizes include 1280 × 720, 960 × 720, 600 × 1000 and 640 × 480. Meadow checks cover all three levels, final completion, restart and menu navigation. Skybound checks cover scoring, death, restart and retained parallax.

All six production artifact groups below were downloaded. Their eight application/game archives passed archive SHA-256 and extracted inventory verification; every build.json reports the exact final source commit and source_dirty=false. Official Linux archives declare glibc 2.39. These are review artifacts requiring GitHub login, not published releases.

| Package | Windows x64 | Linux x86_64 |
| --- | --- | --- |
| Hazelnut + Nutella | [Applications](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11284056413) | [Applications](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11284226693) |
| MeadowRun | [Game](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11283929239) | [Game](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11284069136) |
| Skybound | [Game](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11283809724) | [Game](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11283849672) |

[Windows evidence](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11284537247) and [Linux evidence](https://github.com/cringlekaden/Hazel/actions/runs/37150634381/artifacts/11284765129) contain regression logs and actual window/framebuffer captures. In each evidence archive, games/Release-software/screenshots includes Skybound-600x1000.png, Skybound-640x480.png, MeadowRun-Orchard.png, MeadowRun-LanternGrove.png and MeadowRun-complete.png. Earlier checked-in example screenshots illustrate the original milestone; use these current captures for final presentation evidence.

Local native verification on Intel HD4000/OpenGL 4.2 passed the complete Debug regression suite, final authoring service checks, real ImGui walkthrough, and extracted editor-created package. Both downloaded Linux applications and both downloaded Linux games then passed actual desktop input with source resources/SDK parked. The game checks completed every Meadow level and Skybound score/death/restart/menu, and closed gracefully. A first canonical local Release game-test attempt used an old local regression executable and failed before package exercise; the final native download checks used the current shared package/game desktop driver directly. Fresh Debug/Release CI regression binaries passed. No stale binary is used as acceptance evidence.

Local screenshot names under ignored build/testing/authoring-ui include create-script.png, prefab-dirty.png, prefab-instantiated-saved.png, prefab-viewport-drop.png, managed-prefab-spawn.png, managed-prefab-destroy.png, preferences-small-screen-125.png, preferences-recovery.png, project-settings-persisted.png, startup-scene-persisted.png, build-completed-final.png, export-completed-final.png, exported-runtime.png and orchard-prefab-authored.png. Logs/captures/packages remain ignored rather than becoming repository assets.

Preferences are stored in preferences.yaml under $XDG_DATA_HOME/Hazel/Hazelnut (default ~/.local/share/Hazel/Hazelnut) on Linux and LocalAppData/Hazel/Hazelnut on Windows. Existing imgui.ini remains in the same application data directory. Portable configuration remains in the project's .hproj; project resources and prefab references remain relative to Assets. Test-only data overrides never replace the user's normal preferences/layout. Prefab format version 1 and preferences version 1 have explicit defaults and validated atomic persistence.

Remaining manual checks are physical Windows AMD gameplay with the new binaries, Windows high-DPI/monitor transitions and human usability and keyboard-navigation acceptance. Windows CI verifies software-rendered UI/gameplay and UTF-8 paths; it does not establish AMD hardware behavior. Local OS input is automated, not human acceptance. macOS/backend work, hierarchy/linked prefab variants, compiler-job cancellation, build-identifier migration, per-project renderer reinitialization policy and persistent multi-target export profiles remain explicitly deferred for the architectural reasons above. No placeholder interface advertises these features.

Final review checked scene/domain ownership, reference rejection, shared CLI/editor services, tool process lifetime, portable paths, fresh Release assemblies, editor exposure and removed fixed-entity workarounds. The working tree is clean after the evidence commit. Recursive vendor working trees and all gitlinks match the starting branch; the existing stash, local .vscode settings and saved user layout are preserved. Test-owned windows are closed. No production logs/captures/builds were added.

## Native glTF and materials

Use **Content Browser > Import glTF…**, choose a `.gltf` or `.glb` source,
a new asset folder and the default or selected scene. Keep external buffers
and images beside or below the source file. The importer snapshots those files
for reimport. Console reports native progress and diagnostics. Cancel
terminates the owned import. Editing/import requires no Python or scripting SDK.
Unsupported content rejects before acceptance.

Open `Import.himport` or `.hmesh` for primitive/slot/local-bounds metadata and
explicit reimport. Open/instantiate the detached prefab through the normal prefab
workflow. Mesh Inspector chooses a named mesh and whole-material slot overrides;
these authored changes use scene/prefab history. Static mesh drawing/picking and
Play use the same direct renderer. Lit materials require scene-referred presentation;
unlit materials also work in display-referred scenes.

**New Material…** creates a neutral dielectric `.hmat`. Its panel provides typed
values, usage-correct texture choices, source image previews, Duplicate, Save and
independent Undo/Redo. Save, reopen, close and project/runtime transitions use the
shared document guard. Reimport preserves edited materials/prefabs and rejects
ambiguous mappings or changed source material/node semantics.

See [import contracts and qualification](design/3d-import-stage2.md) and
[Rendering Reference](../examples/RenderingReference/README.md#import_v1-native-geometry-metadata).


Direct static meshes use the existing native material/mesh-slot inspectors. Add
**Directional Light** through Properties, aim local -Z with its transform, and use
**Scene Settings → Scene-referred (Neutral)** for lit materials. Apply, Undo/Redo,
Save/reopen and Play/Stop retain authored light/presentation values. New Project's
**PBR** preset copies a native cube, directional key and prepared neutral environment; **2D** remains available.
Orbit and **F** frame transformed mesh/subtree bounds without changing runtime
cameras. See [Stage 3 contracts and reference cases](design/3d-direct-stage3.md).

## Native environment documents

Use Content Browser **New Environment**, select a project `.hdr`, or import one
through the form's native file dialog and explicit asset destination. Save the
`.henv`, then **Prepare accepted lighting**. The native helper works without a
GPU, Python or script SDK. Console reports progress, cancellation and diagnostics;
the panel shows accepted generation/quality, bake cost and stale source/settings.
Save/Reopen, document Undo/Redo and unsaved-document guards match material files.

Select the environment in **Scene Settings → Scene-referred**. Yaw (degrees in
the UI), gain, image background and image-based lighting use scene Apply/history.
Disabling image background uses the authored solid color; lighting can remain on.
A primary world camera is required for runtime image backgrounds. The directional
key remains explicit; no sun is extracted from an HDR. Prepared resources work
without the original source, while rebuilding requires it. There is no startup
bake. The viewport's direct/diffuse-IBL/specular-IBL inspections are private view
controls and do not change authored lighting.

```sh
bin/Release-macos-arm64/HazelProject/HazelProject prepare-environment /absolute/project/Game.hproj Environments/Studio.henv
```

See [Stage 4](design/3d-environment-stage4.md) for recipes, bounds and actual
qualification; broader mixed-scene/runtime export acceptance belongs to Stage 5.
