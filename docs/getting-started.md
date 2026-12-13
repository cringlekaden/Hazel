# Getting started

## Download a preview

Sign in to GitHub and open a successful Release run for [Windows x64](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml?query=branch%3Afeature%2F3d-foundations+is%3Asuccess) or [Linux x64](https://github.com/cringlekaden/Hazel/actions/workflows/linux.yml?query=branch%3Afeature%2F3d-foundations+is%3Asuccess). Under **Artifacts**, check the commit on every file. Older runs may contain different examples. Artifacts expire after 14 days. On macOS, [build from source](#clone-the-source).

| To… | Download |
| --- | --- |
| Play a game | **Platformer** or **EndlessRunner**. Each includes Nutella and the runtime. |
| Edit scenes | **Hazelnut** and a writable [project](../examples/README.md). **Projects** includes both games and both starters. |
| Compile C# or export | Add the matching **HazelAuthoringTools** and Python 3.12 x64. |
| Link a C++ application | **HazelSDK** for MSVC 2022 x64 or Ubuntu 24.04 x86-64 GCC 13, plus matching Release Nutella resources. Follow the SDK’s `INSTALL.txt`. |

### Verify and run a download

1. Unzip the Actions download. It contains an archive and its SHA-256 file.
2. On Windows compare `Get-FileHash .\Game.zip -Algorithm SHA256` with the digest in `Game.zip.sha256`. On Linux run `sha256sum -c Game.tar.gz.sha256`. Substitute the actual filename. Stop if they differ.
3. Extract the inner archive into a new folder. On Linux use `tar -xzf Game.tar.gz` to preserve permissions. Keep the folder together.
4. Run **Nutella.exe** or `./Nutella` for a game. For the editor, put the inner **HazelAuthoringTools** folder beside the editor executable if you downloaded it. Launch **Hazelnut.exe** or `./Hazelnut`.

[Runtime requirements and limitations](platforms-and-dependencies.md) · [Export tools](packaging.md)

## Clone the source

### Prerequisites installed by you

Use Git and Python 3.9+ with pip. On Windows use `python` in place of `python3`.

- **Windows** — Visual Studio 2022 or Build Tools with Desktop development with C++, MSVC x64, MSBuild and a Windows SDK.
- **Apple Silicon** — macOS 27+, full Xcode with macOS 27 SDK and Metal toolchain. Complete first launch and accept the license. For a custom install set `HAZEL_DEVELOPER_DIR` to Xcode’s `Contents/Developer` directory.
- **Ubuntu 24.04** — Install the packages below and use an X11 or Xwayland session.

```sh
sudo apt-get update
sudo apt-get install -y build-essential git python3 python3-pip pkg-config libgssapi-krb5-2 libicu74 libssl3t64 zlib1g uuid-dev libgtk-3-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev libegl1-mesa-dev
```

```sh
git clone --branch feature/3d-foundations --recurse-submodules https://github.com/cringlekaden/Hazel.git
cd Hazel
python3 scripts/hazel.py setup --config Release
python3 scripts/hazel.py run Hazelnut --config Release --no-restore
```

Setup downloads pinned tools, including Premake, Coral and .NET 10, and builds the editor and player. Allow network access on the first build. If setup stops, run `python3 scripts/hazel.py diagnose`. [More build options](development.md)

## Start playing

Choose **File → Open Project** and open `examples/Platformer/Platformer.hproj`. Choose **Project → Build Scripts**. With **Menu** open, press **Play** in the viewport and choose **Play** in the game. Move with A and D, jump with Space. **Stop** returns to the saved game design.

Next, [make a game from Starter 2D](first-game.md) or [explore the other examples](../examples/README.md).
