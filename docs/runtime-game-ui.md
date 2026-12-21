# UI, audio and saves

## Build a menu

1. Choose **Scene Hierarchy → Add Entity → Runtime UI → Screen**. Enable **Initially open**. For a persistent HUD choose **Canvas** instead.
2. Select the screen and add a **Stack**. Add two **Button** children, reselecting the stack for each one. Set **Action identity** on the two buttons to `mute` and `resume`.
3. Choose **Fixed** for a specific size, **Content** to fit a label or **Fill** to use available space. Position controls with **UI Rect**. The stack positions its children.
4. [Build this script](scripting.md#attach-a-script), attach it to the screen and set the screen’s **Event owner** to that same entity. Save the scene. Press Play and try Tab and Enter, then click a button.

```csharp
using Hazel;

public class Menu : Entity
{
    void OnUpdate(float dt)
    {
        while (GameUI.TryConsumeEvent(out var e))
        {
            if (e.Kind != UIEventKind.Activated) continue;
            if (e.Action == "mute")
                Game.AudioVolume = Game.AudioVolume > 0 ? 0 : 1;
            if (e.Action == "resume")
            {
                Game.SimulationPaused = false;
                GameUI.PopScreen();
            }
        }
    }
}
```

Only the event owner receives these events. If a click highlights the button but nothing happens, check the owner’s script and the exact action spelling. For a clickable pause button that leaves the arrow keys available to gameplay, use pointer-only input as in [Endless Runner](../examples/EndlessRunner/Assets/Scenes/City.hazel).

Gamepad bindings apply to UI actions. Use `GameUI.GetBinding` and `GameUI.SetBinding` to inspect and change them. The gameplay `Input` API covers keyboard and mouse.

Opening a modal screen blocks gameplay input. To pause physics and animation, also set `Game.SimulationPaused = true`. UI, audio and **OnUpdate** continue. Handle menu events before returning early from paused gameplay.

## Play a sound

Copy a PCM WAV file into the project's Assets folder, for example `Assets/Audio/Jump.wav`. Select an entity and choose **Properties → Add Component → Audio Source**. Enter `Audio/Jump.wav` in **WAV under Assets**. Use a lowercase `.wav` extension and omit the `Assets/` prefix.

Set **Gain** between 0 and 1. Enable **Play on start** and press **Play** to listen. Enable **Loop** for background music. For a cue, call `GetComponent<AudioSourceComponent>().Play()` from a script on that entity. Calling Play again restarts it. Stop releases the voice. A scene supports 32 simultaneous voices. If `Play()` returns false, check the path and voice count. Look for audio warnings in **View → Console**. Keep visual feedback available when sound fails.

## Save progress

Open **Project → Project Settings → General**, enter a unique **Save namespace** and click **Save**. Use up to 96 ASCII letters, digits, dots, underscores and hyphens. Avoid a trailing dot or device names such as `CON`. Blank disables saves. Changing the name selects a different save history. In a project with a namespace, attach this counter to a text entity.

```csharp
using Hazel;

public class Counter : Entity
{
    int count;
    void OnCreate() => int.TryParse(SaveData.Read("count"), out count);
    void OnUpdate(float dt)
    {
        if (Input.WasKeyPressed(KeyCode.Space))
        {
            int next = count + 1;
            SaveData.Write("count", next.ToString());
            count = next;
        }
        GetComponent<TextComponent>().Text = count.ToString();
    }
}
```

A missing slot returns an empty string. Use the same naming rules for slots and 1–65,536 bytes of UTF-8 per value. Nutella saves outside the installation. Editor Play keeps an in-memory copy until Stop. [Storage locations](settings-and-resources.md) · [Runner high scores](../examples/EndlessRunner/Assets/Scripts/Source/Screens.cs)

For more controls, select the parent and return to **Add Entity → Runtime UI**. Try **ScrollView**, **Selectable List** or **Text Entry**.

### Protect existing progress

Keep the original spelling of both the namespace and slot. One cooperating player holds the namespace for its entire session, including scene changes. If startup reports that it is busy, close the other instance and retry. Two titles with the same namespace still share one history. Avoid running an older writer alongside the game.

The counter assumes a working save directory. In a game, handle `System.InvalidOperationException` from reads and writes. Tell the player when a save failed. If a value changed or a write could not be confirmed, read it again and compare before deciding whether to retry. An existing unreadable file raises an error. Keep it for recovery. Never interpret that error as a new game.

### Games using engine-ui-bindings

`engine-ui-bindings` and all ASCII case variants are permanently reserved for writes, even when absent and in Editor Play. Other names such as `engine-ui-bindings-2` are available if unused. A game can still read an existing, unambiguous v1 value using its original spelling. That includes the literal `default` and text that looks like bindings. A valid read alone cannot tell you who created the payload.

Nutella loads controls only from its separate settings file. Without a trusted override it uses project controls. Old custom bindings will not return automatically. Reapply them in the game to save them separately. Reset also affects only the separate settings. A damaged private file can block changes until reviewed.

If your title wrote that slot, change the game code to use a different key. Before shipping the change, stop all writers and retain an untouched backup of the original file. Verify the duplicate against the original by byte count and SHA-256. Establish ownership independently using the title’s code, release history and payload schema. If ownership is uncertain, preserve the file and seek a title-specific recovery decision.

For a confirmed game value, plan an explicit, opt-in copy of the validated payload to a verified free slot in the same namespace. Check for case aliases, use a new envelope with the new slot name and verify the result after restart. Keep the original. Hazel does not move or convert it. Leave the namespace and bundle identifier unchanged.
