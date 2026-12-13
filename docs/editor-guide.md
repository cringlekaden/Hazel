# Hazelnut

Open a project with **File → Open Project**. Double-click a scene in **Content Browser**. If a panel is missing, reopen it from **View** or choose **Reset Workspace Layout**.

[![Hazelnut with the 3D viewport, hierarchy and Properties](images/workspace-3d.png)](images/workspace-3d.png)

## Arrange entities and prefabs

Select an entity on the left and edit its components in **Properties** on the right. Search by name or component. Drag an entity onto a parent to group them, or onto **Scene Root** to detach it. **Transform** shows local coordinates. [Save a group as a prefab](assets.md#prefabs).

| In the viewport | Control |
| --- | --- |
| Select, move, rotate, scale | Q, W, E, R |
| Frame selection or reset view | F or Home |
| Pan and zoom in 2D | Middle drag and scroll |
| Orbit in 3D | Alt or Option + left drag |
| Fly in 3D | Hold right mouse and use WASD, Q and E. Shift speeds up, Ctrl slows down. |
| Hide or show editor overlays | G |

The viewport camera is yours. Select the scene’s **Camera** entity to change what the player sees. Choose **Rendering** to adjust the current scene’s quality and **Visibility** to hide icons and the grid.

[![Camera marker selected in the viewport](images/camera.png)](images/camera.png)

## Play a scene

**Play** runs a copy of the open scene with scripts. **Simulate** runs physics alone. Pause to step through the copy. **Stop** discards changes to the copy and its temporary saves.

Use **File → Save** for the active document or **Save All** before export. Undo and Redo work in Edit mode. If the editor reports a file changed on disk, save a draft copy before comparing the files.

## Choose where a change applies

- **Scene Settings** affects the open scene. Save the scene to keep a change.
- **Project → Project Settings** sets the startup scene, renderer, inputs and defaults for new scenes. Save reopens the project.
- **Edit → Editor Preferences** sets personal tools, scale and session behavior. [Settings and recovery](settings-and-resources.md)

## Set the game identity

Open **Project → Project Settings → Application**. Enter a display name or leave it blank to follow the project name. Choose a square PNG or JPEG in Assets, 16–2048 pixels wide. For a custom splash use an image up to 4096 pixels per side and 32 MiB. Choose **Disabled** to skip it.

[![Application settings for the exported game](images/application.png)](images/application.png)

[Build scripts](scripting.md) · [Export the game](packaging.md) · [Manual](README.md)
