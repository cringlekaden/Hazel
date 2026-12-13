# UI, audio and saves

## Build a menu

1. Choose **Scene Hierarchy → Add Entity → Runtime UI → Screen**. Enable **Initially open**. For a persistent HUD choose **Canvas** instead.
2. Select the screen and add a **Stack**. Add two **Button** children, reselecting the stack for each one. Set their actions to `mute` and `resume`.
3. Choose **Fixed** for a specific size, **Content** to fit a label or **Fill** to use available space. Position controls with **UI Rect**. The stack positions its children.
4. Build this script, attach it to the screen and select that entity as the canvas **Event owner**. Press Play and try Tab and Enter, then click a button.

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

Only the event owner receives these events. For a clickable pause button that leaves the arrow keys available to gameplay, use pointer-only input as in [Endless Runner](../examples/EndlessRunner/Assets/Scenes/City.hazel).

Opening a modal screen blocks gameplay input. To pause physics and animation, also set `Game.SimulationPaused = true`. UI, audio and **OnUpdate** continue. Handle menu events before returning early from paused gameplay.

## Play a sound

Add **Audio Source** and select a PCM WAV file in Assets. Set Gain between 0 and 1. Enable Loop and Play on start for background music. For a cue, call `GetComponent<AudioSourceComponent>().Play()` from a script on that entity. Calling Play again restarts it. Stop releases the voice. A scene supports 32 simultaneous voices.

## Save progress

Set **Project Settings → General → Save namespace** once. Blank disables saves. Changing the name selects a different save history. In a project with a namespace, attach this counter to a text entity.

```csharp
using Hazel;

public class Counter : Entity
{
    int count;
    void OnCreate() => int.TryParse(SaveData.Read("count"), out count);
    void OnUpdate(float dt)
    {
        if (Input.WasKeyPressed(KeyCode.Space))
            SaveData.Write("count", (++count).ToString());
        GetComponent<TextComponent>().Text = count.ToString();
    }
}
```

A missing slot returns an empty string. Use short portable slot names and 1–65,536 bytes of UTF-8 per value. Nutella saves outside the installation. Editor Play keeps an in-memory copy until Stop. [Storage locations](settings-and-resources.md) · [Runner high scores](../examples/EndlessRunner/Assets/Scripts/Source/Screens.cs)

For layouts, text input, lists, scrolling and styles, open the [interactive UI tutorial](../tests/fixtures/Tutorial/README.md).
