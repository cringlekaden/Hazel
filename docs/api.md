# C# API reference

All types below are in `Hazel`. Follow a type name for its complete public signatures. [Attach a script](scripting.md) · [ScriptCore source](../Hazel-ScriptCore/Source/Hazel)

## Scene and input

| Type | Members and behavior |
| --- | --- |
| [Entity](../Hazel-ScriptCore/Source/Hazel/Scene/Entity.cs) | `ID` identifies a live scene entity. Check `IsValid` after destruction or a scene change. `Translation` is world space. `LocalTranslation`, `LocalRotation` (radians) and `LocalScale` are relative to the parent. |
| [Prefab](../Hazel-ScriptCore/Source/Hazel/Scene/Prefab.cs) | `Entity.Instantiate(prefab, position)` returns a new subtree. `As<T>()` needs a started script instance. |
| [Scene](../Hazel-ScriptCore/Source/Hazel/Scene/Scene.cs) | `LoadScene(path)` queues one asset-relative scene change. [Linked daylight](scripting.md#linked-daylight) exposes `SolarTime`, `DaylightRate`, `DaylightPaused` and `DaylightHaze`. |
| [Input](../Hazel-ScriptCore/Source/Hazel/Input.cs) | `IsKeyDown(key)` repeats while held. `WasKeyPressed(key)` reports a new press. `GetMouseWorldPosition(out point)` intersects the viewport ray with Z = 0. Request pointer capture during a focused gameplay update with `CapturePointer(true)`. Check the return value and release with `CapturePointer(false)`. [Key codes](../Hazel-ScriptCore/Source/Hazel/KeyCode.cs) |
| [Game](../Hazel-ScriptCore/Source/Hazel/Scene/Game.cs) | `SimulationPaused`, `AudioVolume`, `Exit()`. [Runtime rendering options](../Hazel-ScriptCore/Source/Hazel/Scene/ViewOptions.cs) |

## Components

| Type | Members and behavior |
| --- | --- |
| [CameraComponent](../Hazel-ScriptCore/Source/Hazel/Scene/Components.cs) | `Activate()` cuts to this camera. `Activate(seconds)` requests a transition. Different projections cut immediately. `SetFlare(strength, soft)` takes 0–1 and selects Soft or Classic. |
| [Rigidbody2DComponent](../Hazel-ScriptCore/Source/Hazel/Scene/Components.cs) | `LinearVelocity` in world units per second. Change `Type` to switch body mode. |
| [CharacterControllerComponent](../Hazel-ScriptCore/Source/Hazel/Scene/CharacterControllerComponent.cs) | `SetMoveIntent(direction, speed)` uses world XZ and 0–30 m/s. `RequestJump()` queues an attempt. `TryGetMotion(out motion)` reads the previous tick. [Example](physics.md) |
| [Body3DComponent and Physics3D](../Hazel-ScriptCore/Source/Hazel/Scene/Physics3D.cs) | Collision callbacks receive the other entity ID and tick. Ray and sphere casts take a displacement. Virtual characters are excluded. |
| [MeshRendererComponent](../Hazel-ScriptCore/Source/Hazel/Scene/MeshRendererComponent.cs) | `SetAnimationFloat(name, value)` and `SetAnimationBool(name, value)` write pending inputs on one rig. Names and types must match the graph. |
| [SpriteAnimationComponent](../Hazel-ScriptCore/Source/Hazel/Scene/Sprite.cs) | `Play(clip)`, `Pause()`, `Resume()`, `Stop()`. [Example](animation.md) |
| [GameUI](../Hazel-ScriptCore/Source/Hazel/Scene/GameUI.cs) | `TryConsumeEvent(out e)` returns one owned event. Inspect `Kind`, `Action` and `Source`. |
| [TextComponent and AudioSourceComponent](../Hazel-ScriptCore/Source/Hazel/Scene/Components.cs) | Setting `Text` clears emphasis. `SetRichText` replaces text and spans together. Audio `Play()` returns false when playback is unavailable. |
| [SaveData](../Hazel-ScriptCore/Source/Hazel/Scene/SaveData.cs) | `IsPersistent`, `Read(slot)`, `Write(slot, payload)`. Invalid data and I/O failures throw. Writes to `engine-ui-bindings` in any case throw, including in Play. [Examples and recovery](runtime-game-ui.md#save-progress) |
