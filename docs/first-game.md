# Catch the square

Watch a blue square bounce from side to side. Press Space when the title turns green to score. A miss resets the streak.

![The running game in Nutella](images/Catch.png)

1. In **File → New Project**, choose **Starter 2D**, name it **Catch** and choose **Create and Open**.
2. In **Project → Project Settings → General**, set the save namespace to `games.Catch` and save. This gives your high score a home.
3. In **Project → Create Script**, use namespace `Catch` and class `Target`. Replace the generated file with the code below.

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

4. Choose **Project → Build Scripts**. Select **One meter sprite** in Scene Hierarchy. In **Properties → Add Component → Script**, select `Catch.Target`. Save the scene.
5. Press **Play** and click the viewport. The title turns green near each end. Tap Space while it’s green. Hold Space to see why the game uses a press event.
6. Press **Stop**, change **Speed** in Properties to 7 and play again. If the square stays still, check the class on the sprite and the first error in **Console**.

Keep the starter’s **Welcome** and **Screen UI hint** names. The script looks them up once when Play starts. Editor saves last until Stop. [Export the game](packaging.md) and reopen Nutella to check the high score across launches.
