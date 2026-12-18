# Getting started

Build Hazelnut and Nutella from source on Apple Silicon with macOS 27+ and Metal 4. Windows and Linux support CPU and managed development while Vulkan graphics are in progress. For legacy configurations, use the [Alpha v1 checkpoint](https://github.com/cringlekaden/Hazel/releases/tag/v0.1.0-alpha).

## Clone the source

### Prerequisites installed by you

Use Git and Python 3.9+ with pip. On Windows use `python` in place of `python3`.

- **Windows** — Visual Studio 2022 or Build Tools with Desktop development with C++, MSVC x64, MSBuild and a Windows SDK.
- **Apple Silicon** — macOS 27+, full Xcode with macOS 27 SDK and Metal toolchain. Complete first launch and accept the license. For a custom install set `HAZEL_DEVELOPER_DIR` to Xcode’s `Contents/Developer` directory.
- **Ubuntu 24.04** — Install the packages below.

```sh
sudo apt-get update
sudo apt-get install -y build-essential git python3 python3-pip pkg-config libgssapi-krb5-2 libicu74 libssl3t64 zlib1g uuid-dev libgtk-3-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
```

```sh
git clone --branch feature/alpha-v2 --recurse-submodules https://github.com/cringlekaden/Hazel.git
cd Hazel
python3 scripts/hazel.py setup --config Release
```

Setup downloads pinned tools, including Premake, Coral and .NET 10, and builds the selected configuration. Allow network access on the first build. If setup stops, run `python3 scripts/hazel.py diagnose`. [More build options](development.md)

## Opening older projects

Opening an older project leaves the project file unchanged. If it explicitly requests retired OpenGL rendering, Hazelnut allows editing but blocks Play, Simulate and export. In **Project Settings → Rendering**, choose **Migrate to Automatic**, then **Save**. Hazel backs up the original project file under `recovery/rendering-v1` in the Hazel user data directory. The new settings retain VSync and drop legacy shader and texture slot options.

Nutella rejects an explicit retired backend even with a launch override. Migrate the source project and export a new player.

## Start playing

On Apple Silicon, launch `python3 scripts/hazel.py run Hazelnut --config Release --no-restore`.

Choose **File → Open Project** and open `examples/Platformer/Platformer.hproj`. Choose **Project → Build Scripts**. With **Menu** open, press **Play** in the viewport and choose **Play** in the game. Move with A and D, jump with Space. **Stop** returns to the saved game design.

Next, [make a game from Starter 2D](first-game.md) or [explore the other examples](../examples/README.md).
