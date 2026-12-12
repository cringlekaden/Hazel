# Cairn Relay

Carry a signal prism across a tidal causeway. Walk through the three pairs of copper standards in order. The first two stations save your position. At Wind Terrace, walk onto the waiting ferry until it departs, ride to the far side and step onto the receiver terrace. Falling into the channel returns you to the last station.

| Control | Action |
| --- | --- |
| WASD | Move relative to the camera |
| Q / E | Orbit the camera |
| Left Shift while moving | Jog, then sprint after holding |
| Space | Jump |
| F beside the survey crate | Shove the crate in front of the camera |
| R | Return to the last station |
| Escape | Open the field journal with resume, restart and volume controls |

Open **Causeway.hazel** to edit the standards, sensors, stairs, ferry track and camera. **Surveyor.cs** supplies movement intent, uses the collision layer query to push cargo and handles the relay callbacks. The **Field suit** child selects the **Surveyor.hskgraph** V6 state machine. Its grounded walk, jog and sprint states feed takeoff, airborne and landing transitions. The output graph applies foot placement and a right-arm reach. The signal prism is attached to the right hand. **Characters/Surveyor** contains the native import, source and cooked generation.

From the checkout root, run

```sh
python3 scripts/hazel.py script-build examples/CairnRelay/CairnRelay.hproj --config Release
python3 scripts/hazel.py run Nutella --config Release --project examples/CairnRelay/CairnRelay.hproj
python3 scripts/hazel.py editor-export examples/CairnRelay/CairnRelay.hproj --name CairnRelay --output dist/games
```

The character, its rig and eight takes (seven embedded and one separately imported) come from Quaternius's Universal Animation Library Standard. The credits include the pinned source, selected takes and modifications. [Asset credits](Assets/Licenses/Credits.md)

To rebuild the separate stride clip, select the Surveyor mesh in Hazelnut, choose the compatible animation import, and open **Sources/MeasuredStep.glb**. The accepted output is **Assets/Characters/MeasuredStep.hclips**.
