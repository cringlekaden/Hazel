# Vesper Post

A night courier carries moonflower pollen through two gardens. Collect three gold flowers in any order, then touch the hanging lantern. Red thistles sweep across the route. Copper Fen unlocks after the first delivery and remains available after quitting.

![Glasshouse Reach in the Metal player](../../docs/images/vesper-glasshouse.jpg)

Use WASD or the arrow keys to fly. Escape opens the flight menu. Use the arrow keys and Enter to choose an action. **Change volume** cycles through five levels. **Restart this crossing** restores its flowers and courier. The final dispatch offers a fresh flight.

Open `VesperPost.hproj` in Hazelnut. **PostOffice** is the title, **Glasshouse** and **CopperFen** are the crossings, and **FirstLight** is the delivery receipt. Move the Moonflower and Thistle entities in the scene to edit a route. **Silkmoth.hsprites** defines the wingbeat. **Dispatch.cs** controls the dynamic Box2D courier, collection, hazards, journal and volume. **Framing** fits the route to the active camera.

From the checkout root, run

```sh
python3 scripts/hazel.py script-build examples/VesperPost/VesperPost.hproj --config Release
python3 scripts/hazel.py run Nutella --config Release --project examples/VesperPost/VesperPost.hproj
python3 scripts/hazel.py editor-export examples/VesperPost/VesperPost.hproj --name VesperPost --output dist/games
```

The landscape illustrations, wingbeat atlas, interface, flowers, lantern, thistles, synthesized chimes and game scripts were created for Hazel and use the repository license. The button lettering uses Hazel's bundled Open Sans SemiBold. Runtime text uses the engine font. [Repository license](../../LICENSE) · [Font license](../../Hazel/Resources/fonts/opensans/LICENSE.txt)
