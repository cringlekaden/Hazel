[![Hazel](docs/brand/hero.svg)](docs/brand/README.md)

[![Windows x64 CI](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml/badge.svg?branch=feature%2F3d-foundations)](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml?query=branch%3Afeature%2F3d-foundations)
[![Linux x64 CI](https://github.com/cringlekaden/Hazel/actions/workflows/linux.yml/badge.svg?branch=feature%2F3d-foundations)](https://github.com/cringlekaden/Hazel/actions/workflows/linux.yml?query=branch%3Afeature%2F3d-foundations)
[![macOS ARM64 CI](https://github.com/cringlekaden/Hazel/actions/workflows/macos.yml/badge.svg?branch=feature%2F3d-foundations)](https://github.com/cringlekaden/Hazel/actions/workflows/macos.yml?query=branch%3Afeature%2F3d-foundations)
[![Apache 2.0](https://img.shields.io/badge/license-Apache%202.0-blue)](LICENSE)


Hazel is a C++ game engine for 2D and 3D games. Edit scenes in **Hazelnut**, write gameplay in **C#** and export a standalone game with **Nutella**.

**[Download for Windows](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml?query=branch%3Afeature%2F3d-foundations+is%3Asuccess) · [Download for Linux](https://github.com/cringlekaden/Hazel/actions/workflows/linux.yml?query=branch%3Afeature%2F3d-foundations+is%3Asuccess) · [Quickstart](docs/getting-started.md) · [Manual](docs/README.md) · [Examples](examples/README.md)**

[![Evening light in Sponza, rendered in Nutella on Apple M4](docs/images/Sponza-Evening.png)](examples/Sponza/README.md)

[Explore Sponza](examples/Sponza/README.md) under three lighting setups. Optional local download. Scene by Frank Meinl and Anton Kaplanyan, Intel Sample Library (2022). [Add-on artists, exhibits and licenses](examples/Sponza/NOTICE.md)

| [Platformer](examples/Platformer/README.md) | [Endless Runner](examples/EndlessRunner/README.md) |
| --- | --- |
| ![Jumping over a slime](docs/images/Platformer-Level1.png) | ![Clearing a street barrier](docs/images/EndlessRunner-Play.png) |
| Build a Box2D course with sprite clips, prefabs and checkpoints. | Move between lanes with a Jolt controller and a skeletal animation graph. |

## Hazelnut

[![The scene hierarchy, viewport, properties and assets in Hazelnut](docs/images/Editor.png)](docs/editor-guide.md)

- Import glTF models, edit physically based materials and bake reflections.
- Animate sprites and characters. Inspect graph inputs during Play.
- Build menus, play audio and save progress through the [C# API](docs/api.md).
- [Export](docs/packaging.md) the saved game for your operating system.

## Build from source

Install the [prerequisites](docs/getting-started.md#prerequisites-installed-by-you). Use `python` on Windows.

```sh
git clone --branch feature/3d-foundations --recurse-submodules https://github.com/cringlekaden/Hazel.git
cd Hazel
python3 scripts/hazel.py setup --config Release
python3 scripts/hazel.py run Hazelnut --config Release --no-restore
```

Choose **File → New Project** or [make your first game](docs/first-game.md).

Alpha v1 previews expire after 14 days. [Check the commit and installation steps](docs/getting-started.md) before downloading. Apple Silicon on macOS 27+ uses Metal 4 where available. OpenGL 4.1 covers Mac compatibility, Windows x64 and Linux x86-64 with X11. [Platform limits](docs/platforms-and-dependencies.md)

This independent fork is based on [Yan Chernikov’s public Hazel engine](https://github.com/TheCherno/Hazel). It has no affiliation with the commercial Hazel product.

[Apache 2.0](LICENSE) · [Third-party notices](docs/platforms-and-dependencies.md#licensing-and-provenance) · [Contributing](CONTRIBUTING.md)
