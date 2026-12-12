# Contributing to Hazel

Start with [getting started](docs/getting-started.md), the [documentation index](docs/README.md) and [development/testing](docs/development.md).

## Report a useful issue

Use [GitHub Issues](https://github.com/cringlekaden/Hazel/issues) for reproducible bugs or documentation corrections. Include:

- Commit SHA or package `build.json`, application, build configuration and exact command.
- OS/version, GPU/driver/OpenGL version, display path (X11/Xwayland on Linux) and relevant DPI/controller details.
- Small reproduction, expected/actual result, and whether it occurs in Edit, Play or a relocated package.
- Console/compiler log excerpt and a minimal licensed project when needed. Remove tokens, usernames/private paths and personal saves before sharing.

Distinguish automated/software checks from physical hardware acceptance. Preserve the original project and player data when reproducing a failure. There is no promised response time or commercial support service for this fork.

## Propose a change

Keep the change scoped and explain its behavior and meaningful verification. Use Premake and the public Python CLI, preserve Linux/Windows implementations, OpenGL 4.1, Windows UTF-8/dynamic CRT and existing ownership conventions. Keep pinned dependencies and vendor trees unchanged unless the task explicitly requires a reviewed dependency change.

Submit a pull request with the behavior change, tests run and outstanding platform checks. Retain [attribution and notices](docs/platforms-and-dependencies.md#licensing-and-provenance).

## Camera and viewport ownership

Projection math lives in `Renderer/Cameras/PerspectiveProjection.h` and
`OrthographicProjection.h`; both authored `Scene/SceneCamera` and transient
`NavigationCamera` use it. SceneCamera owns serialized projection settings, while
entity world transforms supply runtime pose. `PerspectiveCameraController` owns
reusable orbit/pan/dolly/fly pose math with supplied point deltas and seconds.
`PlanarCameraController` owns the simple 2D pan/zoom policy used by navigation.
The unused input-polling OrthographicCameraController was removed.
