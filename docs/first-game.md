# Catch the square

Watch a blue square bounce from side to side. Press Space when the title turns green to score. A miss resets the streak.

Start with [Hazelnut and matching authoring tools](getting-started.md), Python and an external text editor.

## Create the project

1. Choose **File → New Project → 2D Sprite Scene**. Name it **Catch**, choose a parent folder in **Location**, then click **Create and Open**.
2. In **Project → Project Settings → General**, set **Save namespace** to `games.Catch` and click **Save**. A blank namespace disables saving. If you already use this namespace, choose a fresh one. Keep it unchanged across updates.
3. In **Project → Create Script**, use namespace `Catch` and class `Target`. Click **Create and Open Script**. Replace the contents of `Assets/Scripts/Source/Target.cs` in your external editor with the code below and save the file.

```csharp
using Hazel;

namespace Catch;

public class Target : Entity
{
    public float Speed = 4;
    TextComponent hint, title;
    int streak, best;
    float direction = 1;

    void OnCreate()
    {
        hint = FindEntityByName("Screen UI hint").GetComponent<TextComponent>();
        title = FindEntityByName("Welcome").GetComponent<TextComponent>();
        int.TryParse(SaveData.Read("best"), out best);
    }

    void OnUpdate(float dt)
    {
        var p = Translation;
        p.X = System.Math.Clamp(p.X + direction * Speed * dt, -5f, 5f);
        if (System.Math.Abs(p.X) >= 5) direction = -direction;
        Translation = p;

        bool ready = System.Math.Abs(p.X) >= 4;
        title.Text = ready ? "NOW!" : "Catch the square";
        title.Color = ready
            ? new Vector4(0, 1, 0, 1) : new Vector4(0, 0.3f, 1, 1);
        if (Input.WasKeyPressed(KeyCode.Space))
        {
            streak = ready ? streak + 1 : 0;
            if (streak > best)
            {
                best = streak;
                SaveData.Write("best", best.ToString());
            }
        }
        hint.Text = $"Space on green     Streak {streak}     Best {best}";
    }
}
```

## Build and play

1. Open **Project → Build Scripts** and click **Build Scripts**. Saving C# changes the source file. Play uses the active assembly, which can still be the previous build after an error. Check **View → Problems**, fix the first error and click **Retry** if needed.
2. Once the new build activates, select **One meter sprite** in Scene Hierarchy. Choose **Properties → Add Component → Script**, select `Catch.Target` under **Class** and save the scene.
3. Press **Play** and click the viewport. The title turns green near each end. Tap Space while it’s green. Hold Space to see why the game uses a press event.
4. Press **Stop** and reselect the sprite. Under **Script → Speed**, choose **Create override… → Create explicit override**. The override starts at zero. Set it to 7 and play again. If the square stays still, check its speed, its script class and **View → Problems**. Stop, save and reopen the scene. Check that **One meter sprite** still uses `Catch.Target` at speed 7.

![Catch running in Nutella with a blue title, the square to its right and the streak and best score in the top left.](images/v2/catch.png)

*The exported game between scoring windows. If the title still says “Starter 2D”, check that the build activated and that Catch.Target is on the sprite.*

If Play stops in `OnCreate`, check the **Save namespace** and the starter’s **Welcome** and **Screen UI hint** names. Use the hierarchy names even if you changed the text displayed on screen. The script looks them up once when Play starts.

## Take the game with you

Progress in Play lasts until Stop. Save your scene edits, then [export the game](packaging.md#export-from-hazelnut). Extract the archive outside your project and open **Nutella.app**. Score a point, quit, move the entire extracted folder to a new location on the same Mac and launch the game again under the same account. **Best** should still show your high score. The game keeps [progress outside the app](runtime-game-ui.md#save-progress).
