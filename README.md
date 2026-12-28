# Hazel Alpha v2.1

Hazel is a C++ engine for building 2D and 3D games with C# gameplay. **Hazelnut** is the scene editor. **Nutella** plays your exported game. Both use the same engine. This independent fork of [Yan Chernikov’s Hazel](https://github.com/TheCherno/Hazel) has no affiliation with the commercial Hazel product.

**[What’s new](docs/releases/alpha-v2.1.md) · [Quickstart](docs/getting-started.md) · [Manual](docs/README.md) · [Examples](examples/README.md) · [Changelog](CHANGELOG.md)**

**0.2.1 build 3 · Apple Silicon · Metal 4 · Source only**

Alpha v2.1 ships as a source prerelease. Build locally with macOS 27 or later, Metal 4, full Xcode with the macOS 27 SDK and Metal tools, Git and Python 3.9+ with pip. Exported games include their runtime. The Mac packages you build locally use ad-hoc signing.

![Hazelnut shows a copper knot and round mirror between the scene hierarchy and camera properties, with an inset view and nine material previews.](docs/images/v2/workspace.png)

*Hazelnut on Apple Silicon. The selected camera previews its shot while the editor view shows the red sphere reflected in the mirror.*

## Try it

Start with the [Quickstart](docs/getting-started.md#prepare-the-source-build) to clone `v0.2.1-alpha` with **recursive submodules**. GitHub’s source ZIP omits required dependencies. If you already have that recursive checkout, run these commands from its root.

```sh
python3 scripts/hazel.py setup --config Release &&
  python3 scripts/hazel.py run Hazelnut --config Release --no-restore
```

- **Make a game.** [Catch the square](docs/first-game.md) takes you from a blank script to a bouncing target and a high score. [Export it](docs/packaging.md) and move it to another folder.
- **Light a shot.** Start a 3D Lit Scene. [Pilot the camera](docs/editor-guide.md#frame-a-scene-camera), move the sun, compare shadow edges and render a still with a physical lens.
- **Read a running game.** Follow a level change in [Platformer](examples/Platformer/README.md) or trace a lane change from input to pose in [Endless Runner](examples/EndlessRunner/README.md).

## From scene to screen

![A copper knot stands on a fluted green plinth beside a round mirror reflecting a red sphere.](docs/images/v2/reference.jpg)

*Orbit, a lighting study rendered in Hazel at 512 samples per pixel. [Follow the shot from daylight to a finished still](docs/releases/alpha-v2.md#capture-a-reference-still).*

| ![The Athlete shifts from idle into a run as the graph shows the transition halfway through.](docs/images/v2/live-transition.png) | ![The Athlete runs down the middle lane toward coins and a barrier between two parked cars.](docs/images/v2/city-run.png) |
| --- | --- |
| [Inspect a live crossfade](docs/animation.md#watch-the-graph-run) in a separate locomotion study. | [Run through the city](examples/EndlessRunner/README.md) in Endless Runner. Scripted gameplay capture. |

Orbit and the animation study illustrate the tools. The source includes two starters and the two games linked above.

## Platforms and source

Alpha v2 retires OpenGL. Windows and Linux graphics are unavailable in this version. For the previous Windows and Linux downloads and their original instructions, see [Alpha v1](https://github.com/cringlekaden/Hazel/releases/tag/v0.1.0-alpha). Back up projects and saves before [upgrading](docs/getting-started.md#opening-older-projects).

[Engine development](docs/development.md) · [Contributing](CONTRIBUTING.md) · [Platform limits and third-party notices](docs/platforms-and-dependencies.md) · [Apache 2.0](LICENSE)
