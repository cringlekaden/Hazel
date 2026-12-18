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
- [Scene collection](../Hazel/src/Hazel/Renderer/Scene/SceneCollection.cpp) resolves visible objects and material slots. [SceneRenderer](../Hazel/src/Hazel/Renderer/Scene/SceneRenderer.cpp) orders world rendering, presentation and screen UI. [Platform code](../Hazel/src/Platform) owns backend resources.

## Build and test

Edit [Premake](../premake5.lua) to change targets. Setup creates native projects and builds one configuration. Use `python` on Windows. In a recursive checkout run the following commands to test the scripting host.

```sh
python3 scripts/hazel.py setup --config Release --tests
python3 scripts/hazel.py test --config Release --only CoralSmoke
```

For subsequent edits rebuild just the affected target, for example `python3 scripts/hazel.py build --config Release --tests --target MigrationSceneSmoke`, then run `python3 scripts/hazel.py test --config Release --only SceneSmoke`. On a Mac, `python3 scripts/hazel.py open` opens the Xcode workspace.

[CI](../.github/workflows) runs one Release build per host. Reproduce a job with `python3 scripts/ci.py build Release` followed by `python3 scripts/ci.py test Release`. Windows and Linux exercise CPU and managed contracts. macOS adds product startup, presentation and shutdown when the runner exposes Metal 4. Select Debug manually to investigate a failure.

## Packages

For runnable packages, use a clean Apple Silicon Release build with tests. These commands package existing products and create the matching editor tools.

```sh
python3 scripts/hazel.py package --app Hazelnut
python3 scripts/hazel.py package-tooling
```

For a game use [editor-export](packaging.md#export-from-source). The default combined package also needs Platformer’s two dynamic levels reviewed and saved first. Check the extracted archive with source directories unavailable. Keep the file inventory, notices and archive checksum together.
