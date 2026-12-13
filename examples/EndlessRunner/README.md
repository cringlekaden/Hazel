# Endless Runner

![Endless Runner title screen in Nutella](../../docs/images/EndlessRunner.png)

Run as far as you can. Follow the coins, jump the red barriers and roll under green signs. Dodge vehicles by changing lanes. The best distance and settings persist in Nutella. Editor Play uses temporary storage.

| Action | Keyboard |
| --- | --- |
| Change lane | A / D or Left / Right |
| Jump | Space, W or Up |
| Roll | S or Down |
| Pause, resume or go back | Esc |
| Restart | R |
| Choose a menu item | Arrows and Enter, or click |

| [Run](Assets/Scripts/Source/Runner.cs) | [Retry](Assets/Scripts/Source/Screens.cs) |
| --- | --- |
| ![Clearing a barrier](../../docs/images/EndlessRunner-Play.png) | ![Game over](../../docs/images/EndlessRunner-Over.png) |

## Open and play

In a prepared Apple Silicon Release checkout, run the script build and choose a host. On Windows and Linux omit `--metal`.

```sh
python3 scripts/hazel.py script-build examples/EndlessRunner/EndlessRunner.hproj --config Release
python3 scripts/hazel.py run Hazelnut --config Release --metal --project examples/EndlessRunner/EndlessRunner.hproj
python3 scripts/hazel.py run Nutella --config Release --metal --project examples/EndlessRunner/EndlessRunner.hproj
```

In Hazelnut open **City**, then press Play. Use **Project → Build Scripts** after editing C#. For a standalone Mac build run

```sh
python3 scripts/hazel.py editor-export examples/EndlessRunner/EndlessRunner.hproj --name EndlessRunner --output dist/games
ditto -x -k dist/games/EndlessRunner-macos-arm64-Release.zip dist/games
dist/games/EndlessRunner-macos-arm64-Release/Nutella.app/Contents/MacOS/Nutella --metal
```

## Change the game

- **Player** uses Jolt for lateral motion, jumping and ground contact. The street travels toward the camera. The small local coordinates stay stable while a double accumulates metres. The score is distance, with coins counted separately.
- **Avenue** holds seven 18 m blocks. Edit their scenery in [City](Assets/Scenes/City.hazel). Keep each row’s lanes in left, middle, right order and each lane’s children in car, barrier, sign order. [Block](Assets/Scripts/Source/Block.cs) reuses them, parks inactive parts below the road and checks lane, feet and roll time against the active silhouettes. The Jolt capsule stays upright.
- Edit [Course](Assets/Scripts/Source/Course.cs) to change the patterns. Keep a clear lane in every row. Three opening rows teach the moves. Set Player’s **Seed** to a nonzero integer for repeatable runs. Zero varies the route on each attempt.
- Inspect **Athlete → [Runner.hskgraph](Assets/Runner.hskgraph)** during Play. Watch Side and Pace, Jolt ground and jump signals, Rolling and Failed. Lane changes steer the sprint stride with the controller’s facing intent. Down uses the artist’s forward roll. All clips are in place. Ground contact drives foot placement, with weight released during rolls, flight and failure.

[Art, animation, type and sound credits](Assets/Credits.txt)
