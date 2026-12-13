# Downloads and standalone games

A prepared game includes **Nutella**, project assets, required compiled scripts and its runtime dependencies. Players need a supported [selected backend](backend-selection.md) (OpenGL 4.1 or native Metal 4 on supported Apple Silicon/macOS) and the [deployment baseline](platforms-and-dependencies.md#platform-status), without Python, a compiler or the Hazel source SDK.

## Choose a snapshot

Choose a successful development run for [Windows x64](https://github.com/cringlekaden/Hazel/actions/workflows/windows.yml?query=branch%3Afeature%2F3d-foundations) or [Linux x64](https://github.com/cringlekaden/Hazel/actions/workflows/linux.yml?query=branch%3Afeature%2F3d-foundations). Match the commit across downloads. Trusted Release builds retain previews for 14 days. There is no official release.

Both platforms package Hazelnut, Nutella with Vesper Post, and standalone Vesper Post, Cairn Relay and Night Flight. On Windows, Projects contains five editable projects. HazelSDK provides Release static libraries, headers, ScriptCore and a Premake include for MSVC 2022 x64. For the editor alone, extract Hazelnut and launch Hazelnut.exe. For scripting and export, place HazelAuthoringTools beside that executable. Install Python 3.12 x64. The matched authoring component supplies the .NET SDK and reference packs. Check readiness from PowerShell in the editor directory.

```powershell
python HazelAuthoringTools/scripts/hazel.py --authoring-cache "$env:LOCALAPPDATA/Hazel/Tools" authoring-preflight --operation export --config Release
```

Use a [source checkout](getting-started.md#clone-the-source) if a matching artifact is unavailable. CI downloads require sign-in and expire. The local review includes all five editable projects. For editable source examples see [the collection](../examples/README.md).

## Verify and run a download

1. Extract the outer ZIP for Actions downloads. For a local review start with the provided archives.
2. Check the sibling checksum from that directory with `shasum -a 256 -c filename.zip.sha256` on Mac or `sha256sum -c filename.tar.gz.sha256` on Linux. On Windows compare `Get-FileHash filename.zip -Algorithm SHA256` with the supplied digest.
3. Extract the inner archive preserving its layout. On Mac use `ditto -x -k filename.zip Install`. Put **HazelAuthoringTools** from the matching tools archive beside **Hazelnut.app**. Open Hazelnut, then **File → Open Project** on a writable extracted example. Build scripts before playing a scripted source example. Prepared games need neither Python nor a compiler.
4. Linux: `./Nutella`. Windows: `./Nutella.exe`. macOS: open `Nutella.app`, or run `Nutella.app/Contents/MacOS/Nutella`. Linux/Windows discover the single root `.hproj` beside the executable; Mac bundles discover it in `Contents/Resources/Project`, independently of cwd. Use `--project path/to/Game.hproj` to select explicitly; `--list-projects` lists installation candidates without starting graphics.

`build.json` records source/configuration/platform and dirty-state metadata; `SHA256SUMS` inventories extracted files. Linux may verify that inventory with `sha256sum -c SHA256SUMS` from the extracted root. Official Ubuntu builds require glibc 2.39 or newer. Linux also supplies ICU, OpenSSL and time zone data for the private .NET runtime. Locally built rolling-distribution archives inherit the host baseline. Packages use the system OpenGL driver; test Mesa is not shipped.

## Export from source

After [setup](getting-started.md), run from the checkout (Windows: `python`):

```sh
python3 scripts/hazel.py build --config Release
python3 scripts/hazel.py script-build examples/VesperPost/VesperPost.hproj --config Release
python3 scripts/hazel.py run Nutella --config Release --project examples/VesperPost/VesperPost.hproj
python3 scripts/hazel.py package --app Nutella --project examples/VesperPost/VesperPost.hproj --name VesperPost --output dist/games
```

`run` launches existing products; `package` validates/packages existing Release native and script outputs. Neither compiles changed project scripts. Output: `dist/games/VesperPost-linux-x86_64-Release.tar.gz`, `VesperPost-windows-x86_64-Release.zip` or `VesperPost-macos-arm64-Release.zip`, with archive checksum. Substitute another project/name to export it.

On macOS, add `--metal --fps-limit 30` to the Nutella run command to enable display synchronization and cap presentation at 30 FPS. The same options work on the packaged player. Use the macOS Window menu or Control-Command-F to enter or leave native full screen.

The targeted build/export alternative is:

```sh
python3 scripts/hazel.py editor-export examples/VesperPost/VesperPost.hproj --name VesperPost --output dist/games
```

Both `--name` and `--output` are required. This incrementally builds Release Nutella, ScriptCore and audit tools, compiles the project's Release scripts when native asset inspection finds assigned script classes, then packages. The native build uses Premake and two compiler jobs. The temporary scripted build keeps the C# sources and `Assets/Scripts/HazelScripts.csproj`. Projects with older source layouts can build directly from `Assets/Scripts/Source`. For additional managed dependencies, add file references to `HazelScripts.csproj` and keep their assemblies beside the built game DLL. Rebuild binary-only .NET Framework plugins for .NET 10 before export. The player ships their compiled assembly and cooked model resources. The player inventory omits raw FBX, glTF and GLB models, including unimported models under Assets. The native dependency audit selects accepted cooked geometry. Retired generations and producer sidecars stay in the project. An image bound separately by a sprite or material still ships. Review redistribution rights for the cooked models, animations and textures before sharing a game. Plain `package` without app/project arguments builds neither: it packages both applications using Vesper Post.

## Export from Hazelnut

macOS source SDK readiness, script compilation and bundle production are
implemented. Local ad-hoc bundles passed isolated native/managed/rendering and
actual-product startup/shutdown checks; observed editor/runtime interaction and
outstanding manual/distribution checks are recorded separately.
Script readiness and Release export readiness are separate capabilities.

Choose the [display name, icon and splash](editor-guide.md#set-the-game-identity) on the **Application** tab of **Project → Project Settings…**. Existing projects use their project name, the Hazel icon and a banner during initialization. Custom artwork and **Disabled** need no Hazel credit screen. The first normal presentation replaces the splash. Invalid custom images block export. If a loose file is damaged after export, the player logs the path and keeps the installed icon or skips the splash.

Export builds platform icons before signing and inventory. The launcher filenames stay stable for scripts. The display name appears in the window title, macOS bundle metadata and Linux desktop entry. On Linux, run `./install-desktop.sh` in the extracted folder to add the launcher to your applications menu. Repeat after moving the folder.

Save the desired startup scene on the **Project** tab and open **Project > Export Game…**. Check the target and choose a destination outside the project's Assets folder. Enter a package name using letters, digits, underscores or hyphens, beginning with a letter or digit. Click **Export**. When prompted about unsaved work, save it or choose **Export Saved Files (Keep Drafts)**. After success, **Reveal Package** locates the archive. If the destination already contains that archive, change the name or folder and export again.

A packaged editor can edit, save, import natively and play a prepared project immediately. **Build Scripts** and **Export** resolve tools in the background. The editor looks for the matching `HazelAuthoringTools` beside `Hazelnut.app` on macOS or beside the editor executable on Windows and Linux. Development executables can use their prepared checkout. Content-only export uses the prepared runtime. Scripted export builds Release scripts in a saved project copy before packaging it. You can cancel an installed export before archive publication.

If tools are missing or mismatched, use **Install Build Tools** in the blocked operation and **Retry** after placing the matched component. If a custom path is stale, **Use Automatic** clears the failed override and keeps the operation inputs. Configure explicit machine choices in **Edit > Editor Preferences… > Developer Tools**. The progress and result buttons lead to the matching Console operation, with paths, versions and raw output in its diagnostics.

To produce the optional component from matched Release products, run
`python3 scripts/hazel.py package-tooling --output dist` after a Release build.
Extract the archive and place its `HazelAuthoringTools` directory at the editor
installation. The component contains the pinned .NET SDK, packaging code,
native auditors and a prepared Nutella template. With Python available, script
compilation and installed export run offline using the bundled SDK and targeting
packs. Export each target on its own OS.

## Development-branch Metal packages

On `feature/3d-foundations`, macOS `package` additionally produces the engine raster
shader artifacts and the Dear ImGui, XeGTAO and TemporalAA native libraries from authoritative sources.
Build Release first; the ordinary macOS app targets also build `MetalShaderTools`.
Packaging requires the full Xcode shader toolchain; running the bundle does not.
OpenGL GLSL remains included for explicit OpenGL selection and Automatic on platforms without native Metal 4. Native MSL authoring sources and
producer tools are excluded from the bundle.

Select Metal explicitly from any working directory:

```sh
/path/to/Nutella.app/Contents/MacOS/Nutella --metal
/path/to/Hazelnut.app/Contents/MacOS/Hazelnut --metal
```

`test-packages --profile native` checks pristine macOS products on **both**
backends, denying source/SDK/Homebrew access. Metal launches additionally deny
external Metal-source reads and developer shader compilers, using private
storage and precompiled libraries. This is actual application packaging, distinct
from shader-only relocation. [Metal qualification scope](backend-selection.md#metal-qualification-scope) identifies the tested candidate and remaining platform checks. It does not
certify signed public distribution or every supported Mac GPU.

## macOS bundle qualification

Bundle layout is `Contents/MacOS/<app>` and `Contents/Resources`. `Contents/Resources/Scripts` contains Hazel-ScriptCore, Coral.Managed and the private .NET runtime under `dotnet/`. SDK compilers, headers and reference packs stay in the separate authoring component. Packaging checks native arm64 architecture, minimum versions, install names/rpaths and signs inside-out after all modifications. `build.json` carries exact source/provenance; `Info.plist` uses ordinary development bundle version `0.1.0`/`1` rather than encoding Git hashes as Apple version numbers.

```sh
python3 scripts/hazel.py package --project /absolute/prepared/Game.hproj --output dist
python3 scripts/hazel.py test-packages --output dist
python3 scripts/hazel.py test-packages --output dist --interactive
```

The automated runner extracts into a spaces/Unicode path, verifies checksums and signatures, then launches each pristine product with private storage, restricted PATH and source/SDK/Homebrew reads denied. Its maintained `--smoke-test` mode requires 60 real application frames, engine draw submissions, an accepted ordinary close request and completed teardown; it never dismisses document guards. Missing private storage fails before application construction. Mapped native libraries and unchanged signatures are checked after execution.

Separate test-only probes in disposable bundle copies verify pixel readback/picking, managed RuntimeSession lifecycle and runtime-loaded CoreCLR libraries. Product frame/submission counts alone are not pixel-correctness evidence. `--interactive` adds observed physical dialogs/input/window checks using the same isolated installation and private storage. A timeout is a failure, not a skip/pass; unattended frames do not establish physical interaction.

Add `--interactive-app Hazelnut` or `--interactive-app Nutella` to qualify desktop behavior separately. The other app is explicitly reported unexecuted; both are required for complete desktop acceptance. Per-attempt desktop logs remain under `build/testing/packages/macos/desktop-*/`.

Bundles are locally **ad-hoc signed** only. Developer ID, notarization and fresh-download Gatekeeper acceptance have not been performed. Do not remove quarantine or weaken security to treat this local evidence as public distribution acceptance. No Mac application/SDK release is published by this workflow.

## What travels with the game

Exports carry the descriptor and eligible project Assets, Resources/fonts/shaders/ScriptCore, Coral.Managed, a private .NET 10 runtime, native dependency closure, `LAUNCH.txt`, `build.json`, file/archive checksums and licenses. Project README/NOTICE/LICENSE files are copied when present. Intermediate script projects, build outputs and debugging symbols are excluded according to the maintained inventory rules; assets are not pruned merely because a scene does not currently reference them.

Nutella exports the accepted native prefab, manifest, mesh generation, materials and cooked images. It omits glTF originals, authoring snapshots, retired geometry and import-only sidecars. If a scene independently references an image that also served as an import sidecar, the native dependency audit includes that image. Hazelnut distributions retain the source snapshots for reimport. Independently stored project files follow the ordinary asset rules.

Native audit validates scene/prefab ownership, sprites, styles, font families/faces/notices and audio. Python checks package inventory and deployment. PackageAudit checks the exact shipped assemblies and framework metadata for managed dependencies, script classes and project P/Invoke declarations. Missing/external resources fail export; source SDK paths are not a deployment fallback. [Licensing and provenance](platforms-and-dependencies.md#licensing-and-provenance) lists authoritative notices. Keep project asset notices alongside their assets and verify the relocated package before sharing it.

## Content-only projects and imported assets

Unassigned script stubs need no compiled project module. Native scene/prefab
inspection supplies actual required class names; assigned scripts require the
configured valid module/class and managed dependency closure. Present assemblies
are audited even when unused. Validation failure preserves the accepted archive.

Mesh/material/import documents use the same native dependency authority: accepted
geometry artifacts, material images, mesh references and detached prefabs must be
in the package inventory. Original GLB bytes/parser are not runtime dependencies. Source copyright text
is retained in the accepted manifest; keep separate model license files with assets.
A content-only Rendering Reference package includes both frozen Core_v1 and
additive Import_v1 metadata; its 2D startup runs normally. Mesh components run on this implementation branch through the shared 3D scene
renderer; historical master snapshots may predate that capability.

Packaged Hazelnut carries its matching native `HazelProject` sibling helper, so
GLB import and native material authoring require no Python or scripting SDK.
Script builds and export use the matched authoring component or a compatible prepared source checkout. On macOS the
helper participates in the app's native dependency audit and inside-out signing.

## Cooked glTF textures

Nutella export includes `.htex` assets with their authored mip levels and
portable BC7/RGBA8 alternatives. Original glTF, GLB, KTX2 and import sidecars
are excluded through the native dependency closure. Hazelnut export retains
owned import sources for reimport. Devices choose one texture representation
at load time. For a controlled fallback comparison, start the app with
`HAZEL_FORCE_RGBA8_TEXTURES=1`.

The [texture demo](../tests/fixtures/TextureCompression/README.md) includes a
reproducible Apple relocation check with distinct profiles for Metal BC7,
Apple OpenGL 4.1 and forced Metal RGBA8.

## Public animation examples

Use [Cairn Relay](../examples/CairnRelay/Assets/Licenses/Credits.md) for the distributable character and animation sources. Keep private Mixamo and Y Bot source files, cooked generations, captures and packages out of distributions. See [asset rights](platforms-and-dependencies.md#licensing-and-provenance).

The checked-in RiggedSimple geometry and Cesium attribution were byte-verified against Khronos glTF Sample Assets revision `4995a638c96dbc94376d3d6164e70fee3ac7f7a2`. The GLB SHA-256 is `3a79dabb67bb0cd598a18d08b954d9d357c27c30672f82ef5d3f4e7fe6ca3401`. Its notice identifies Cesium (2017) and CC BY 4.0. Retain the attribution, license link and conversion description when preparing a cooked example. [Pinned upstream model and notice](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/RiggedSimple)
