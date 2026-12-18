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

### Light a scene with a rectangle

In a scene-referred 3D scene, choose **Scene → Add Rectangle Light**. Move it with **W** and rotate it with **E**. The arrow points out of the luminous face along local −Z. The black back is opaque. Select **Scale (R)** and drag an edge dot to change the width or height. **World size** includes parent scale along local X and Y. If the panel collapses or shears, restore nonzero scale and use a uniformly scaled parent or unparent the light. Keep meshes on separate entities.

In **Properties → Rectangle Light**, set a linear color and choose **Hold constant**. Switching at the same size keeps the output. **Radiance** keeps the surface brightness as you stretch the panel. Doubling width doubles emitted light. **Power** spreads the same total light over the panel. Doubling width halves its surface brightness. A nearby object can change brightness in either mode. These use relative scene units.

Use up to four enabled rectangles. In Raster, **Cast shadows** shares four maps with spot lights. A single view from the center gives a hard shadow. Thin obstacles can black out the whole source or miss it, and light can leak around corners, within 0.01 units of the emitter, beyond 64 units or outside 80° from the axis. Turning this off lets light through walls. For soft shadows and full panel occlusion, choose **Rendering → Viewport → Path traced · Reference**. Let it settle after each edit. Use matte and standard isotropic glossy surfaces to compare the two views.

### Frame a scene camera

Open **Camera** at the right of the viewport toolbar. Choose **Output gate** for the temporary viewing aspect. It also frames Play in this viewport. Choose the same width-to-height ratio in Studio or the player window. It does not resize a physical sensor.

1. Frame a shot, then choose **Create camera from view**. The new camera becomes primary only when the scene has none. **Align selected camera to view** copies the pose only. Different lenses, fixed aspect or clipping can change framing.
2. In **Properties → Camera**, keep vertical field of view or open **Physical lens**, turn on **Frame using lens** and choose a sensor and focal length in millimetres. Edit either dimension for a custom sensor. A longer focal length narrows the field of view. The gate crops the sensor to fit.
3. In **Camera**, choose **Scene camera preview** and a camera. This replaces the viewport temporarily. Enable **Rule of thirds** for composition. **Pilot** a perspective camera with the ordinary fly controls. Reopen **Camera** to **Apply and exit pilot**, or press Escape to discard the move. Apply is one undo step. Alignment under a parent requires a representable local transform.
4. In preview, choose **Pick focus** and click a solid mesh. The focus setting measures distance along the camera axis in world units. Wait for the view to settle after resizing. A miss leaves focus alone. Clear tracking and turn off radial distortion first. Enable **Depth of field** in a scene-referred raster view to see blur. Click **Exit preview** or press Escape to return.
5. In **Lens effects**, raise **Flare strength** and choose **Flare shape → Response**. Classic retains the original look. Soft reflections spreads the reflections. Aperture adds tapered rays and up to three colored reflections. To match the Night Gallery replay, use strength 0.38, four ghosts, spacing 0.37, halo 0.32, radius 0.28, starburst 0.12 and streak 0.32 at f/4. Set strength to zero to turn flare off without losing the shape. Only visible filtered highlights contribute. Bright surfaces can reflect too. Stills omit raster lens effects.

Try [Camera Walk](../examples/CameraWalk/README.md) for gameplay camera controls and transitions.

### Preview path tracing on Metal 4

In Edit mode, choose **Camera → Perspective**, then **Rendering → Viewport → Path traced · Reference**. Frame a mesh from the hierarchy. The status bar counts samples per pixel (spp) confirmed on screen. The Rendering panel also shows submitted and GPU-completed counts. A camera preview can show an earlier pose while the new view starts at zero. Set the long edge in pixels, choose a sample target (zero runs continuously) and set the maximum scattering depth. Depth zero shows directly visible emission and the backdrop. Pause lets an in-flight sample finish. Reset starts a new sequence. Camera or lighting changes restart the image. Exposure preview changes the display only.

This pinhole preview supports rigid and skinned opaque, masked and fractional-coverage meshes. Keep optical boundaries, emitters and ordered stamps rigid. Blend alpha controls the chance of hitting a surface. Smooth and rough thin walls and validated solid glass with optional absorption follow the T3 material restrictions. A [hollow vessel](../examples/RenderingReference/README.md#hollow-glass) needs a continuous wall joined at its open lip. A [coated ring](../examples/RenderingReference/README.md#bulk-film-ring) can have one through-hole. Closed film glass requires unit transmission and a dielectric substrate. Separate inner shells, nested glass, touching medium bounds and camera starts on a boundary are unsupported. The [material gallery](../examples/RenderingReference/README.md#physical-material-gallery) demonstrates qualified T4 combinations. Only explicitly grouped placed stamps support ordered overlap. Projected decals remain unsupported. See [glass examples](../examples/RenderingReference/README.md#smooth-glass-and-thin-sheets). Ambiguous overlapping layers can prevent tracing. MetalFX may soften fractional edges or bleed color when layers move apart. The Rendering panel identifies unsupported materials. Switch back to **Raster** for viewport picking and authored raster effects. Viewport choices do not change the project. For a base M4 start at 320 px long edge, depth 4, 0 EV and 64 spp. Try 256 spp for stills or 192 px for navigation. Nutella uses up to 320 px, depth 4 and continuous sampling. It requires a primary perspective camera with manual exposure. Use `--inspect-camera` to navigate. Omit both path options for normal raster rendering.

Hazelnut keeps its panels even when the shell sets `HAZEL_OUTPUT_RESOLUTION`. Only use `--presentation-viewport` for scene-only qualification. In that mode the variable requests a fixed drawable size. Nutella continues to honor it directly.

From the checkout root after a macOS Release build, run one command at a time. Hazelnut starts the orbit view at the primary camera pose. The [Cornell Box](../examples/RenderingReference/RenderingReference-Cornell.hproj) and [textured Studio](../examples/RenderingShowcase/RenderingShowcase-PathStudio.hproj) need no script build. Studio uses the existing SurfaceDetail scene and prepared lighting with a separate content-only descriptor.

```sh
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-trace --project examples/RenderingReference/RenderingReference-Cornell.hproj
bin/Release-macos-arm64/Nutella/Nutella --metal --path-trace --project examples/RenderingReference/RenderingReference-Cornell.hproj
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-trace --project examples/RenderingShowcase/RenderingShowcase-PathStudio.hproj
bin/Release-macos-arm64/Nutella/Nutella --metal --path-trace --project examples/RenderingShowcase/RenderingShowcase-PathStudio.hproj
```

#### Interactive MetalFX preview

In the same Viewport menu select **Path traced · MetalFX**. Start with **50%**, **1 sample per frame** and **depth 4** on a base M4. Try 67% for fine edges or 2 samples for a steadier image. 100% denoises at native resolution. The maximum output budget is 3,686,400 pixels. The scaler can take seconds to prepare after a new size or mode. Continuous preview counts reconstructed frames. Pause holds a finished frame and Reset starts fresh. Camera, rigid object and skeletal motion reproject the last reconstructed image. Cuts, membership, changed lighting, incompatible materials and quality changes reset filtering. A moving light can keep the image visibly noisy.

MetalFX can soften textures, lose bright reflections or leave dark patches just after a cut. Reflections and glass still use first-surface motion. On the base M4, native 1440p at 4 samples per frame repeatedly missed presentation. Start at 1080p output with 50% input. Use Reference to check lighting or export numerical results. The controls are temporary. Raster stays the default. If MetalFX is unavailable, choose Reference in the editor. Nutella logs scaler startup failure and switches to Reference.

Both hosts accept `--path-denoised` or `--path-denoised=50,1,4`. The three numbers are input scale percent (50, 67, 75 or 100), samples per frame (1, 2 or 4) and scattering depth (0 through 16). Use one path option at a time.

```sh
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-denoised=50,1,4 --project examples/RenderingReference/RenderingReference-Cornell.hproj
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-denoised=50,1,4 --project examples/RenderingShowcase/RenderingShowcase-PathStudio.hproj
HAZEL_OUTPUT_RESOLUTION=1920x1080 bin/Release-macos-arm64/Nutella/Nutella --metal --path-denoised=50,1,4 --project examples/RenderingReference/RenderingReference-Cornell.hproj
HAZEL_OUTPUT_RESOLUTION=1920x1080 bin/Release-macos-arm64/Nutella/Nutella --metal --path-denoised=50,1,4 --project examples/RenderingShowcase/RenderingShowcase-PathStudio.hproj
```

#### Kinetic Gallery

Run one host at a time from the checkout root with the Release builds. The [Finder launcher](../examples/RenderingReference/Kinetic.command) starts Nutella.

```sh
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-denoised=50,1,4 --project examples/RenderingReference/RenderingReference-Kinetic.hproj
HAZEL_OUTPUT_RESOLUTION=1280x720 bin/Release-macos-arm64/Nutella/Nutella --metal --path-denoised=50,1,4 --project examples/RenderingReference/RenderingReference-Kinetic.hproj
```

In Edit, select **Shuttle** in Scene Hierarchy and change its Transform X. Press **Simulate** for the navigation camera or **Play** for the scene camera. Watch the copper ball ride the lift and the travelling lamp cross the glass. To settle the scene, press **Pause** on the runtime toolbar. Choose **Rendering → Viewport → Path traced · Reference**. Its count increases only while scene and camera agree. Motion can leave the previous completed preview visible as the next one starts. The separate Pause inside Rendering pauses tracing. Return to **Raster** in the same menu, then press Stop to discard simulation changes.

#### Stride Gallery

Open [Stride Gallery](../examples/RenderingReference/RenderingReference-Stride.hproj) for two independently animated runners. The [Finder launcher](../examples/RenderingReference/Stride.command) starts Release Nutella. Run one host at a time from the checkout root.

```sh
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore --path-denoised=50,1,4 --project examples/RenderingReference/RenderingReference-Stride.hproj
HAZEL_OUTPUT_RESOLUTION=1280x720 bin/Release-macos-arm64/Nutella/Nutella --metal --path-denoised=50,1,4 --project examples/RenderingReference/RenderingReference-Stride.hproj
```

Press **Play** for the front camera or **Simulate** to orbit. The porcelain runner moves along the deck through extracted root motion. The brass runner blends jog and sprint while carrying a wrist marker. Track the moving light, feet and reflections against the deck and copper ball. Relighting resets MetalFX history and bright edges can flicker. Reflections still use first-surface motion.

For a settled comparison press **Pause** on the runtime toolbar, select **Rendering → Viewport → Path traced · Reference** and hold the camera still. Resume simulation and switch back to **Path traced · MetalFX**. Open **Render Studio** and choose **Primary** to capture a pose while simulation continues. Close Studio to return to the current pose. Switch to **Raster** before stopping to compare silhouettes. Deforming emissive materials, optical interfaces and ordered stamps require a rigid mesh or a material change. Ordinary opaque and masked sections retain their existing material overrides.

### Render Studio on Metal 4

1. Compose a perspective view in Edit, Play or Simulate. Open **Rendering → Render Studio** from the viewport toolbar, or **View → Render Studio**. Drag its tab to move it. The settings icon gives the image the whole panel.
2. Pick **Current viewport** for the preview or pilot pose, otherwise for the orbit camera and its manual preview gain. During Play use **Active camera** for the live gameplay view, **Live inspection** during inspection or **Editor camera** for the independent orbit view. Pick **Primary** or a named perspective camera for its manual exposure and lens. A **Marker** in the root `Views` group supplies only a pose. Check the borrowed primary lens ID. The copy fits the displayed output aspect, so changing aspect can change framing. **Still lens** defaults to **Pinhole**. Both modes omit raster lens effects and motion blur.

   For **Thin lens**, select the camera in Properties and enable **Physical lens → Frame using lens**. Use a rigid perspective camera, manual exposure and manual focus. Clear any tracked subject. Set **Focus distance (m)** or preview that camera in Raster and use **Pick focus** on a surface. Pick a named camera, Primary or a marker borrowing the primary lens in Studio. For a marker or implicit primary, mark exactly one camera Primary. Viewport, active follow and orthographic selections are unavailable for this mode. Keep the pupil outside closed glass bounds.

   Choose **Thin lens** to sample a circular pupil at the linked f-number. A smaller number widens it. To hold exposure while going from f/2 to f/4 at fixed ISO, multiply shutter duration by four. Shutter only affects exposure here. Check **Linked camera** before rendering and **Captured shot** on the result. Quality presets leave the lens selection alone. More samples help at defocused edges and highlights.
3. Start with **1080p → Draft (16 spp)**. Preview, High and Ultra use 64, 256 and 1,024 samples per pixel. Custom accepts exact dimensions and sample counts. **Advanced** sets scattering depth and seed. Use **Save... → Save new** to name those four settings in your local profile. Choose a name under **Render preset** to apply it. An asterisk marks a changed draft. **Save...** also lets you update the selected preset, reload saved choices or confirm deletion. The camera, exposure, export location and project stay unchanged. Use a scene-referred scene with the [same material restrictions as Reference](#preview-path-tracing-on-metal-4).
4. Choose **Render still**. Studio freezes the current scene and pauses viewport rendering. Play and Simulate can continue moving. Pause the runtime first to capture a particular pose. Hatching marks areas awaiting display. Scroll over the image to zoom, drag to pan, choose **1:1** for actual pixels or **Fit** to recenter. At 1:1 or closer, hold Option over a pixel for its coordinates and linear RGB. The percentage tracks completed pixel samples. **Estimating...** changes to an approximate remaining render time after enough work completes. Dense tiles can change the estimate. Saving takes additional time. Cancel with the button or Escape in Studio. **Cancelling...** means outstanding work is draining. Retry when the render control returns.
5. In **Inspect & export**, drag **Display exposure** to see shadows and highlights. The reset arrow restores the captured value. For PNG or PNG + PFM, select **Captured** (default for each new render) or **Display** under **PNG exposure**. Verify the **Export PNG** or **Export Both** button shows the intended EV. To export another exposure, set **Display exposure**, select **Display**, and use a new folder name. No rerender is needed. See `captured_stops`, `png_exposure` and `applied_png_stops` in `render.txt`. PFM always stores the original linear floats. Choose a format and parent folder, name a new subfolder and click the export button. Keep `render.txt` and the matching project version for reproduction.

For CLI replay, select a saved perspective camera or marker in the saved start scene in Edit. Render, then scroll to **Captured shot → Copy CLI command**. Run beside that same project with Nutella on your shell path, or replace the executable name with its path. Use an unused output directory. This exports both files using captured exposure for PNG. A viewport, unsaved change or live pose needs to be saved as a static shot and rendered again. Keep the original project and asset versions with the still. The command cannot reconstruct later edits. In new `render.txt` files the quoted `project` field is the project filename. Older files can contain a private absolute path.

Switching tabs keeps work running. Edits and opening another project leave the captured job intact. Closing Studio cancels active work. Reopen it to inspect the last completed still. During a replacement, select **Last result** to zoom, pan or inspect the previous image. The percentage and Cancel button still refer to the new job. Cancel and wait for it to drain if you need to export the previous image. The next successful render replaces it. Export before quitting. Quitting cancels outstanding work and waits for retirement. An in-flight submission or encoder may take time to finish.

### Render a still on Metal 4

From the checkout root, build Release Nutella and run the following command. Choose a fresh destination inside an existing folder.

```sh
bin/Release-macos-arm64/Nutella/Nutella --render-still \
  --project examples/RenderingReference/RenderingReference-Cornell.hproj \
  --camera primary --size 960x960 --spp 256 --depth 8 --seed 1 \
  --format both --output build/cornell-still
```

Put `--render-still` first. Nutella freezes the start scene without running scripts. Use a scene-referred project with a perspective camera and manual exposure. A numeric camera entity ID uses its own pose and lens. Any other pose marker uses the primary lens. The copied camera fits the full output aspect. This mode ignores viewport resolution and uses the same Reference transport as Render Studio. Both viewports and still jobs choose light sampling automatically. With 2–32 local lights, the first scattering event accounts for the receiver when selecting a local light. For reproduction, keep `render.txt` with its light policy and random sequence version. Earlier weighted renders can differ in brightness because of a corrected light-order error.

Use `--lens thin` for the physical still described above. Omit the option or use `--lens pinhole` for the original path. Keep the same camera values for replay. The thin-lens report includes the active gate, pupil radius, manual focus and exposure inputs.

Defaults are `primary`, `1920x1080`, 256 spp, depth 8, seed 1 and `both`. Try 64, 256 or 1024 spp. Custom fixed targets span 1–16777216, depth 0–16 and seeds 0–4294967295. Memory admission can reject an extent. No automatic quality reductions. The progress count measures completed pixel samples. The time estimate excludes the first submission and needs at least a second of rendering. Jobs of one or two tiles show progress only. Short jobs may finish without an estimate.

Select `pfm` for scene-linear RGB32F, `png` for manual exposure, Neutral and sRGB, or `both`. The new directory contains the selected `linear.pfm` and/or `display.png` plus `render.txt` with camera matrices and estimator settings. Keep the matching project and asset versions. The metadata does not archive them. Press Control-C to cancel. Allow an active load, GPU submission or PNG encode to return. Publication is exclusive and happens only after every file closes successfully. Cancellation and errors exit nonzero.

## Play a scene

**Play** runs a copy of the open scene with scripts. **Simulate** runs physics alone. Pause to step through the copy. **Stop** discards changes to the copy and its temporary saves.

Use **File → Save** for the active document or **Save All** before export. Undo and Redo work in Edit mode. If the editor reports a file changed on disk, save a draft copy before comparing the files.

If a save reports that the encoded document is too large, keep the draft open. The byte count includes quoting, escaped text and file headers. Scenes and prefabs allow up to 67,108,864 bytes. Some asset formats have smaller limits. Shorten text or paths, undo the edit or split the content, then retry. Save As and Save Copy enforce the same limits. A size refusal leaves the destination and recovery copies untouched.

Save All reports each document separately. Check which files succeeded before you retry. Reduce the failed draft and retry the pending operation. If a move would make a reference too long for its file, choose a shorter destination. If the editor says a file was written but could not be reopened, check the destination before saving again.

### Fix a failed Play

Click **View problem** in the status bar or open **View → Problems**. **Play could not start** means a check failed before gameplay. **Play stopped** means the run ended after startup began. The original scene stays in Edit. Open **Console details** for the full error. Earlier attempts remain in Console after a successful retry.

- Use **Show Collider 3D** or **Show Script** to select the affected entity. Correct the field in Properties and try Play again.
- A script created only during Play may have no selectable entity. Check the named class and its prefab. For trusted sources, open **Project → Build Scripts**. If a custom path has expired, choose **Use Automatic** and retry with matching tools. A project supplied only as binaries needs a compatible replacement module and its dependencies.
- For a missing file in a level included by script, open **Build Settings** from Problems. Restore the dependency or correct and save that level. Refresh the review before export.

### Give one mesh its own material

Select the entity and expand **Mesh Renderer** in Properties. Each slot shows the material path and whether it comes from the mesh or an override. **Edit Material** changes the shared asset when you save. An override can also point to a shared asset.

Choose **Copy for this slot…** to start from the saved material. Give the copy a new project-relative `.hmat` path and choose **Copy and assign**. Edit the new material, then save both material and scene. Undoing the assignment keeps the new file. **Restore inheritance** returns to the mesh material.

Open `Import.himport` in the Content Browser to check the original source and Hazel’s owned copy. Choose the source you changed. If reimport refuses a changed material or texture, the accepted import stays available. Use **Show import** in Problems to review the conflict. Locate a moved original or restore compatible files and retry. For incompatible changes, import into a separate folder and compare before replacing any assignments.

## Choose where a change applies

- **Scene Settings** affects the open scene. Save the scene to keep a change.
- **Project → Project Settings** sets the startup scene, renderer, inputs and defaults for new scenes. Save reopens the project.
- **Edit → Editor Preferences** sets personal tools, scale and session behavior. [Settings and recovery](settings-and-resources.md)

## Set the game identity

Open **Project → Project Settings → Application**. Enter a display name or leave it blank to follow the project name. Choose a square PNG or JPEG in Assets, 16–2048 pixels wide. For a custom splash use an image up to 4096 pixels per side and 32 MiB. Choose **Disabled** to skip it.

[![Application settings for the exported game](images/application.png)](images/application.png)

[Build scripts](scripting.md) · [Export the game](packaging.md) · [Manual](README.md)
