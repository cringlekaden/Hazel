# Engine development

[Build prerequisites](getting-started.md#prerequisites-installed-by-you) · [Dependency pins](platforms-and-dependencies.md) · [Contributing](../CONTRIBUTING.md)

## Find the code

[Hazelnut](../Hazelnut/src) edits documents and runs a scene copy in Play. [Nutella](../Nutella/src) loads the exported project. Both hosts use [RuntimeSession](../Hazel/src/Hazel/Scene/RuntimeSession.cpp).

```mermaid
flowchart LR
    A[Hazelnut Play] --> B[RuntimeSession]
    C[Nutella] --> B
    B --> D[Scene]
    D <--> E[Coral and ScriptCore]
    D --> F[SceneRenderer]
    F --> G[Metal 4]
```

- [Scene](../Hazel/src/Hazel/Scene/Scene.cpp) runs callbacks and simulation. [ScriptGlue](../Hazel/src/Hazel/Scripting/ScriptGlue.cpp) connects native code to [ScriptCore](../Hazel-ScriptCore/Source/Hazel).
- [HazelImport](../tools/HazelImport) cooks assets. [HazelProject](../tools/HazelProject/main.cpp) exposes the producer commands, including `import-gltf`, `reimport-gltf` and `prepare-environment`.
- [Scene collection](../Hazel/src/Hazel/Renderer/Scene/SceneCollection.cpp) resolves visible objects and material slots. [SceneRenderer](../Hazel/src/Hazel/Renderer/Scene/SceneRenderer.cpp) orders world rendering, presentation and screen UI. [RenderGraph](../Hazel/src/Hazel/Renderer/Graph/RenderGraph.cpp) checks dependencies between declared resource versions. The [Metal backend](../Hazel/src/Platform/macOS/Metal) owns the native resources and tracks GPU completion.

## Build and test

Edit [Premake](../premake5.lua) to change targets. Setup initializes recursive submodules, prepares pinned dependencies and builds the selected configuration. Run these commands from the checkout root to include the test targets and check the scripting host. On Windows use `python` in place of `python3`.

```sh
python3 scripts/hazel.py setup --config Release --tests &&
  python3 scripts/hazel.py test --config Release --only CoralSmoke
```

For subsequent edits rebuild the affected target and select its [test name](../scripts/internal/testing/native-tests.json). After the full test setup above, the ScriptCore and managed test assemblies are in place. For a scene change, rebuild the Premake target `MigrationSceneSmoke`. The dispatcher adds the `Migration` prefix itself, so pass `SceneSmoke` to `--only`.

```sh
python3 scripts/hazel.py build --config Release --tests --target MigrationSceneSmoke &&
  python3 scripts/hazel.py test --config Release --only SceneSmoke
```

On a Mac, `python3 scripts/hazel.py open` opens the generated Xcode workspace. Keep `--tests` on subsequent builds if you need test targets. Specify the same configuration when building, testing and launching. The dispatcher defaults to Debug.

[CI](../.github/workflows) selects Release by default. Reproduce a job with `python3 scripts/ci.py build Release` followed by `python3 scripts/ci.py test Release`. Windows and Linux exercise CPU and managed contracts. The Mac job checks shader delivery and rejects conflicting backend options before startup. It also launches both products when the runner exposes Metal 4. A passing job alone cannot establish hardware support, visual quality or frame rate.

## Packages

Start with both Mac Release hosts and their matching helpers. [Package the editor and tools](packaging.md#prepare-the-mac-editor) together. For a game, use [editor-export](packaging.md#export-from-source). The default combined package uses Platformer and needs its two dynamic levels reviewed and saved first.

After shader changes, rebuild both hosts. The following check compares the generated Metal artifacts with both completed host stages, then checks the same files in the supplied ZIPs. Set `out` to a folder containing only fresh Hazel product and tools archives from that build.

```sh
python3 -B scripts/macos/verify_shaders.py --config Release "$out"/*.zip
```

Omit the ZIP arguments to check only the host stages. On a mismatch rebuild the named host and create fresh packages in a new directory. Separately verify that an extracted game runs with the source directories unavailable. Keep the inventory, notices and checksum together.
