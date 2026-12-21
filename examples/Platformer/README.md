# Platformer

Jump over gaps, collect coins and land on slimes. Reach the exit to unlock the next level. The blue flag marks your checkpoint.

| Action | Keys |
| --- | --- |
| Move | A / D or Left / Right |
| Jump | Space, W or Up. Release early for a shorter jump. |
| Pause or go back | Esc |
| Restart the level | R |
| Choose a menu item | Arrows and Enter, or click |

Retry keeps your coins and returns you to the last flag. Restart resets the whole level. Nutella remembers unlocked levels, volume and music. Hazelnut keeps changes in memory until Stop.

![The Platformer title screen shows an astronaut leaping over a purple creature, with a trail of gold coins.](../../docs/images/v2/platformer.png)

*Platformer opens at the main menu. Level Select tracks the levels you have unlocked.*

## Play and edit

From a prepared Release checkout on Apple Silicon, build the scripts and launch Hazelnut.

```sh
python3 scripts/hazel.py script-build examples/Platformer/Platformer.hproj --config Release &&
  python3 scripts/hazel.py run Hazelnut --config Release --metal --project examples/Platformer/Platformer.hproj
```

For a standalone preview from source, run this after the script build succeeds.

```sh
python3 scripts/hazel.py run Nutella --config Release --metal --project examples/Platformer/Platformer.hproj
```

In Hazelnut, start Play in **Menu**. After editing C#, use **Project → Build Scripts** and wait for activation. To check menu navigation, open **Settings**, return to the menu and open **Controls**.

## Export both levels

The menu loads [Level 1](Assets/Scenes/Level1.hazel) and [Level 2](Assets/Scenes/Level2.hazel) by name. In **Project → Build Settings**, review files and include both level scenes under **Decide**. Refresh, save the selection and [export the game](../../docs/packaging.md). Finish the first level in Nutella, quit, move the game and verify that the second level stays unlocked.

## Change the course

- [Menu.cs](Assets/Scripts/Source/Menu.cs) handles screens, audio and saves.
- [Level.cs](Assets/Scripts/Source/Level.cs) runs the course. Move children of Coins or Spikes to change the route. Each Patrol contains a slime whose local X sets its range.
- [Runner.cs](Assets/Scripts/Source/Runner.cs) controls the [player prefab](Assets/Prefabs/Player.hprefab). Box2D moves the root. Its child plays the [sprite clips](Assets/Art/Tiles.hsprites). Each bank or ledge has a matching static Ground box. Move both together and keep Ground numbers consecutive.

[Art, music, sound and font credits](Assets/Credits.txt)
