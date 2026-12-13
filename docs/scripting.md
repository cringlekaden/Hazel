# Add C# behavior

Hazel scripts derive from `Hazel.Entity`. Scene entities own their authored fields; a project supplies its own assembly. Hazelnut and Nutella use the same managed API and RuntimeSession lifecycle.

## Build and reload

ScriptCore targets .NET 10. Use the matching Hazel authoring tools to rebuild older projects from `Assets/Scripts/Source`. Existing project descriptors and authored scene and prefab fields keep their formats. New projects use `Assets/Scripts/HazelScripts.csproj`. Rebuild binary-only dependencies for .NET 10 or obtain compatible versions from their authors. Players include a private runtime.

Hot reload requires unload-safe dependencies. Stop workers and timers, release handles and unsubscribe from process-wide events during teardown. Avoid caching script types in shared libraries. For example, implicit Newtonsoft.Json contracts can leave types in .NET component model caches. Explicit `[JsonObject]` contracts avoid that path for simple objects. Test nested types and converters too.

If Hazelnut reports a retained assembly, save your work and restart the editor before reloading again. A compatible library that retains types may still work in a standalone game that never replaces its script assembly.

## Create, compile and assign

1. Open a project in Hazelnut and select **Project > Create Script…**. Choose a namespace/class and open the source in your configured editor.
2. Add behavior, then use **Project > Build Scripts…**. Compilation needs [matched authoring tools](packaging.md#export-from-hazelnut) or a prepared checkout and the [platform prerequisites](getting-started.md#prerequisites-installed-by-you).
3. Select an entity, add **Script**, choose its class and assign supported public fields in Properties. Entity, prefab, sprite-region and clip fields use typed project/scene selectors.
4. Save and Play. **Project > Reload Scripts** reloads changed assemblies; Stop restores authored defaults.

A minimal script (replace the namespace with your project's namespace):

```csharp
using Hazel;

namespace MyGame {
    public class Drifter : Entity {
        public float Speed = 2;
        void OnUpdate(float dt) {
            var position = LocalTranslation;
            position.X += Speed * dt;
            LocalTranslation = position;
        }
    }
}
```

From the checkout, compile an example independently of native builds:

```sh
python3 scripts/hazel.py script-build tests/fixtures/Tutorial/Tutorial.hproj --config Debug
python3 scripts/hazel.py run Hazelnut --config Debug --project tests/fixtures/Tutorial/Tutorial.hproj
```

Use `python` on Windows. `run` launches existing products. Project source and SDK project files normally live in `Assets/Scripts/`; modules deploy to the descriptor's `ScriptModulePath` (examples use `Scripts/Binaries/<Project>.dll`). Debug/Release compilation workspaces stay in `build/`. Do not copy arbitrary assemblies into application Resources to replace project compilation.

## Lifecycle and identity

Use `OnCreate()`, `OnUpdate(float)` and `OnDestroy()` for runtime behavior. Cache component wrappers used repeatedly. `GetComponent<T>()` returns null when absent. Entity wrappers belong to a scene lifetime: check `IsValid`, reacquire after transitions and compare `.ID` within the same live scene rather than managed object-reference equality.

`Entity.Instantiate(prefab, position)` creates a detached subtree with remapped internal references. Its physics is usable immediately; managed startup runs at the safe lifecycle boundary and `As<T>()` is available after startup. `Destroy()` invalidates immediately and defers cleanup outside callback iteration. `LocalTranslation/Rotation/Scale` are local to the hierarchy; rotation is radians. Legacy `Translation` is world-space. Parenting requests are queued and report their result after a boundary.

`Scene.LoadScene("Scenes/Glasshouse.hazel")` requests a project-owned scene transition. The first accepted request wins until the next session boundary. Stop cancels pending work. See [Vesper Post](../examples/VesperPost/README.md) and [authoring contracts](authoring-reliability.md).

Loading/validation failure leaves the current runtime intact. A native failure after target startup begins retires that partial target and restarts the previous scene, preserving its scene/session identity but recreating scripts, physics, audio and UI state. Its component values remain on that scene; live managed fields restart from authored values. Reacquire script instances.

Recovery discards failed-target exit/transition requests and retired input. Accepted storage/gain changes and arbitrary script side effects are not rolled back. If restarting the previous scene also fails, the session stops and propagates the error. The host can report `RuntimeSession::GetError()`; recovery is not a transaction over game code.

### Assembly replacement and managed ownership

Build Scripts compiles into a configuration-specific workspace. A compiler error leaves the deployed module available. During Play, a replacement must load with the installed ScriptCore, provide the managed callback signatures Hazel invokes, supply the assigned classes in the running scene and allow Hazel to snapshot the live supported fields. A rejection keeps the previous assembly context, its instances and the scene running. Read the first build or reload diagnostic, repair the source and retry. To deliberately remove a running class, Stop and change its assignment.

Lifecycle callbacks run on the scene thread. Call Hazel APIs only on that thread. Use instance methods `void OnCreate()`, `void OnUpdate(float dt)` and `void OnDestroy()`. Each script generation owns its live instances. Entity wrappers carry a scene identity and a 64-bit UUID. `As<T>()` returns null for a live entity without a matching started script. Stored scalar/vector values use their managed widths, including a 16-bit UTF-16 `char`. Entity fields persist UUIDs, prefab fields persist project-relative paths and sprite fields persist sheet paths and stable region or clip IDs. Reflected class, method and field handles belong to one collectible assembly context.

A successful live reload recreates script instances and applies snapshots to fields whose names and types still match. Scene-owned authored overrides survive class edits and supply the next Play. Update, contact, sensor and marker callbacks must reacquire entity wrappers after a scene change. Hazel logs managed callback exceptions with the managed type and message.

## Connect UI, storage and audio

Author UI geometry/styles in Hazelnut. Assign a screen/control's **Event owner** to the controller entity; in its callback drain `GameUI.TryConsumeEvent`. Buttons on ordinary canvases can also use the documented unowned action-polling form. [Runtime UI](runtime-game-ui.md#connect-c-decisions) covers the distinction, silent setters and queued screen/tab requests; [UITutorial.cs](../tests/fixtures/Tutorial/Assets/Scripts/Source/UITutorial.cs) is a complete example.

[SaveData and audio](runtime-storage-audio.md) documents slot/payload validation, persistence boundaries and `AudioSourceComponent`. Player preferences and saves do not rewrite the project or editor profile.

Prepared games ship their runtime and compiled modules. Players need no compiler, Python or source SDK. Changed scripts and export require the [build toolchain](getting-started.md); [packaging](packaging.md) validates managed dependencies before distribution.

Component, text and emphasis RGB colors are linear; alpha is coverage. Use
`Hazel.Color.FromSRGB(new Vector4(r, g, b, a))` for a familiar display-color literal.
`ToSRGB` is the inverse RGB boundary helper; neither transforms alpha. Existing
linear values and scalar/gameplay vectors require no conversion. See [color](color.md).

### Character movement and pose input ownership

Character scripts can retain a controller and the rig's mesh renderer, then use SetMoveIntent, SetFacingIntent, RequestJump and named SetAnimationFloat / SetAnimationBool calls. Move intent is world-planar direction and metres per second. TryGetPrimaryCameraPlanarBasis supplies camera forward and right. A successful jump and a return to support have distinct fixed-tick identifiers in TryGetMotion. TryGetDisplacements returns metres from the latest completed tick. ActorPlanar measures actor-driven travel after obstruction. PlatformCarry, External and SupportRelative expose separate collision results. At 60 Hz, multiplying a step by 60 gives its average velocity. [Public reference character](../tests/fixtures/CharacterCourse/ED01/CharacterLocomotion.cs)

Ordinary character-clock graphs can declare Float ResolvedSpeed, Bool Grounded and Rising, Integer Turn and Trigger Jumped and Landed. The controller supplies those inputs. RequestedSpeed, character-relative axes, sprint and FootPlacementWeight are named inputs authored and written by the example script. An in-place controller supplies displacement and uses the completed actor step to choose the next gait. With SetRootMotion(true), a graph with an extracting root supplies the controller's requested displacement for the next step. Its directional inputs must remain available when starting from rest. For that actor the pre-contact evaluation observes the previous completed contact result. The in-place path evaluates after settlement. Both publish the post-contact pose once per simulation tick.

A named write updates the instance's pending input. Evaluation latches pending values at its next graph tick. A trigger used by a transition is consumed when that transition starts. In the editor, **Test this actor** writes to the same instance and the Inputs panel shows the last evaluated value and source. The next gameplay or controller write to that input takes ownership again.
