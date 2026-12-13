# Settings, storage and resource ownership

Project data, editor state and player preferences have separate owners. Copying a project should not carry machine paths or another user's docking layout.

## What belongs where

| Owner | Location / behavior |
| --- | --- |
| Portable project defaults | `.hproj`: display name, startup scene, asset root, script module, renderer requests and UI bindings; **Project > Project Settings…** |
| Authored content | Project `Assets`: scenes, detached prefabs, sprites, styles, families, licensed face/image/audio bytes and project scripts |
| Editor preferences | Application user data `preferences.yaml`: Python/SDK/editor selection, UI scale, recents, renderer launch preferences and session restore; **Edit > Editor Preferences…** |
| Editor session | `session.yaml`: last successful project and session selection |
| Project workspace | `workspaces/<path-key>.yaml`: editor camera, open documents, panel/preview state for that descriptor path |
| Docking/window layout | Application user data `imgui.ini`, seeded from shipped resources only when absent |
| Player overrides / saves | `Hazel/Games/<namespace>/slot-<name>.save`, separate from authored defaults and editor profile |
| Shader cache | Application user data `cache/shader/opengl/`; derived backend data, not project source |

## Roots and isolation

Default application data: Linux `${XDG_DATA_HOME:-~/.local/share}/Hazel/<app>/`; Windows `%LOCALAPPDATA%/Hazel/<app>/`; macOS `~/Library/Application Support/Hazel/<app>/`. Hazelnut and Nutella use distinct application names. `HAZEL_DATA` replaces the **application** profile root. `HAZEL_SAVE_ROOT` separately replaces the **games** root; see [SaveData](runtime-storage-audio.md#durable-progress). Neither changes project Assets.

Development products resolve `Resources` beside the executable. The managed host lives under `Resources/Scripts` with the private runtime in `dotnet`. Tests can set `HAZEL_RESOURCES`, `HAZEL_CORAL` and `HAZEL_DOTNET` to override those directories independently. Project assets and modules resolve from the descriptor. Source authoring uses the SDK prepared inside the checkout.

`InstallationLayout` owns the distinction between loose products and macOS bundles. Bundles use `Contents/MacOS`, `Contents/Resources`, native `Contents/Frameworks` and the private runtime in `Contents/Resources/Scripts/dotnet`; their project is `Contents/Resources/Project`. Hazelnut seeds that example into its user profile under `Examples/<source-commit>/` before editing, preserving signed bundle bytes and previous edits. The bundle carries no source/compiler SDK. Runtime settings and saves remain outside the application, including on read-only installations.

Use disposable project copies and unique `HAZEL_DATA`/`HAZEL_SAVE_ROOT` for tests or experiments. Do not delete preferences, sessions, layouts, saves, ignored VS Code files or caches as a blanket troubleshooting step.

## Persistence and recovery

Use **Save** in Editor Preferences or Project Settings to keep edits and **Revert** to discard them. Malformed/future preference files are preserved while defaults are used; explicit **Save** can preserve the original in `recovery/` before replacement. Concurrent/external preference changes are reported and require reloading the saved values. Session ownership uses a lease; secondary editor instances use private instance state instead of overwriting the primary session. Workspace identity is path-based, so relocating a project can select a new workspace.

Scene/prefab history is document-owned and survives Play/Stop; it resets on document replacement/recovery. Its cursor is not the sole dirty-state authority: native edits are compared exactly. Safe saves use checked sibling temporaries and atomic replacement, without promising power-loss durability or multi-writer merging. See [authoring contracts](authoring-reliability.md).

Nutella opts into persistent game storage. Hazelnut Play starts a session-only overlay, keeps it across its scene transitions and clears it on Stop. Player UI/audio preferences use the project's namespace and do not modify the `.hproj`. [Storage/audio](runtime-storage-audio.md) gives exact limits and failure semantics.

## Fonts, styles and caches

Project text selects `.hfont` families through `ProjectAssets`; world and UI text share accepted faces, shaping and glyph-page ownership. The superseded raw project-font map is removed. Low-level native resource work still uses `Font::Load`. Styles select family/face/image dependencies; every declared variant participates in package closure.

Resource refresh/reload is explicit. A failed font/family/style replacement retains its accepted version for existing users and reports the candidate error. A missing first font load uses the documented engine fallback; repair and explicitly retry to accept new bytes.

Sprite-sheet reload advances the asset epoch and invalidates derived sprite/clip caches even when the replacement fails. Edit previews and running scenes show a magenta diagnostic fallback; starting Play and export still reject invalid assets. Existing resource pins remain alive, but new resolutions report the cached error. Repair the sheet/image, then explicitly reload/refresh to accept it; editing the file alone does not retry each frame. Authored references stay unchanged. See [sprite repair](sprite-authoring.md#edit-safely).

CPU faces/layouts and GPU glyph pages have separate admission/accounting. Active layouts/draws pin accepted resources; pressure can reject new resources until users release pins and retry. GPU resources are created/destroyed on the renderer thread and released before context shutdown. Persistent shader caches are derived files; accepted text/page caches are process-owned, not a second user-data asset store. [Runtime UI's resource reference](runtime-game-ui.md#font-families-and-declared-coverage) records budgets, fallback and notice rules.

## New scenes and presentation

**Project Settings → New scenes** sets the content seed, runtime camera
projection, world presentation/background/exposure and initial Planar/Orbit
navigation. New Project offers working **2D** and **PBR** presets. The
shared native scene factory writes camera FOV 45 degrees or orthographic size 10,
near .1/far 100, world text and screen UI. The 2D preset starts with a one-metre
sprite and camera z=10. PBR starts with prepared native cube/material
assets, a prepared neutral environment, a directional key, scene-referred presentation, camera z=3 and Orbit.
Creation copies cooked native assets; it runs no importer/baker/GPU/script SDK.

Defaults seed future scenes/fresh workspaces only. Existing scene presentation,
camera projection and private workspace poses retain their values. Scene Settings
edits mode, exposure and background through document Undo/Redo and Save. Project
defaults never act as runtime scene overrides. Display-referred accepts unlit
world content. Scene-referred supports direct PBR, prepared IBL and unlit world content with
fixed Neutral presentation, followed by exposure-independent screen UI. An
incompatible lit/display combination reports its status. See [runtime color](color.md).

The viewport **Rendering** popover and **Scene Settings** edit the same scene document. Changes take effect immediately and participate in Undo/Redo. Save the scene before closing. Presets set render scale, MSAA, bloom, shadows, occlusion and reflections together. They leave reconstruction unchanged.

**Reconstruction** shows the saved choice. **Active** reports the current viewport path. MetalFX needs a compatible Metal device and eligible dimensions. On OpenGL a reduced render scale uses basic scaling, and TAA is inactive. Saving there preserves the requested provider and fallback. F9 temporarily changes viewport reconstruction without editing the scene. The editor camera, grid and object visibility belong to the project workspace. Exposure preview and Game view are temporary.

Project rendering requests keep the existing project request
and actual-context capability policy. Requested/effective batch/shader/debug
values, limitation reasons and restart boundaries remain visible. Editor VSync
and debug preferences have editor scope; the project's VSync request applies on
Play and in Nutella. Submitted swap interval is not a measurement of frame pacing.

The viewport's navigation selector changes only the private editor camera.
Planar uses middle-drag (or Alt-left-drag) pan and wheel zoom; manipulation keeps
XY translation/scale and Z rotation. Orbit retains Alt-left orbit, Alt-middle pan,
Alt-right dolly and wheel dolly. Both poses, navigation, grid and selected tool
persist in the project workspace; none enters scene dirty state or document history.

**F** frames selected geometry and subtree bounds at the current viewport aspect,
including negative/nonuniform world transforms. Framing changes only workspace poses.

A scene environment instance selects an accepted `.henv` and owns yaw, linear
radiance gain and linked-source lighting/background enablement. The `.henv` owns
HDR source/preparation intent; its separate atomic `.henv.accepted` descriptor
selects portable cube/LUT resources. Source bytes are producer provenance, not
runtime dependencies. Preparation changes cannot be resolved by runtime capability
clamping: Prepare must publish compatible data. Missing/stale/failed candidates
retain already accepted viewing resources and report an error; new Play validates
current authored intent. Generated resources never enter authored history.
