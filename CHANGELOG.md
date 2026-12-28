# Changelog

This page tracks changes that affect creators, players and engine developers. For a guided tour, read [What's new in Alpha v2](docs/releases/alpha-v2.md).

## Unreleased

## Alpha v2.1 — 0.2.1 build 3 (v0.2.1-alpha)

- Protect competing file changes and keep later edits pending across Save As, project switches and shutdown.
- Check saved sprite sheets before image replacement and recover animation graphs, layouts and markers separately.
- Allow prefab spawning in lit scenes and check combined UI capacity, including dropdown menus.
- Avoid a Windows RGB macro conflict in the daylight code.

Read the [maintenance notes and upgrade steps](docs/releases/alpha-v2.1.md).

## Alpha v2 — 0.2.0 build 2 (v0.2.0-alpha)

### Added

- The perspective viewport offers progressive Reference path tracing and an optional MetalFX denoised preview. Use Reference to judge lighting and the reconstructed view to navigate.
- Camera tools include creating a camera from the current view, aligning a shot and trying moves in Pilot before applying them. Soft and Aperture join the Classic flare style.
- [C# scripts](docs/api.md) can request pointer capture, switch or blend scene cameras, change flare and control linked solar time, rate, pause and haze.
- Selecting a scene camera opens a picture-in-picture preview. Keep navigating the editor view while you frame a shot, pick a focus distance or pilot the selected camera.
- Reference supports skinned opaque and masked surfaces, thin transmissive walls and validated closed glass. The [material limits](docs/editor-guide.md#preview-path-tracing-on-metal-4) explain when a scene needs repair.
- Linked daylight connects the sun and sky. Scrub the time of day to see the direction, intensity and sky illumination change together. Existing independent environment setups remain available.
- Rectangular lights expose size, orientation and a choice between keeping radiance or power constant while resizing.
- Render Studio captures a frozen scene for progressive Reference stills. Choose a pinhole or thin lens, save a display-ready PNG or linear PFM, and retain capture settings for comparison with the command-line renderer.
- The Metal editor viewport offers hard or soft directional ray-traced shadows and optional one-bounce mirror reflections. A temporary compatible preview lets you compare effects without saving a new scene configuration.

### Changed

- Persistent saves check namespace and slot spelling. One cooperating game instance at a time can write a namespace. Oversized encoded documents are rejected before replacement.
- Game exports follow saved dependencies and explicit file choices. Input changes can invalidate the review. The Mac packager refuses to overwrite an archive or its checksum.
- Navigate animation graphs through breadcrumbs, open states directly, edit transition rules alongside the state machine and preview clip weights in a speed blend. Live activity, selection and the entry state have separate indicators.
- Foot Placement provides joint mapping review and per-foot contact diagnostics. Entity pickers help distinguish objects with the same name.
- Material previews use a shared studio environment. Content Browser prioritizes visible thumbnails while scrolling. Mesh slots distinguish editing a shared material from making a local copy.
- Console groups repeated messages and exposes selected details and available stack traces. Problems tracks outstanding issues separately from the message history.
- Light controls expose viewport handles, linked-sun ownership and reasons a requested shadow map may be unavailable.
- When exporting with open drafts, **Save All and Review** returns to the file review. **Export Saved Files** leaves drafts open and uses the on-disk versions.
- Build Scripts distinguishes compilation from activation. Missing assigned classes and invalid 3D bodies have earlier diagnostics. A failed script constructor or `OnCreate` stops the run and returns Hazelnut to Edit.
- The Mac editor package includes the prepared Material Studio environment. Export keeps required notices with selected assets and leaves unrelated project notes behind.

### Fixed

- In Platformer and Endless Runner, Settings and Controls could stop responding after a return to the main menu. Screen titles now have distinct names so the games find the intended canvas.
- Changing the primary camera could leave two primaries, causing editing and gameplay to choose different shots.
- A diagnostic from a previous scene could select an unrelated entity that reused the same ID.
- Inspecting an undersized dynamic box could silently change its dimensions. The editor now preserves the authored size and reports the constraint.
- An idle Mac script watcher could delay shutdown while waiting for the next directory check.

### Engine and tools

- GPU skinning provides deformed vertex data for raster and ray work. Ambient occlusion uses supplied surface normals.
- Slang supplies surface and compute programs alongside retained GLSL-derived shaders and native Metal libraries.
- Render graph checks connect resource versions, pass dependencies and native rendering operations. Editor previews retain resources until their outstanding readers finish. A failed editor batch cannot publish a replacement. Shadow draws use the same accepted textures as the materials they represent.
- Soft directional shadows reconstruct visibility across frames and reject stale history as blockers move. Hard shadows remain available independently.
- Render Studio advances sampling on GPU completion while the editor handles interaction and displays completed work. Changing exposure preserves the last complete display while the next one is prepared.
- Shader delivery checks compare generated artifacts with the resources consumed by the editor, player and extracted packages.

### Removed

- OpenGL rendering and its desktop graphics paths have been retired. Alpha v2 targets local source builds on Apple Silicon with macOS 27 or later and Metal 4. Windows and Linux graphics and game export are unavailable.

### Compatibility

Back up projects and saves before [opening a copy](docs/getting-started.md#opening-older-projects). Migrate explicit OpenGL projects to Automatic. Rebuild trusted scripts with matching tools. The engine reserves writes to `engine-ui-bindings` and case variants, including during Play. Shadow maps remain the default. Real-time ray previews are limited to compatible perspective Edit views. They do not change Play or exported rendering.

## Alpha v1 — v0.1.0-alpha

Alpha v1 already included C# scripting, skeletal graphs, material editing, game export, both example games and a Mac renderer with Metal 4 and MetalFX options. [Versioned manual](https://github.com/cringlekaden/Hazel/blob/v0.1.0-alpha/docs/README.md).

See the [original Alpha v1 release](https://github.com/cringlekaden/Hazel/releases/tag/v0.1.0-alpha) for its downloads, supported platforms, installation instructions and limitations.
