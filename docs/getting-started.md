# Getting started

## Choose your starting point

- **Building Alpha v2.1 from source?** Use the Mac instructions below. Open the repository from a recursive Git checkout of the intended revision. A source ZIP alone lacks the pinned submodules.
- **Using locally built tools?** Keep **Hazelnut.app** and the matching **HazelAuthoringTools** folder side by side. Install Python 3.9 or newer. Open the app, create a project in a writable folder and [try the tutorial](first-game.md). [Troubleshoot tool discovery](packaging.md#if-tools-are-missing).
- **Playing a game?** Keep the extracted game together and open **Nutella.app** on a compatible Mac. You don’t need Xcode, Python or a separate .NET installation.

## Prepare the source build

### Prerequisites installed by you

Use an Apple Silicon Mac with macOS 27 or later and Metal 4. Install Git, native Python 3.9+ with pip, and full Xcode with the macOS 27 SDK and Metal toolchain. Open Xcode once to complete setup. For an alternate Xcode location, set `HAZEL_DEVELOPER_DIR` to its `Contents/Developer` directory.

Use **Git with recursive submodules**. GitHub’s source ZIP omits the pinned projects. Allow network access for the first build. Setup checks the submodules, prepares Premake, Coral and the .NET 10 SDK, builds Hazelnut and Nutella, and compiles the Platformer scripts.

In a writable parent directory, choose an unused destination. The commands below stop if `Hazel-0.2.1-alpha` already exists or a step fails. If you already have this recursive checkout, run just the [setup and launch commands](../README.md#try-it) from its root.

```sh
test ! -e Hazel-0.2.1-alpha && test ! -L Hazel-0.2.1-alpha &&
  git clone --branch v0.2.1-alpha --recurse-submodules https://github.com/cringlekaden/Hazel.git Hazel-0.2.1-alpha &&
  cd Hazel-0.2.1-alpha &&
  python3 scripts/hazel.py setup --config Release &&
  python3 scripts/hazel.py run Hazelnut --config Release --no-restore
```

If setup stops, run `python3 scripts/hazel.py diagnose` and address the first missing prerequisite. After changing C++ code use [the build command](development.md#build-and-test). Windows and Linux currently have CPU and managed development paths only. See [platform requirements](platforms-and-dependencies.md).

### Windows and Linux development

These paths are for CPU and managed development. Use Git and Python 3.9 or newer with pip. On Windows x64 use Visual Studio 2022 or Build Tools with Desktop development with C++, the x64 compiler, MSBuild and the Windows SDK. Substitute `python` for `python3`.

On Ubuntu 24.04 x86-64 install the development packages first.

```sh
sudo apt-get update
sudo apt-get install -y build-essential git python3 python3-pip pkg-config libgssapi-krb5-2 libicu74 libssl3t64 zlib1g uuid-dev libgtk-3-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
```

Use [the development commands](development.md#build-and-test) for these targets. The remaining instructions use the Mac editor.

## Start playing

Choose **File → Open Project** and open `examples/Platformer/Platformer.hproj`. If you changed the scripts, choose **Project → Build Scripts**, click **Build Scripts** and wait for activation to succeed. With **Menu** open, press **Play** in the viewport and choose **Play** in the game. Move with A and D, jump with Space. **Stop** returns to the saved game design.

For a new project choose **File → New Project** and pick **2D Sprite Scene** or **3D Lit Scene**. Keep a primary camera for Play. [Make your first game](first-game.md) or [explore the examples](../examples/README.md).

For an imported character, select its skinned mesh. **Content Browser → Create → Skeletal Graph** creates the asset. **View → Animation Graph** brings its open editor back. Save the graph, choose **Bind to actor** and save the scene. [Build a pose](animation.md#build-a-pose).

[Ray-traced shadows and mirrors](editor-guide.md#compare-shadows-and-reflections) are optional previews in perspective Edit. Play and exports keep conventional rendering.

## From a starter to a moved game

1. Follow [Catch the square](first-game.md). Set a unique **Save namespace** in **Project → Project Settings → General** before using SaveData. Editor Play keeps progress only until Stop.
2. Stop Play. Save each edited asset, the scene and the project settings. Check the startup scene. **Save** follows the active document. Check each result after **Save All**.
3. Open **Project → Export Game**. Choose a new output folder outside your project, review the saved files and [resolve dynamic content](packaging.md#export-from-hazelnut). Export and extract the ZIP.
4. Launch **Nutella.app** from the extracted folder. Set a high score and quit. Move the entire extracted game, launch again and check the score. If progress disappears, compare the namespace spelling and make sure you launched the exported game under the same user account.

## Opening older projects

For [Alpha v2.1](releases/alpha-v2.1.md), preserve the exact spelling and case of `SaveNamespace`. Use one revision for the editor, tools, player and assemblies. Keep your previous tools and backups until you verify the new export.

For older OpenGL projects, keep the [Alpha v1 release](https://github.com/cringlekaden/Hazel/releases/tag/v0.1.0-alpha) and tools available until the upgraded game works.

1. **Back up first.** Quit the game and editor. Copy the entire project, including imported assets and scripts. Back up the [save directory](settings-and-resources.md) separately. A project copy can still address the same player saves.
2. **Open the copy.** Opening alone leaves the descriptor unchanged. If it requests OpenGL, editing is available but Play, Simulate and export are blocked. Choose **Project → Project Settings → Rendering → Migrate to Automatic**, then **Save**. This preserves VSync, drops legacy shader and texture slot options and keeps the original descriptor under `recovery/rendering-v1` in Hazel user data. A player backend override cannot migrate a project.
3. **Check scripts and assets.** Use the matching editor and tools. Rebuild trusted game source against the matching ScriptCore. Older binaries and custom build recipes may need changes. If a retired assembly is still in use, save and restart before retrying. Check **View → Problems**. [Reimport changed sources manually](assets.md) and check local material assignments.
4. **Test the round trip.** Confirm the startup scene, cameras, namespace and controls. If the game writes to `engine-ui-bindings` or a case variant, [recover that data and change slots](runtime-game-ui.md#games-using-engine-ui-bindings). Save, reopen and export again. Include levels loaded by name. Check the moved game and progress.
5. **If you need to roll back**, use the old tools with the untouched project and backed-up saves. Keep the new files separately. Older readers may reject newly saved data, including the [daylight settings](rendering.md#linked-daylight).
