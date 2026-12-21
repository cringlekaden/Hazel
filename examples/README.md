# Example projects

In [Hazelnut](../docs/getting-started.md), choose **File → Open Project** and select a writable copy of a project below. For either game choose **Project → Build Scripts**, click **Build Scripts** and wait for activation before **Play**. Click the viewport for keyboard input. **Stop** returns to Edit.

| Project | Try this |
| --- | --- |
| [Platformer](Platformer/Platformer.hproj) | [Move a coin, edit the player prefab and export both levels](Platformer/README.md) |
| [Endless Runner](EndlessRunner/EndlessRunner.hproj) | [Set a repeatable course and watch the animation graph](EndlessRunner/README.md) |
| [Starter 2D](Starters/Starter2D/Starter2D.hproj) | [Make a keyboard game with a high score](../docs/first-game.md) |
| [Starter 3D](Starters/Starter3D/Starter3D.hproj) | [Change a surface finish](../docs/rendering.md) and [compare shadows](../docs/editor-guide.md#compare-shadows-and-reflections) |
| [Studio Gallery](RenderingShowcase/RenderingShowcase-Studio.hproj) | [Compare five copper finishes under two lighting setups](#light-the-copper-spheres) |

| ![The Platformer title screen shows an astronaut leaping over a purple creature, with a trail of gold coins.](../docs/images/v2/platformer.png) | ![The Endless Runner menu looks down a street past the Athlete, palm trees and parked cars.](../docs/images/v2/endless-runner.png) |
| --- | --- |
| [Platformer](Platformer/README.md) · Two levels and a persistent unlock. | [Endless Runner](EndlessRunner/README.md) · Three lanes and a changing stride. |

**File → New Project** creates a **2D Sprite Scene** or **3D Lit Scene** using Hazel’s templates. In a locally built editor package, copy the bundled Starter2D to a writable location before editing. Use New Project for a fresh 3D scene.

Editor Play keeps progress in memory. For a game derived from either example, choose a unique save namespace before [exporting](../docs/packaging.md).

## Light the copper spheres

Copy the entire `RenderingShowcase` folder to a writable location. Open **RenderingShowcase-Studio.hproj** and stay in Edit. Gallery uses the Studio HDR environment. The five front spheres share a copper color. Watch how the reflection spreads as roughness increases from left to right.

1. Start in Raster with **Shadow Maps (PCF)** selected and **Mirror reflections** off. Select **Frozen PerspectivePBR camera** to check the composition. Keep the camera and exposure fixed.
2. Open [Render Studio](../docs/editor-guide.md#render-studio-on-metal-4). Choose **Primary**, **Pinhole** and custom settings of 640 × 360, 16 samples per pixel, depth 4 and seed 1. Render and export both PNG and linear PFM to a new folder.
3. [Add a rectangle light](../docs/editor-guide.md#light-a-scene-with-a-rectangle) at the scene root. Set position to `0, 3, 1` and rotation in degrees to `−90, 0, 0`. Use a white panel two metres wide and one metre high. Set **Keep** to **Radiance** and enter **20**. Its arrow should point down at the middle sphere.
4. Render again to a second folder. Look for the brighter highlight on the middle sphere. The thin black strip above the spheres is the back of the panel. If grain obscures the difference, use 64 samples for both shots. For a focus study, follow the **Thin lens** steps in Render Studio and focus on the front row.

If the still cannot start, reduce the output dimensions or return to Raster and toggle the panel there. Keep the original project copy for another pass.
