# Assets and prefabs

Keep artwork, scripts and scenes inside your project’s **Assets** folder. In **Content Browser**, use **Filter → Needs Import** to find new models and environments.

## Images and models

- Drop PNG, JPEG, BMP or TGA files into Assets. Select an image on a Sprite Renderer or [slice it into frames](animation.md).
- Copy a glTF 2.0 file and its buffers and images together, preserving relative paths and case. A self-contained GLB is easier to move. Use metres for 3D models. Apply scale before rigging.
- Double-click the model, check the destination and import it. Open the generated prefab and choose **Instantiate and Select**. For a dark model, check the scene’s [lighting](rendering.md).

Hazel cooks geometry and textures into runtime files. Keep the entire import folder in source control. Move it as a unit. **Source details / Reimport** shows the source and lets you locate a missing file. If a new import fails, the last successful version stays usable.

Use metallic-roughness materials and supply UVs for mapped surfaces. Check the import report for skipped optional extensions. Avoid Draco, embedded lights and cameras. Add lights and cameras in Hazelnut.

## Prefabs

Right-click an entity in Scene Hierarchy and choose **Create Prefab**. Include the children and references it needs. A detached prefab cannot refer to a separate scene entity.

Open the resulting `.hprefab`, edit it in **Prefab Inspector**, save and choose **Instantiate and Select**. Each instance is an independent copy. Changing the prefab affects future instances. Shared materials still update wherever they are used.

In [Platformer](../examples/Platformer/README.md), open [Player.hprefab](../examples/Platformer/Assets/Prefabs/Player.hprefab). The root owns the physics body. Its child draws the suit. This lets [Runner.cs](../examples/Platformer/Assets/Scripts/Source/Runner.cs) flip the artwork without flipping the collider.

## Move or rename

Drag a file onto a folder or breadcrumb, or use **Shift+F10 → Rename**. Save affected drafts when asked. Hazelnut updates serialized references. Update path strings in C# yourself, including calls to `Scene.LoadScene`. Rebuild scripts after editing those paths.
