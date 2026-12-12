# Author sprites and animation

Sprite sheets (`.hsprites`) give image regions and clips stable identities. Scenes, detached prefabs and typed script fields reference those identities rather than atlas coordinates.

## Import and slice

1. Import/copy a licensed image into the project's Assets through Content Browser. Keep its license/provenance with the project.
2. Right-click the image in Content Browser and choose **Create Sprite Sheet…**, or double-click an existing `.hsprites`. Open **Texture and grid** to choose sampling. Nearest filtering without mipmaps suits unpadded pixel art.
3. Use **Draw region** on the source canvas for irregular sprites. Select a region to move it or drag its lower-right handle to resize it. Enter X, Y, Width and Height directly in pixels from the top left and press Enter. **Texture and grid** can preview and append a regular grid.
4. Open **Region details** to name the region, set its pivot or assign it to the target. **Drag region to scene** supplies a region to a Sprite Renderer source. Sheet Save publishes changes made in the document.

Entity scale controls world dimensions; choosing a tall source region does not automatically resize the entity or collider. Match its aspect ratio and adjust collider offsets explicitly. Regions do not support seamless texture tiling. Linear filtering/mipmaps need suitable authored gutters to avoid neighboring texels.

## Animate

Choose or create a clip below the canvas. Select a region and use **Add selected region**. Frame cards show the source crop and its duration. Drag a card to another position or choose **Move left** or **Move right**. Enter a positive duration in seconds. If a card references a missing region, select it to choose a replacement or remove the frame.

Use **Play preview**, **Previous**, **Next**, the seconds slider and **Loop** to check the sequence. Space toggles playback while the play control has keyboard focus. Left and Right step while a transport button has focus. The cyan marker tracks the preview playhead. Scene Play has its own playback state.

Select the receiving entity in Scene Hierarchy and check **Target** above the canvas. Save the sheet, then use **Assign clip**. The inspector's **Sprite Animation** component exposes autoplay and speed. Save the scene separately to persist the assignment.

Open a copy of the [sprite editing fixture](../tests/fixtures/SpriteEditing/SpriteEditing.hproj). Its `Textures/Lanterns.hsprites` contains the Explorer region and Lantern pulse clip.

## Switch clips with a sprite graph

1. In Content Browser choose **New Asset > Sprite Graph…**. Filter the clip palette and select two clips to add states. Use the sprite sheet filmstrip to edit the selected clips.
2. Drag Entry’s filled output port onto the input port of the first state. Drag that state’s output to the second state, or use **Connect to** in the inspector. The first state plays at Entry. The link initially tests whether **Switch** is true. Select the link to edit its condition.
3. Choose **Play preview**, then toggle **Switch**. The preview starts with the Boolean false and enters the destination on the next advancing update after the condition matches. The destination starts at frame one in the preview display. **Reset preview** returns to Entry and clears the Boolean.
4. Select the scene entity, choose **Save graph**, then **Assign graph**. Save the scene to persist the binding. During Play, select the running entity to see its active state in the open graph.
5. From that entity’s script, call `GetComponent<SpriteAnimationComponent>().SetGraphBool("Switch", true)` in response to game input. Each instance owns its Boolean and playhead. A fresh Play or scene instance starts at Entry with the value false.

Middle-drag to pan, use the wheel to zoom, and use **Frame selection** to center the selected node or edge. **Fit graph** brings the whole graph into view in a compact dock. Tab reaches the palette, node selector, connection menu and transport. Undo and redo work while the graph has focus. Use the graph inspector to replace a missing clip, and save the graph again. Opening an unsupported graph version lets you save a recovery copy of the original bytes.

A graph binding uses the Sprite Animation component’s autoplay and speed. An unavailable graph or graph clip falls back to the component’s direct clip, followed by the entity’s static sprite if the direct clip is unavailable. Export checks the saved graph binding, clips, sprite sheets and textures.

## Edit safely

Rename/reposition existing regions without regenerating their IDs. Deleting a referenced region/clip requires repairing its users. Sheet Save validates the image, regions and clips and rejects a file changed on disk since opening. Preserve draft details before reopening an externally edited sheet.

Undo or redo completed edits with the sheet focused. A completed pointer gesture adds a single sheet history entry. Escape cancels the active gesture. Clip assignment appears in scene history. Export validates the saved image, sheet and dependency references.

After an invalid external replacement, standalone sprite and direct clip references use the sprite fallback and cache the diagnostic. Starting Play validates direct assets. Export validates both direct assets and graph closure. Repair the file and explicitly refresh/reload; a disk edit alone does not clear the failure. Authored sprite/clip IDs are retained. [Resource ownership](settings-and-resources.md#fonts-styles-and-caches) explains epochs and existing resource pins.

The sheet format and sampling record retains exact coordinate/identity details and historical qualification. Current UI images, including fits and nine-slice, are covered in [Runtime UI](runtime-game-ui.md). [Native sheet commands](development.md#native-tools) are optional authoring aids; normal editing uses Hazelnut.

Sprite Sheet Sampling exposes **Interpretation**: Color (sRGB) or Data (linear).
Color RGB decodes before filtering; alpha and data remain linear. R8 requires Data.
The same file with different interpretation/sampling receives separate cached GPU
resources. Ordinary images use top-left rows; region/UV authoring follows the same
orientation in the canvas and runtime. See [runtime color](color.md).
