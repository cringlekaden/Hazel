# Hazel documentation

Build a 2D or 3D game in **Hazelnut** and run it with **Nutella**. Start with the five Alpha projects or make a new starter.

## Start here

| I want to… | Guide |
| --- | --- |
| Try a download or build the source | [Getting started](getting-started.md) |
| Create a project, edit a scene, save and Play | [Editor guide](editor-guide.md) |
| Add C# behavior | [Scripting](scripting.md) |
| Import models and edit surfaces | [Import assets](editor-guide.md#find-and-import-assets) · [Materials](editor-guide.md#edit-an-imported-mesh-material) |
| Animate a character | [Pose graphs](editor-guide.md#author-an-animation-pose-graph) · [Controller and rig](editor-guide.md#drive-a-character-pose-graph) |
| Slice sprites and animate them | [Sprite authoring](sprite-authoring.md) |
| Build a menu or HUD | [Runtime UI](runtime-game-ui.md) · [five-page tutorial](../tests/fixtures/Tutorial/README.md) |
| Export a standalone game | [Packaging and downloads](packaging.md) |

Read [Follow a frame](follow-a-frame.md) to navigate the shared 2D/3D renderer, resources and shutdown.

## Learn from an example

| Project | What to explore |
| --- | --- |
| [Vesper Post](../examples/VesperPost/README.md) | Two moonlit courier routes, sprite animation, Box2D, menus and persistent progress |
| [Cairn Relay](../examples/CairnRelay/README.md) | A third-person coastal relay with a V6 animation graph, character controller, ferry and checkpoints |
| [Night Flight](../examples/NightFlight/README.md) | The Pavilion cinematic tour and High configuration |
| [2D and 3D starters](../examples/README.md) | Minimal projects for creating your own game |

## Reference and development

- [Platforms, dependencies and licensing](platforms-and-dependencies.md): deployment baseline, supported graphics, pins and notices.
- [Settings and resource ownership](settings-and-resources.md): project defaults, editor profiles, player storage, fonts and caches.
- [Saves and audio](runtime-storage-audio.md): exact storage/string contract and bounded WAV playback.
- [Authoring reliability](authoring-reliability.md): transactions, entity identity, reference remapping and save guarantees.
- [Development, testing, CI and troubleshooting](development.md): fast checks, qualification coverage and native diagnostics.
- [Contributing](../CONTRIBUTING.md): useful bug reports and scoped changes.

[Runtime color](color.md) · [Rendering Reference](../examples/RenderingReference/README.md)
