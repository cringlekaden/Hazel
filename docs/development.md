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
    F --> H[OpenGL 4.1]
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

[CI](../.github/workflows) runs one Release build per host. Use the [dispatcher](../scripts/ci.py) to reproduce a job with `build Release`, then `test Release` and, on Windows or Linux, `package Release`. Linux headless graphics need Xvfb, xauth, libxtst6 and mesa-utils. Select Debug manually to investigate a failure.

## Packages

Use a clean Release build with tests. These commands package existing products and create the matching editor tools.

```sh
python3 scripts/hazel.py package
python3 scripts/hazel.py package-tooling
```

The default player includes Platformer. For a different game use [editor-export](packaging.md#export-from-source). Check the extracted archive with source directories unavailable. Keep the file inventory, notices and archive checksum together.
