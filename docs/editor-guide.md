# Hazelnut

Choose **File → Open Project** to open a `.hproj`, then double-click a scene in **Content Browser**. To follow the camera and lighting steps with your own scene, choose **File → New Project → 3D Lit Scene**. Start with the cube and the directional light.

[Frame a camera](#frame-a-scene-camera) · [Compare shadows](#compare-shadows-and-reflections) · [Render a still](#render-studio-on-metal-4) · [Play and save](#play-a-scene) · [Troubleshoot](#fix-a-failed-play)

Use **View** to reopen a hidden panel or choose **View → Reset Workspace Layout**. Some entries require an open asset. For example, select a skinned mesh and use **Content Browser → Create → Skeletal Graph** to make a graph. **View → Animation Graph** brings its open editor back. [Build a pose](animation.md#build-a-pose)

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

Moving the editor camera changes your view. Select a scene camera to change the player’s shot. On the right of the viewport toolbar, hover over the icons for **Camera and navigation**, **Rendering, shadows and reflections**, **View modes** and **Visibility**. In a narrow viewport, open **Viewport settings** and choose **Camera**, **Rendering**, **View** or **Visibility**. The transform tools collapse into a separate button.

### Compare shadows and reflections

In **Edit**, choose **Camera → Perspective**, **View → Lit** and **Rendering → Viewport → Raster**. Find **Shadows and reflections** on the Rendering page. The ray options require Metal 4 ray queries and apply only to the main perspective Edit view for the current project session. Opening a project resets them. Pilot, camera previews, Play, Render Studio and exported games use their own rendering.

1. Place a mesh above a floor and keep one directional light enabled. For the starter, [make a floor from a duplicate cube](releases/alpha-v2.md) and keep **Directional key** above the horizon. Click **Open Shadows** and enable **Cascaded shadows**. In **Shadow Maps (PCF)**, check that the shadow reaches the floor. Leave scene shadows enabled for both ray modes.
2. Rays need native 1× sampling with TAA and upscaling off. **Use compatible preview** applies this temporarily, keeping your saved quality settings. Try **Fit 1280 × 720** first.
3. Choose **Ray Traced (Hard)** for a sharp edge. **Ray Traced (Soft)** keeps contact sharp and widens the edge farther from the blocker. It uses more time and memory, and fine grain can appear in motion. Drag **Sun angular diameter** to change softness or click **Reset** for 0.5357°. This affects only the shadow preview.
4. Toggle **Mirror reflections** independently for one bounce. Try an opaque, smooth floor with roughness 0.1 and move an object just outside the view. A sharp reflection needs effective roughness at most 0.11. Use a simple scene without a planar reflector, point lights, spot lights, transmission or blended surfaces. Keep at most one rectangle light.

Check for **Active** before judging the result. The status reports preparation and fallback. The scene can keep conventional shadows or reflections while resources load or when the requested view exceeds its memory budget. **Ray diagnostics** shows the last coverage sample. If no pixels qualify, check the visible materials. **Restore viewport** clears both requests and the temporary sampling override.

### Place and aim lights

In a 3D scene, choose **Scene** to add a directional, point, spot or rectangle light. If the scene already has an enabled directional light, the menu selects it. Use **W** to move a light and **E** to aim it. Press **R** and drag a point light’s range grip or either cone grip on a spot. The inner and outer angles are measured from the beam axis. Enter exact values in **Properties**. Press Escape to cancel a drag.

For sunlight, open **Project → Scene Settings → Environment** and choose [Linked daylight](rendering.md#linked-daylight). **Edit sun path** on the linked light brings you back to the sky and time controls.

When a light contributes without a raster shadow, expand **Map requests** to see which lights use the available maps. Select one and turn off **Shadows** to free its map. Points have a separate budget from spots and rectangles. This information applies to the current raster view.

### Light a scene with a rectangle

In a scene-referred 3D scene, choose **Scene → Add Rectangle Light**. Move it with **W** and rotate it with **E**. The arrow points out of the luminous face along local −Z. The black back is opaque. Select **Scale (R)** and drag an edge dot to change the width or height. **World size** includes parent scale along local X and Y. If the panel collapses or shears, restore nonzero scale and use a uniformly scaled parent or unparent the light. Keep meshes on separate entities.

In **Properties → Rectangle Light**, set the color and choose what to hold constant under **Keep**. Switching at the same size keeps the output. **Radiance** keeps the surface brightness as you stretch the panel. Doubling width doubles emitted light. **Power** spreads the same total light over the panel. Doubling width halves its surface brightness. A nearby object can change brightness in either mode. These use relative scene units.

Use up to four enabled rectangles. In Raster, **Shadows** shares four maps with spot lights. A single view from the center gives a hard shadow. Thin obstacles can black out the whole source or miss it, and light can leak around corners, within 0.01 units of the emitter, beyond 64 units or outside 80° from the axis. Turning this off lets light through walls. For soft shadows and full panel occlusion, choose **Rendering → Viewport → Path traced · Reference**. Let it settle after each edit. Use matte and standard isotropic glossy surfaces to compare the two views.

### Frame a scene camera

Open **Camera** at the right of the viewport toolbar. Choose **Output gate** for the temporary viewing aspect. It also frames Play in this viewport. Choose the same width-to-height ratio in Studio or the player window. It does not resize a physical sensor.

1. Frame a shot, then choose **Create camera from view**. The new camera becomes primary only when the scene has none. **Align selected camera to view** copies the pose only. Different lenses, fixed aspect or clipping can change framing.
2. In **Properties → Camera**, keep vertical field of view or choose **Perspective · Lens**. When prompted, choose **Keep framing** to match the current view or **Use stored lens** to recall the previous focal length. Choose **Details → Sensor**, then a **Prime** or a focal length in millimetres. Edit either dimension for a custom sensor. A longer focal length narrows the field of view. The gate crops the sensor to fit.
3. In **Camera**, choose **Scene camera preview** and a camera. This replaces the viewport temporarily. Enable **Rule of thirds** for composition. **Pilot** a perspective camera with the ordinary fly controls. Reopen **Camera** to **Apply and exit pilot**, or press Escape to discard the move. Apply is one undo step. Alignment under a parent requires a representable local transform.
4. In preview, choose **Pick focus** and click a solid mesh. The focus setting measures distance along the camera axis in world units. Wait for the view to settle after resizing. A miss leaves focus alone. Clear tracking and turn off radial distortion first. Enable **Focus → Blur** in a scene-referred raster view to see blur. Click **Exit preview** or press Escape to return.
5. In **Lens effects**, choose a **Flare** style and raise **Strength**. Adjust **Flare details** to shape the reflections. Classic retains the original look. Choose **Soft reflections** for a broader spread. Aperture adds tapered rays and up to three colored reflections. For a starting point, try strength 0.38, four ghosts, spacing 0.37, halo 0.32, radius 0.28, starburst 0.12 and streak 0.32 at f/4. Set strength to zero to turn flare off without losing the shape. Only visible filtered highlights contribute. Bright surfaces can reflect too. Stills omit raster lens effects.

Select a camera in Edit to see its framing at the lower right of the viewport. Move the camera with the transform tools while keeping the scene in view. The inset uses Raster even when the main view uses path tracing. It refreshes independently and renders up to 320 pixels on the long edge. Use **Scene camera preview** to check fine edges, materials and lens effects at full size.

In Raster, choose **Properties → Camera → Focus → Pick focus**. Wait for **Pick a surface** and click a solid mesh inside the inset. Escape cancels a pending pick. If the viewport is too small for an inset, use the full preview. For a perspective camera with unit world scale, choose **Pilot** above the image to move through the lens.

![The Orbit camera is selected. A smaller view in the lower right frames just the knot.](images/v2/camera-preview.png)

*Select a scene camera to open its automatic inset. Here the scene view shows the whole set while the Orbit camera frames the sculpture.*

### Preview path tracing on Metal 4

In Edit mode, choose **Camera → Perspective**, then **Rendering → Viewport → Path traced · Reference**. Frame a mesh from the hierarchy. The status bar counts samples per pixel (spp) confirmed on screen. The Rendering panel also shows submitted and GPU-completed counts. A camera preview can show an earlier pose while the new view starts at zero. Set the long edge in pixels, choose a sample target (zero runs continuously) and set the maximum scattering depth. Depth zero shows directly visible emission and the backdrop. Pause lets an in-flight sample finish. Reset starts a new sequence. Camera or lighting changes restart the image. Exposure preview changes the display only.

Start with **Long edge** at 320 px, depth 4, exposure preview at 0 EV and 64 spp. Try 192 px to navigate or 256 spp to judge a still view. This preview uses a pinhole camera. Return to **Raster** for picking and authored raster effects. The viewport mode is temporary.

**If a material prevents tracing**, read the message under **Rendering**. Start with an opaque mesh. Rigid and skinned meshes can use opaque, masked or fractional coverage. For Blend, alpha controls the chance of hitting the surface.

- Keep optical boundaries, emitters and ordered surface layers rigid. Smooth and rough thin walls and validated solid glass can use transmission. For a hollow vessel, join the inner and outer walls continuously around the lip. Keep the camera away from the boundary.
- Closed thin-film glass requires unit transmission and a dielectric substrate. A coated ring can have one through-hole. Separate shells, nested glass and touching medium bounds are unsupported.
- Only explicitly grouped, placed layers support ordered overlap. Projected decals and ambiguous overlaps can prevent tracing.

#### Interactive MetalFX preview

For a moving view, choose **Rendering → Viewport → Path traced · MetalFX**. Start at **50%** render scale, **1** sample per frame and scattering depth **4**. Try 67% for fine edges or 2 samples for a steadier image. At 100% the denoiser works at native resolution. Keep output within 3,686,400 pixels and avoid native 1440p at four samples per frame. If frames stop appearing or memory runs short, reduce the viewport size or switch to **Reference**.

A new size or mode can take seconds to prepare. The counter tracks reconstructed frames. Pause holds a finished frame. Reset starts fresh. Camera and object motion, including skeletal motion, can reuse the previous image. Cuts, changes in scene membership, lighting, incompatible materials or quality settings can reset filtering.

Watch for softened textures, missing bright reflections, color bleeding at moving edges or dark patches after a cut. Glass and reflections rely on the motion of the first surface. A moving light can leave persistent noise. Use **Reference** to check lighting and **Render Studio** for a fixed sample count and linear output.

### Render Studio on Metal 4

1. Compose a perspective view in Edit, Play or Simulate. Choose **View → Render Studio**. In Edit you can also use **Rendering → Render Studio** on the viewport toolbar. Drag its tab to move it. The settings icon gives the image the whole panel.
2. Pick **Current viewport** for the preview or pilot pose, otherwise for the orbit camera and its manual preview gain. During Play use **Active camera** for the live gameplay view, **Live inspection** during inspection or **Editor camera** for the independent orbit view. Pick **Primary** or a named perspective camera for its manual exposure and lens. A **Marker** in the root `Views` group supplies only a pose. Check the borrowed primary lens ID. The copy fits the displayed output aspect, so changing aspect can change framing. **Still lens** defaults to **Pinhole**. Both modes omit raster lens effects and motion blur.

   For **Thin lens**, select the camera in Properties and choose **Perspective · Lens**. Use a rigid perspective camera, manual exposure and manual focus. Clear any tracked subject. Set **Focus → Distance** or preview that camera in Raster and use **Pick focus** on a surface. Pick a named camera, Primary or a marker borrowing the primary lens in Studio. For a marker or implicit primary, mark exactly one camera Primary. Viewport, active follow and orthographic selections are unavailable for this mode. Keep the pupil outside closed glass bounds.

   Choose **Thin lens** to sample a circular pupil at the linked f-number. A smaller number widens it. To hold exposure while going from f/2 to f/4 at fixed ISO, multiply shutter duration by four. Shutter only affects exposure here. Check **Linked camera** before rendering and **Captured shot** on the result. Quality presets leave the lens selection alone. More samples help at defocused edges and highlights.
3. Start with **1080p → Draft (16 spp)**. Preview, High and Ultra use 64, 256 and 1,024 samples per pixel. Custom accepts exact dimensions and sample counts. **Advanced** sets scattering depth and seed. Use **Save... → Save new** to name those four settings in your local profile. Choose a name under **Render preset** to apply it. An asterisk marks a changed draft. **Save...** also lets you update the selected preset, reload saved choices or confirm deletion. The camera, exposure, export location and project stay unchanged. Use a scene-referred scene with the [same material restrictions as Reference](#preview-path-tracing-on-metal-4).
4. Choose **Render still**. Studio freezes the current scene and pauses viewport rendering. Play and Simulate can continue moving. Pause the runtime first to capture a particular pose. Hatching marks areas awaiting display. Scroll over the image to zoom, drag to pan, choose **1:1** for actual pixels or **Fit** to recenter. At 1:1 or closer, hold Option over a pixel for its coordinates and linear RGB. The percentage tracks completed pixel samples. **Estimating...** changes to an approximate remaining render time after enough work completes. Dense tiles can change the estimate. Saving takes additional time. Cancel with the button or Escape in Studio. **Cancelling...** means outstanding work is draining. Retry when the render control returns.
5. In **Inspect & export**, drag **Display exposure** to see shadows and highlights. The reset arrow restores the captured value. For PNG or PNG + PFM, select **Captured** (default for each new render) or **Display** under **PNG exposure**. Verify the **Export PNG** or **Export Both** button shows the intended EV. To export another exposure, set **Display exposure**, select **Display**, and use a new folder name. No rerender is needed. See `captured_stops`, `png_exposure` and `applied_png_stops` in `render.txt`. PFM always stores the original linear floats. Choose a format and parent folder, name a new subfolder and click the export button. Keep `render.txt` and the matching project version for reproduction.

For CLI replay, select a saved perspective camera or marker in the saved start scene in Edit. Render, then scroll to **Captured shot → Copy CLI command**. Run beside that same project with Nutella on your shell path, or replace the executable name with its path. Use an unused output directory. This exports both files using captured exposure for PNG. A viewport, unsaved change or live pose needs to be saved as a static shot and rendered again. Keep the original project and asset versions with the still. The command cannot reconstruct later edits. In new `render.txt` files the quoted `project` field is the project filename. Older files can contain a private absolute path.

Switching tabs keeps work running. Edits and opening another project leave the captured job intact. Closing Studio cancels active work. Reopen it to inspect the last completed still. During a replacement, select **Last result** to zoom, pan or inspect the previous image. The percentage and Cancel button still refer to the new job. Cancel and wait for it to drain if you need to export the previous image. The next successful render replaces it. Export before quitting. Quitting cancels outstanding work. An in-flight submission or encoder may take time to finish. At the first unsaved changes prompt, **Cancel** keeps the editor and job open. Once a job is stopping, **Cancel** keeps the editor open but cannot restart the job. **Save and Continue** saves your drafts and stops the job. To discard drafts, choose **Stop Render Studio Job**, then **Discard** when the job stops. Hazelnut checks for new changes before closing.

![Render Studio shows a copper trefoil on a fluted green plinth and a round mirror beside the camera settings.](images/v2/render-studio.png)

*The Orbit camera frames the sculpture in Render Studio with a pinhole lens and the 64-sample Preview preset.*

### Render a still on Metal 4

The simplest way to repeat a shot is **Captured shot → Copy CLI command** in Render Studio. To set up your own command, create a **3D Lit Scene** project named `LightStudy` under Documents. Check that **Project destination** ends in `LightStudy/LightStudy.hproj`. Select the primary perspective camera, open **Properties → Camera → Exposure**, choose **Override exposure** if needed and set **Mode → Manual physical**. Save the scene and check that it is the startup scene. From the [prepared checkout](getting-started.md) with Release Nutella built, run this command once. Choose a new output directory for each run.

```sh
bin/Release-macos-arm64/Nutella/Nutella --render-still \
  --project "$HOME/Documents/LightStudy/LightStudy.hproj" \
  --camera primary --size 960x540 --spp 64 --depth 8 --seed 1 \
  --format both --output "$HOME/Documents/LightStudy-still"
```

Put `--render-still` first. Nutella freezes the scene-referred startup scene without running scripts. A numeric camera entity ID uses its own pose and lens. A pose marker borrows the primary lens. The copied camera fits the full output aspect. This mode ignores viewport resolution and uses the same Reference renderer as Studio. Light sampling is automatic. With 2–32 local lights, the first scattering event accounts for the receiver when selecting a local light. Keep `render.txt` with its light policy and random sequence version.

Use `--lens thin` for the physical still described above. Omit the option or use `--lens pinhole` for the original path. Keep the same camera values for replay. The thin-lens report includes the active gate, pupil radius, manual focus and exposure inputs.

Defaults are `primary`, `1920x1080`, 256 spp, depth 8, seed 1 and `both`. Try 64, 256 or 1024 spp. Custom fixed targets span 1–16777216, depth 0–16 and seeds 0–4294967295. If memory limits block the render, choose a smaller size and retry. Hazel keeps the requested quality until you change it. The progress count measures completed pixel samples. The time estimate excludes the first submission and needs at least a second of rendering. Jobs of one or two tiles show progress only. Short jobs may finish without an estimate.

Select `pfm` for scene-linear RGB32F, `png` for manual exposure, Neutral and sRGB, or `both`. The new directory contains the selected `linear.pfm` and/or `display.png` plus `render.txt` with camera matrices and estimator settings. Keep the matching project and asset versions. The metadata does not archive them. Press Control-C to cancel. Allow an active load, GPU submission or PNG encode to return. Publication is exclusive and happens only after every file closes successfully. Cancellation and errors exit nonzero.

### Comparing completed stills

Keep both sidecars with the images. Studio and Nutella still write `render.txt` in Hazel Reference 1 format. The optional companion `execution.txt` starts with `Hazel Reference Execution 1`, followed by one field per line. Older exports lack it. Use the images and the matching rendering settings for parity checks. Execution times vary even on the same machine.

- `render_txt_sha256` identifies the exact settings file. `camera_lighting_sha256` compares captured camera matrices, optical sampling, ordered analytic lights and environment inputs on the same platform. It excludes exposure, geometry, materials and texture pixels. Keep the actual scene and dependencies. The Mac executable UUID identifies the linked application. Keep its matching shader set too.
- `render_wall_s` measures the still job from creation after scene capture through final collection. It includes preparation through first submission and sampling through assembly. It excludes application launch, project loading, inspection and export. `primary_samples_per_s` divides completed width × height × samples per pixel by that wall time. A path can trace several rays per primary sample.
- `assembly_s` measures the tile sums converted to host RGB. `gpu_query_sum_s` sums Metal query intervals including synchronization. `cpu_submission_phases_sum_s` sums measured preparation, registration, graph compilation and command encoding on accepted batches. These intervals can overlap. Never add them to wall time. `max_packet_resident_bytes` is the largest resource sum for a single submitted packet, including shared resources. Process memory can differ.
- `export_images_s` measures the writer through closing the selected images. It excludes sidecars and the final directory rename. A retry gets a fresh image export duration and retains the original render measurements.

## Find an error in the Console

Open **View → Console**. Click the error count to isolate errors and critical messages. Click again to show all severities. Counts follow your search and source filters. With **Group** on, each consecutive run counts once. Select a row and use the arrows to inspect individual occurrences. Drag the divider above the details to resize them. Scroll up or select a message to pause following, then choose **Latest** to resume.

**More** includes source and severity filters, copy, loading timings under **Developer detail**, and previous operation results. **Copy visible** includes every matching occurrence. **Clear** resets messages and loss counts. Current issues remain in **Problems** and the last pinned failure remains in history until dismissed or replaced.

For a trusted project, inspect the failed build result and use **Show line** when a project script location is available. Repair the file and retry from build setup. If compilation succeeds but activation fails, check the class named in the result. A successful retry marks the matching failure resolved.

## Play a scene

**Play** runs a copy of the open scene with its active scripts. **Simulate** runs physics. Pause to step through the copy. **Stop** returns to Edit and discards runtime changes and temporary saves. To test [persistent progress](runtime-game-ui.md#save-progress), use the standalone player with a save namespace.

If a material or another asset has unsaved edits, **Save Assets and Play** writes them before starting. **Use Saved Assets** keeps the draft open and tests the version on disk. **Cancel** lets you keep editing.

The **File** menu names the active document in its Save command. Saving a material writes the asset. Saving the scene keeps its assignment. **File → Save As** applies to scenes. For several drafts, choose **File → Save All** and check the list before saving. Save project options separately in **Project Settings**. Undo and Redo work in Edit.

If a document changed on disk, use **Save Copy** with a fresh name. Check the destination and any adjacent `.hazel-recovery` folder before retrying. A failed **Save As** keeps the previous scene path. [Recover a draft or reopen a project](settings-and-resources.md#recover-your-work)

If a save reports that the encoded document is too large, keep the draft open. The byte count includes quoting, escaped text and file headers. Scenes and prefabs allow up to 67,108,864 bytes. Some asset formats have smaller limits. Shorten text or paths, undo the edit or split the content, then retry. Save As and Save Copy enforce the same limits. A size refusal leaves the destination and recovery copies untouched.

Save All reports each document separately. Check which files succeeded before you retry. Reduce the failed draft and retry the pending operation. If a move would make a reference too long for its file, choose a shorter destination. If the editor says a file was written but could not be reopened, check the destination before saving again.

### Fix a failed Play

Click **View problem** in the status bar or open **View → Problems**. **Play could not start** means a check failed before gameplay. **Play stopped** means the run ended after startup began. The original scene stays in Edit. Open **Console details** for the full error. Earlier attempts remain in Console after a successful retry.

- Use **Show Collider 3D** or **Show Script** to select the affected entity. Correct the field in Properties and try Play again.
- A script created only during Play may have no selectable entity. Check the named class and its prefab. For trusted sources, open **Project → Build Scripts**. Saving C# source alone leaves the active assembly unchanged. Wait for both build and activation to succeed. If an older assembly stays loaded, save your work and restart Hazelnut. For an expired custom path, use **Edit → Editor Preferences → Tools → Machine overrides → Use Automatic**, save and retry with matching tools. A project supplied only as binaries needs a compatible replacement module and its dependencies.
- For a missing file in a level included by script, open **Build Settings** from Problems. Restore the dependency or correct and save that level. Include each scene loaded by script explicitly, then refresh the review and save the selection. [Review the files for export](packaging.md#export-from-hazelnut)

### Give one mesh its own material

Select the entity and expand **Mesh Renderer** in Properties. Each slot shows the material path and whether it comes from the mesh or an override. **Edit shared** changes the shared asset when you save. An override can also point to a shared asset.

Choose **Make local copy** to start from the saved material. Give the copy a new project-relative `.hmat` path and choose **Copy and assign**. Edit the new material, then save both material and scene. Undoing the assignment keeps the new file. **Restore inheritance** returns to the mesh material.

Open `Import.himport` in the Content Browser to check the original source and Hazel’s owned copy. Choose the source you changed. If reimport refuses a changed material or texture, the accepted import stays available. Use **Show import** in Problems to review the conflict. Locate a moved original or restore compatible files and retry. For incompatible changes, import into a separate folder and compare before replacing any assignments.

![The Copper material inspector shows a lit sphere, a metallic value of 0.61, and roughness of 0.16.](images/v2/material-editor.png)

*Adjust the shared Copper material while the sculpture stays in view.*

## Choose where a change applies

- **Project → Scene Settings** affects the open scene. Save the scene to keep a change.
- **Project → Project Settings** sets the startup scene, renderer, inputs and defaults for new scenes. Save reopens the project.
- **Edit → Editor Preferences** sets personal tools, scale and session behavior. [Settings and recovery](settings-and-resources.md)

## Set the game identity

Open **Project → Project Settings → Application**. Enter a display name or leave it blank to follow the project name. Choose a square PNG or JPEG in Assets, 16–2048 pixels wide. For a custom splash use an image up to 4096 pixels per side and 32 MiB. Choose **Disabled** to skip it.

For a game that saves progress, open **General** and set a unique **Save namespace**. Keep the spelling and capitalization across updates. A blank namespace disables game saves. [Protect player progress](settings-and-resources.md#protect-player-progress)

[Build scripts](scripting.md) · [Export the game](packaging.md) · [Manual](README.md)
