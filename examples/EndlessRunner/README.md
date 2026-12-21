# Endless Runner

Run as far as you can. Follow the coins, jump the red barriers and roll under green signs. Dodge vehicles by changing lanes. The best distance and settings persist in Nutella. Editor Play uses temporary storage.

| Action | Keyboard |
| --- | --- |
| Change lane | A / D or Left / Right |
| Jump | Space, W or Up |
| Roll | S or Down |
| Pause, resume or go back | Esc |
| Restart | R |
| Choose a menu item | Arrows and Enter, or click |

![The Endless Runner menu looks down a street past the Athlete, palm trees and parked cars.](../../docs/images/v2/endless-runner.png)

*Endless Runner opens on the course. Choose Play to start running.*

## Open and play

In a prepared Apple Silicon Release checkout, build the scripts and launch Hazelnut.

```sh
python3 scripts/hazel.py script-build examples/EndlessRunner/EndlessRunner.hproj --config Release &&
  python3 scripts/hazel.py run Hazelnut --config Release --metal --project examples/EndlessRunner/EndlessRunner.hproj
```

For a standalone preview from source, run this after the script build succeeds.

```sh
python3 scripts/hazel.py run Nutella --config Release --metal --project examples/EndlessRunner/EndlessRunner.hproj
```

In Hazelnut open **City**, then press **Play**. Use **Project → Build Scripts** after editing C#. Check [Runner.cs](Assets/Scripts/Source/Runner.cs) for movement and [Screens.cs](Assets/Scripts/Source/Screens.cs) for the menu and retry actions. Open **Settings** and **Controls** again after returning to the main menu.

For a standalone build, [review the saved files and export](../../docs/packaging.md) with **City** as the startup scene. Set a best distance in Nutella and check it again after moving and reopening the game.

![The Athlete runs down the middle lane toward coins and a barrier between two parked cars.](../../docs/images/v2/city-run.png)

*The city course in motion. A scripted start drove this gameplay capture.*

## Change the game

- **Player** uses Jolt for lateral motion, jumping and ground contact. The street travels toward the camera. The small local coordinates stay stable while a double accumulates metres. The score is distance, with coins counted separately.
- **Avenue** holds seven 18 m blocks. Edit their scenery in [City](Assets/Scenes/City.hazel). Keep each row’s lanes in left, middle, right order and each lane’s children in car, barrier, sign order. [Block](Assets/Scripts/Source/Block.cs) reuses them, parks inactive parts below the road and checks lane, feet and roll time against the active silhouettes. The Jolt capsule stays upright.
- Edit [Course](Assets/Scripts/Source/Course.cs) to change the patterns. Keep a clear lane in every row. Three opening rows teach the moves. Set Player’s **Seed** to a nonzero integer for repeatable runs. Zero varies the route on each attempt.
- Select **Athlete** and open [Runner.hskgraph](Assets/Runner.hskgraph) on Mesh Renderer. During Play, start a run and change lanes. **Side** moves toward zero as you reach the target lane. **Pace** rises with distance until the speed cap. Watch the Jolt ground and jump signals, Rolling and Failed. Lane changes steer the sprint stride with the controller’s facing intent. Down uses the artist’s forward roll. All clips are in place. Ground contact drives foot placement, with weight released during rolls, flight and failure.

[Art, animation, type and sound credits](Assets/Credits.txt)
