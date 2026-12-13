# Animation

## Sprite clips

Open [Tiles.hsprites](../examples/Platformer/Assets/Art/Tiles.hsprites) in Platformer. Select a clip, scrub the frames and change a duration. **Play preview** runs inside the sheet. Save, then press the scene’s **Play** button to see your edit.

For your own sheet, right-click an image and choose **Create Sprite Sheet**. Use **Texture and grid** for regular cells or **Draw region** for individual frames. Set pivots in **Region details**. Create a clip and use **Add selected region** for each frame. Give each frame a positive duration in seconds. Keep the region IDs when replacing art.

To play a clip from code, add this class to the project, assign it to an entity with Sprite Renderer and Sprite Animation, then select a clip for **Run** in Properties.

```csharp
using Hazel;

public class Loop : Entity
{
    public SpriteAnimation Run;
    void OnCreate() => GetComponent<SpriteAnimationComponent>().Play(Run);
}
```

## Skeletal animation

In [Endless Runner](../examples/EndlessRunner/README.md), select **Athlete** and open **Graph** on Mesh Renderer. Start Play and change lanes. Watch **Side** and **Pace** in Inputs. [Runner.cs](../examples/EndlessRunner/Assets/Scripts/Source/Runner.cs) writes them on the athlete’s renderer. The controller supplies ground and jump signals.

```mermaid
flowchart LR
  A[Keys] --> B[Player script]
  B -->|Move intent| C[Jolt controller]
  C -->|Ground and jump| D[Pose graph]
  B -->|Side and Pace| D
  D --> E[Skinned mesh]
```

1. Stop Play. Select a skinned mesh and choose **Create → Skeletal Graph** in Content Browser.
2. Drag a compatible take from **Clips** onto the canvas. Connect the player’s diamond to **Output Pose → Pose**. Save, choose **Bind to actor** and save the scene.
3. Add a float with **Inputs → + Input**. Drag it onto the canvas and connect it to a matching port. A **Blend Space 2D** uses two axes. Place clips with **Edit samples**.
4. To switch between poses, add a **State Machine** and open its states. Drag a transition pin between states. Select the curve to set conditions, exit phase and fade.

Use **Pin** to keep inspecting one actor. **Test this actor** changes just that instance. Gameplay can overwrite a test input on its next update. If a take is missing, check the imported skeleton and clip collection before rebinding.
