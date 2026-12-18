# Camera Walk

Make a fresh project with `python3 examples/CameraWalk/create.py /path/to/new-folder`. Choose a destination that does not exist. Open CameraWalk.hproj in Hazelnut, build the trusted scripts, and open **Courtyard**. The project uses Hazel’s Starter 3D cube and the original Reference lamp material. The generator does not modify either example.

Use the viewport camera menu to preview **Follow**, **Eyes** or **Dolly**. Pick the near striped red column or the far striped teal one. **Dolly** is a fixed comparison view until the game moves it. The sun is a visible emissive disc. The gallery has seven emissive lamps. Neither is an environment light.

Press Play and focus the image.

| Control | Result |
|---|---|
| WASD | Move on the court along world axes. Hold D until the dark wall moves between you and the runner. Reverse with A. |
| Hold right mouse | Look around. Release or press Escape to free the pointer. |
| 1 / 2 | Cut to Eyes / Follow. |
| B | Blend between them over 0.72 seconds. From the gallery this returns by cut. |
| R | Reset position, look and follow distance with a cut. |
| 3 / 4 | Set a repeatable daylight / night view. |
| P | Start or pause the repeating pan in either comparison view. |
| F | Cycle Improved → OFF → Current → Improved. The top line reports the active choice. |
| C | Toggle subtle / cinema strength without changing exposure or bloom. |

The script edits only the runtime copy. Reloading the script starts the rig in Follow again. Its three camera components have the same projection. `Activate()` signals a cut even on the current camera. `Activate(seconds)` starts at the presented pose and travels toward the moving destination. The destination supplies effects. Projection changes and nonrigid transforms cut. An invalid request leaves the active camera alone. Removing the selected camera returns to the authored primary if one exists.

The follow arm sweeps a sphere against the separate wall collider, immediately shortens, then recovers exponentially. Tune Distance, Height, Recovery and Sensitivity on Director. Only the wall has collision. Decorative architecture and the player’s feet have no movement constraints beyond the scripted bounds. The sweep guards the follow arm, not the entire path between arbitrary cameras. Use cuts across rooms. If the runner disappears the view returns to Dolly.
