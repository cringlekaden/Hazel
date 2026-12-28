# C# scripting

Hazel hosts .NET 10 through Coral. Setup and the matching authoring tools supply the SDK. Exported games include their own runtime.

## Attach a script

1. Choose **Project → Create Script**. Enter a namespace and class, then click **Create and Open Script**.
2. Edit the generated `Hazel.Entity` class in `Assets/Scripts/Source` with your external editor. Save the file. Try [Catch the square](first-game.md) for a complete script.
3. In Edit, choose **Project → Build Scripts** and click **Build Scripts**. Wait for activation to succeed. Select an entity and use **Properties → Add Component → Script**. Pick the class and assign any public fields.
4. Save the scene. Press **Play** and click the viewport. **Stop** returns to the authored values.

To try the generated example in Starter 3D, [make a prefab](assets.md#prefabs) from the cube. Add the example script to a separate empty entity and move it beside the cube. Under **Properties → Script**, create an override for **SpawnAsset** and choose the prefab. Save, press **Play**, click the viewport and press Space. Press R to remove the new cube.

The scene supplies its camera and environment. Leave the camera and linked sun in the scene when making a prop. If a spawn fails, check **View → Console** for the prefab or component to fix. A second primary camera or a light beyond the scene limit can prevent insertion.

A scene without assigned scripts can open and play without a compiler. Its project DLL may still be unloaded. Use **Reload Scripts** to discover classes in a trusted prebuilt game DLL. For a binary-only project, supply the matching .NET 10 DLL and its dependencies beside it. Keep ScriptCore separate from the game DLL.

## When Play uses old code

Saving C# changes the source. Play uses the active assembly. **Build Scripts** compiles the saved files with the offline project recipe. Hazelnut checks the staged assembly, dependencies and classes required by the open scene before replacing the game DLL. A failed compile or missing class can leave the previous build active. Build only trusted projects.

- Check **View → Problems** for the current failure and **View → Console** for compiler output. Fix the first error, save and click **Retry**.
- If activation reports a missing class, check its full namespace against the entity’s **Script** assignment. Restore the class or correct the assignment and save the scene.
- If the game DLL references legacy `mscorlib`, rebuild for .NET 10 against the matching ScriptCore. For a binary-only project, obtain a compatible game DLL and dependencies from its author.

## When code runs

| Callback | Typical work |
| --- | --- |
| `void OnCreate()` | Find scene entities, cache components and read progress. |
| `void OnUpdate(float dt)` | Read input and UI events. Multiply per-second movement by `dt`. |
| `void OnDestroy()` | Stop workers and timers, release handles and unsubscribe from events. |

Wait until `OnCreate` to use the entity. The constructor runs before Hazel attaches the scene identity. If `OnCreate` throws, the failed instance receives neither `OnUpdate` nor `OnDestroy`. Clean up partial initialization yourself. Check the reported class and exception, fix it and retry Play. An ordinary `OnUpdate` error can recur on the next frame.

Call Hazel APIs on the scene thread. Reacquire references when the scene changes. `Destroy()` invalidates a wrapper immediately. `GetComponent<T>()` returns null when the component is missing.

[Level.cs](../examples/Platformer/Assets/Scripts/Source/Level.cs) uses `Scene.LoadScene("Scenes/Level2.hazel")` to request a scene change. The first accepted request wins until the transition. Return from the current update after requesting it. Include dynamically loaded scenes in [Build Settings](packaging.md#export-from-hazelnut). For Platformer, include both Level1 and Level2.

## Linked daylight

In a scene-referred project choose **Scene Settings → Environment → Source → Linked daylight**. Link an enabled directional light and select **Position → Local solar time**. In a script callback, these overrides affect only the running scene.

```csharp
Scene.SolarTime = 6.42;       // Hours, wrapping at 24
Scene.DaylightRate = 4f;      // Solar minutes per second, −240 to 240
Scene.DaylightPaused = false;
Scene.DaylightHaze = 1.26f;   // Aerosol multiplier, 0.25 to 3
```

Haze also works with a linked manual sun. Clock operations require **Local solar time**. Independent scenes reject these calls. Restart reads the authored [lighting settings](rendering.md).

## Dependencies and hot reload

Add compatible assembly references to `Assets/Scripts/HazelScripts.csproj`. Keep required libraries beside the game DLL. Hot reload recreates script instances and restores supported fields with matching names and types.

**Every dependency must let go of the old script assembly.** Process-wide caches, event subscriptions and running threads can keep it alive. If Hazelnut reports a retained assembly, save your work and restart before reloading or switching projects. A compatible library that prevents reload can still work in an exported game.

[Input and movement](physics.md) · [Menus and saves](runtime-game-ui.md) · [API reference](api.md)
