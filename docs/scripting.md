# C# scripting

Hazel hosts .NET 10 through Coral. Setup and the matching authoring tools supply the SDK. Exported games include their own runtime.

## Attach a script

1. Choose **Project → Create Script**. Open the new file in `Assets/Scripts/Source`.
2. Add a class derived from `Hazel.Entity`. Try [Catch the square](first-game.md) for a complete script.
3. Choose **Project → Build Scripts**. Select an entity and use **Add Component → Script**. Pick the class and assign any public fields in Properties.
4. Save the scene. Press **Play** and click the viewport. **Stop** returns to the authored values.

A build error leaves the last compiled assembly available. Start with the first error in **Console**. Use **Reload Scripts** to load a module you compiled outside the editor.

## When code runs

| Callback | Typical work |
| --- | --- |
| `void OnCreate()` | Find scene entities, cache components and read progress. |
| `void OnUpdate(float dt)` | Read input and UI events. Multiply per-second movement by `dt`. |
| `void OnDestroy()` | Stop workers and timers, release handles and unsubscribe from events. |

Call Hazel APIs on the scene thread. Reacquire references when the scene changes. `Destroy()` invalidates a wrapper immediately. `GetComponent<T>()` returns null when the component is missing.

[Level.cs](../examples/Platformer/Assets/Scripts/Source/Level.cs) uses `Scene.LoadScene("Scenes/Level2.hazel")` to request a scene change. The first accepted request wins until the transition. Return from the current update after requesting it.

## Dependencies and hot reload

Add compatible assembly references to `Assets/Scripts/HazelScripts.csproj`. Keep required libraries beside the game DLL. Hot reload recreates script instances and restores supported fields with matching names and types.

**Every dependency must let go of the old script assembly.** Process-wide caches, event subscriptions and running threads can keep it alive. If Hazelnut reports a retained assembly, save your work and restart before reloading. A compatible library that prevents reload can still work in an exported game.

[Input and movement](physics.md) · [Menus and saves](runtime-game-ui.md) · [API reference](api.md)
