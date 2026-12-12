[![Hazel](docs/brand/hero.svg)](docs/brand/README.md)

[![Windows x64 CI](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml/badge.svg?branch=feature%2F3d-foundations)](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml?query=branch%3Afeature%2F3d-foundations)
[![Linux x64 CI](https://github.com/cringlekaden/Hazel/actions/workflows/linux.yml/badge.svg?branch=feature%2F3d-foundations)](https://github.com/cringlekaden/Hazel/actions/workflows/linux.yml?query=branch%3Afeature%2F3d-foundations)
[![macOS ARM64 CI](https://github.com/cringlekaden/Hazel/actions/workflows/macos.yml/badge.svg?branch=feature%2F3d-foundations)](https://github.com/cringlekaden/Hazel/actions/workflows/macos.yml?query=branch%3Afeature%2F3d-foundations)
[![Apache 2.0](https://img.shields.io/badge/license-Apache%202.0-blue)](LICENSE)

**A C++ game engine for 2D and 3D games.** Build scenes in **Hazelnut**, write gameplay in **C#** and ship a standalone game with **Nutella**. The editor and player share one engine.

[Windows previews](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml?query=branch%3Afeature%2F3d-foundations+is%3Asuccess) · [Installation](docs/packaging.md#verify-and-run-a-download) · [Get started](docs/getting-started.md) · [Explore the examples](examples/README.md) · [Documentation](docs/README.md) · [Export a game](docs/packaging.md)

[![Night Flight — the Pavilion entrance in Hazel's Metal player](docs/images/NightFlight.jpg)](examples/NightFlight/README.md)

*Night Flight* takes an 80-second path through the Pavilion. Pause with Space or press I to inspect the materials and lighting.

## Build a game

| [Vesper Post](examples/VesperPost/README.md) | [Cairn Relay](examples/CairnRelay/README.md) |
| --- | --- |
| ![A silkmoth in Glasshouse Reach](docs/images/vesper-glasshouse.jpg) | ![The surveyor on the tidal causeway](docs/images/CairnRelay.jpg) |
| Fly two courier routes. Explore animated sprites, Box2D contacts, audio, menus and saved progress. | Cross a moving ferry with a signal prism. Explore Jolt physics, a third-person controller, skeletal animation and checkpoints. |

Start small with [Starter 2D or Starter 3D](examples/README.md). Both are available in **File → New Project**.

## Inside Hazelnut

| [Scene editor](docs/editor-guide.md) | [Animation workspace](docs/editor-guide.md#author-an-animation-pose-graph) |
| --- | --- |
| [![Cairn Relay in Hazelnut](docs/images/Editor.jpg)](docs/images/Editor.jpg) | [![Surveyor pose graph and live preview workspace](docs/images/Graph.jpg)](docs/images/Graph.jpg) |

- **Rendering** combines sprites, text and UI with physically based materials, environment lighting, shadows and HDR exposure. Metal 4 adds MetalFX temporal reconstruction on supported Macs.
- **Animation** uses V6 pose graphs with typed inputs, clip blending, state transitions, inverse kinematics and procedural foot placement.
- **Authoring** brings imported models, materials, sprite sheets and prefabs into the scene. Edit [C# fields](docs/scripting.md), press Play, then Stop to return to the authored scene.
- **Export** packages saved content, cooked assets, compiled scripts and the runtime for the host platform.

## Run from source

Alpha v1 is in review. Actions downloads are temporary development previews. Install the [platform prerequisites](docs/getting-started.md#prerequisites-installed-by-you) first. Use Python 3.9+ and Git. On Windows substitute `python` for `python3`.

```sh
git clone --branch feature/3d-foundations --recurse-submodules https://github.com/cringlekaden/Hazel.git
cd Hazel
python3 scripts/hazel.py setup --config Release
python3 scripts/hazel.py run Hazelnut --config Release --no-restore
```

Choose **File → New Project** to start. The public branch can lag local review builds. If your checkout includes `examples/VesperPost`, open `VesperPost.hproj`, choose **Project → Build Scripts**, press **Play** and choose **Fly the route**.

**Platforms.** Hosted CI checks compatibility. Local Apple M4 checks cover Metal 4 and Apple OpenGL editor and player startup. Hardware quality, gameplay and sustained performance require separate acceptance. Apple Silicon on macOS 27+ with Metal 4 is the primary target. OpenGL 4.1 core covers Mac compatibility, Windows x64 and Linux x86_64 (X11/GLX). See the [support matrix](docs/platforms-and-dependencies.md#platform-status) for tested scope and limits.

## Project

This independent fork grew from [TheCherno’s public Hazel engine](https://github.com/TheCherno/Hazel). Thanks to Yan Chernikov and the original contributors. This project has no affiliation with the commercial Hazel product.

[Apache 2.0](LICENSE) · [Dependencies and asset rights](docs/platforms-and-dependencies.md#licensing-and-provenance) · [Contributing](CONTRIBUTING.md)
