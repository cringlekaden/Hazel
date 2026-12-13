# Platformer

Jump over gaps, collect coins and land on slimes. Reach the exit to unlock the next level. The blue flag marks your checkpoint.

![Platformer in Nutella](../../docs/images/Platformer.png)

| Action | Keys |
| --- | --- |
| Move | A / D or Left / Right |
| Jump | Space, W or Up. Release early for a shorter jump. |
| Pause or go back | Esc |
| Restart the level | R |
| Choose a menu item | Arrows and Enter, or click |

Retry keeps your coins and returns you to the last flag. Restart resets the whole level. Nutella remembers unlocked levels, volume and music. Hazelnut keeps changes in memory until Stop.

## Play and edit

From a prepared Release checkout on Apple Silicon, run the build command and choose a host.

```sh
python3 scripts/hazel.py script-build examples/Platformer/Platformer.hproj --config Release
python3 scripts/hazel.py run Hazelnut --config Release --metal --project examples/Platformer/Platformer.hproj
python3 scripts/hazel.py run Nutella --config Release --metal --project examples/Platformer/Platformer.hproj
```

On Windows or Linux omit `--metal`. In Hazelnut, start Play in **Menu**. Use **Project → Build Scripts** after changing C#.

| [Level 1](Assets/Scenes/Level1.hazel) | [Level 2](Assets/Scenes/Level2.hazel) |
| --- | --- |
| ![Jump over a slime](../../docs/images/Platformer-Level1.png) | ![Land above the spikes](../../docs/images/Platformer-Level2.png) |

- [Menu.cs](Assets/Scripts/Source/Menu.cs) handles screens, audio and saves.
- [Level.cs](Assets/Scripts/Source/Level.cs) runs the course. Move children of Coins or Spikes to change the route. Each Patrol contains a slime whose local X sets its range.
- [Runner.cs](Assets/Scripts/Source/Runner.cs) controls the [player prefab](Assets/Prefabs/Player.hprefab). Box2D moves the root. Its child plays the [sprite clips](Assets/Art/Tiles.hsprites). Each bank or ledge has a matching static Ground box. Move both together and keep Ground numbers consecutive.

[Art, music, sound and font credits](Assets/Credits.txt)
