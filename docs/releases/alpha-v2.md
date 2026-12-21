# What's new in Hazel Alpha v2

**0.2.0 build 2 · Apple Silicon · Metal 4 · Build from source**

Frame a shot without leaving the editor view. Lower the sun until a long shadow crosses the floor. Freeze the scene in Render Studio and compare a pinhole still with a thin-lens exposure. Alpha v2 brings those steps together in Hazelnut. You can also see why a character changed state, why a light lost its shadow and which files will make it into an exported game.

[Read the changelog](../../CHANGELOG.md) · [Start a project](../getting-started.md) · [Open the manual](../README.md)

Alpha v1 already had skeletal animation, material editing, C# gameplay and game export. Its Mac renderer already used Metal 4 and offered MetalFX. This release brings the camera, lighting and animation tools closer to the scene you’re editing, adds new ways to trace light and makes the trip from Play to a standalone game easier to inspect.

**Build a tabletop scene.** Choose **File → New Project → 3D Lit Scene**. In Scene Hierarchy, right-click **One metre cube** and choose **Duplicate Subtree**. Name the copy **Floor**. In its Transform, set scale to `12, 0.1, 12` and position to `0, −0.55, 0`. Its top now meets the original cube. Keep **Directional key** enabled. Save the scene.

![Hazelnut shows a copper knot and round mirror between the scene hierarchy and camera properties, with an inset view and nine material previews.](../images/v2/workspace.png)

*Hazelnut on Metal 4. Orbit is a custom scene made for this tour. Follow the steps below in the 3D starter or your own project.*

## Frame the shot without leaving the scene

Select **Camera**. A small preview shows its view while the main viewport stays under your control. Drag the camera in the scene and watch the frame change in the corner. Orbit the editor camera to check a wall or a sightline without moving the shot.

![The Orbit camera is selected. A smaller view in the lower right frames just the knot.](../images/v2/camera-preview.png)

*Select a camera to see its picture-in-picture preview while you orbit the scene.*

Use **Pilot** when you want to compose from inside the camera. Apply the change or discard it to return to your editor view. **Pick focus** lets you choose a surface in the shot, and the inspector still accepts an exact distance. Focus distance runs along the lens axis. Two objects near opposite edges of the frame can share a plane of focus even when their distances from the camera differ. The inset refreshes independently. Use the [full camera preview](../editor-guide.md#frame-a-scene-camera) to check fine detail.

For gameplay, [CameraComponent.Activate](../api.md#components) can cut or request a timed transition. Different projection types cut immediately. The Soft and Aperture flare styles are raster effects. Shutter duration affects exposure in a physical still. It does not simulate motion blur.

## Light a scene through sunset

Open **Project → Scene Settings → Environment → Source**. Choose **Linked daylight** and check that **Sun** points to **Directional key**. Set **Position** to **Local solar time**. This gives the directional sun and sky a shared time of day. With the link enabled, use **Edit sun path** to change the effective sun direction. You can still use an independent HDR environment for a scene with its own lighting.

The clock uses local solar time. Preview a low sun, then choose **Use preview** to keep that starting time and save the scene. During gameplay a [C# script](../scripting.md#linked-daylight) can pause or reverse the clock, set the hour and change the haze. The link coordinates the direct sun, visible sky and environment lighting.

For a studio setup, [add a rectangle light](../editor-guide.md#light-a-scene-with-a-rectangle), aim its luminous face at the cube and drag an edge. Keeping power constant spreads the same output across the new area. Keeping radiance constant lets a larger panel emit more total light. Try doubling the panel’s width at fixed power. Surface brightness halves, though the cube’s brightness also depends on the angle and distance. Up to four panels can be enabled. In Raster, spots and rectangles share four shadow maps. A view from the panel center gives a hard shadow. Reference samples across the panel, so an obstacle can block just part of the light.

![Low sunlight catches the copper knot and casts a long shadow from the blue ball.](../images/v2/sunset.png)

*Low sun in the Orbit study. The light rakes across the plinth while the columns cast long bands across the floor.*

## Compare shadows and reflections

1. Disable the rectangle light if you added one. Keep just one directional light enabled. If using linked daylight, pause the clock with the sun **above** the horizon. Raise the original cube to Y = 0.25 and angle your editor view down to see the gap and the shadow on **Floor**.
2. Return to **Edit**, exit Pilot and close the full camera preview. Choose **Camera → Perspective**, **View → Lit** and **Rendering → Viewport → Raster**. On a narrow toolbar open **Viewport settings** first.
3. In **Rendering → Shadows and reflections**, click **Open Shadows**. Enable **Cascaded shadows**. Check **Directional key → Properties** for **Raster · 4 cascades** and make sure the floor receives the cube’s shadow. If the light is below the horizon, raise the sun before continuing.
4. Reopen **Shadows and reflections**, enable **Use compatible preview** and select **Fit 1280 × 720**. This gives the Edit view native 1× sampling without TAA or upscaling. Keep the light, view and resolution fixed as you switch methods.

| Method | What to look for |
| --- | --- |
| Shadow Maps (PCF) | The default filtered shadow, also a useful baseline for evaluating a scene. |
| Ray Traced (Hard) | A sharp edge from a single sun direction. |
| Ray Traced (Soft) | A tight edge near contact that widens with distance from the blocker. Change the sun's angular diameter to control softness. |

Wait for **Active · Hard shadows** or **Active · Soft shadows** before comparing a ray mode. If you see a fallback or no eligible pixels, [check the viewport requirements](../editor-guide.md#compare-shadows-and-reflections). Try lowering the cube back onto the floor and compare the contact edge again.

Look at the shadow bands on the green plinth and the contact beneath the blue sphere. These three crops use the same Orbit scene, camera, lighting, exposure and 1088 × 590 native Edit view. Only the shadow method changes. Open each image at full size to compare the edges.

![Filtered shadow bands cross the fluted green plinth below a copper sculpture.](../images/v2/shadow-pcf.png)

***Shadow Maps (PCF)** · Filtering softens the projected shadow map edges. This is the default.*

![Shadow bands cross the same plinth with sharply defined edges.](../images/v2/shadow-hard.png)

***Ray Traced (Hard)** · A single direction keeps the edge sharp even across the floor.*

![Shadow bands feather across the same plinth and floor.](../images/v2/shadow-soft.png)

***Ray Traced (Soft)** · A 0.5357° sun spreads the bands cast by distant blockers while the contact stays tight.*

**Find an object outside the frame.** For a separate comparison, return to PCF. Give **Floor** a [local material copy](../rendering.md), keep it opaque and set **Metallic** to 1 and **Roughness** to 0.1. Save the material. Leave out point lights, spot lights and planar reflectors. Enable **Mirror reflections** and wait for **Active · One bounce**. Look down until the cube slips just above the viewport while its reflection stays on the floor. Toggle the option to see which detail the mirror ray recovers. Rough surfaces keep their conventional response.

![A round mirror beside the sculpture reflects a red sphere outside the camera view.](../images/v2/ray-reflection.png)

***Ray-traced reflections** · In a wider view of Orbit, the round mirror reveals a red sphere outside the frame. This capture also uses soft sun shadows.*

Choose **Restore viewport** to clear the requests and temporary overrides. These optional Metal 4 ray previews last for the current project session in perspective Edit. The inset, Pilot, Play, Studio and exported games do not inherit them.

```mermaid
flowchart TD
    A[Scene and cameras] --> B[Perspective Edit]
    A --> C[Render Studio snapshot]
    A --> D[Play or exported game]
    B --> E[Raster with optional rays]
    B --> F[Reference or MetalFX preview]
    C --> G[Reference still]
    G --> H[PNG / PFM and render.txt]
    D --> I[Game rendering settings]
```

Use **Path traced · Reference** for progressive accumulation. Try **Path traced · MetalFX** for a reconstructed moving preview. Fine detail can soften and motion can leave noise or trails. Return to Raster for picking.

## Capture a Reference still

Save the scene and check the composition through **Camera**. For a gameplay pose, pause before capture. Open **View → Render Studio**, choose the perspective camera, select **Pinhole** and click **Render still**. For a second image, use a physical camera with manual focus and exposure. Place another subject behind the cube and switch from **Pinhole** to **Thin lens**. Widen the aperture and match exposure before comparing the out-of-focus edges. A running still retains its captured inputs. Capture again if you change the scene and want the new composition.

Choose PNG for the displayed exposure or PFM for linear pixels. Keep the capture record and matching project assets if you want to reproduce a shot. The record in `render.txt` includes camera, dimensions, sample count, scattering depth, seed and exposure. Changing PNG exposure leaves the linear samples intact. For a saved camera in the startup scene, **Copy CLI command** provides a [Nutella replay](../editor-guide.md#render-a-still-on-metal-4). It cannot recreate unsaved edits or a live pose.

![Render Studio shows a copper trefoil on a fluted green plinth and a round mirror beside the camera settings.](../images/v2/render-studio.png)

*The Orbit camera frames the sculpture in Render Studio with a pinhole lens and the 64-sample Preview preset.*

![A copper knot stands on a fluted green plinth beside a round mirror reflecting a red sphere.](../images/v2/reference.jpg)

*Orbit, rendered with Reference at 1280 × 720 and 512 samples per pixel. The round mirror catches a red sphere outside the camera view.*

The final still uses the same saved Orbit shot as the 64-sample preview above, with a larger sample budget. Both use seed 1, depth 6 and +0.125 EV. This page uses a compressed copy of the display PNG. Keep the full linear PFM for comparisons.

### When the two images disagree

A raster reflection can miss an object just outside the image. A mirror ray can find it, but only for eligible surfaces. A Reference path can scatter again after that reflection. Before treating the difference as a bug, compare a matte surface and an opaque glossy one at the same exposure. Then add glass. Reference distinguishes thin walls from closed volumes, and a broken or overlapping boundary can make a volume ambiguous. [Check the material limits](../editor-guide.md#preview-path-tracing-on-metal-4) before increasing the sample count.

## See why a character changes state

Open [Endless Runner](../../examples/EndlessRunner/README.md) and build its scripts. Select **Athlete**, open its graph on Mesh Renderer, then press **Play** and start a run. Tap A or D. In Graph Inputs, **Side** points toward the new lane and returns toward zero as you settle in. **Pace** increases with distance. [Runner.cs](../../examples/EndlessRunner/Assets/Scripts/Source/Runner.cs) writes both values. Open the state machine and inspect the transition from Run to Sprint. It checks for a pace of at least 9.

For your own graph, stop Play and select a skinned mesh. **Content Browser → Create → Skeletal Graph** makes the asset. **View → Animation Graph** reveals its open editor. An entry state answers “Where does playback begin?” The green indicator answers “What is playing now?” A gold selection lets you inspect a different state while the character keeps moving. During a crossfade, follow the highlighted direction and watch the contribution change.

Try a state machine with **Idle**, **Movement** and **Airborne**. Open Movement and drive a one-dimensional Walk/Run blend with Speed. Scrub between the clips to inspect their weights. Return through the breadcrumbs and select an arrow to edit its rule below the state machine. When feet float or slide, [review joint mapping and inspect live contact information](../animation.md#check-foot-contact) during Play. A valid contact cannot correct a mismatched stride.

![The Athlete shifts from idle into a run as the graph shows the transition halfway through.](../images/v2/live-transition.png)

*A separate graph on the Athlete shows Idle blending into Run. The shipped Runner graph uses Side and Pace.*

![A marker at 0.66 lies between the jog and sprint clips while the Athlete runs in Play mode.](../images/v2/blend-space.png)

*The 1D blend space mixes jog and sprint in response to Pace.*

## Repair a project and get it out of the editor

Problems keeps current failures actionable. Console retains the sequence of events, groups repeats and lets you inspect the selected message. A bad script constructor or `OnCreate` can stop Play and return you to the authored scene. Check the first error, fix the assignment or source and retry. For a physics error, check the named body and collider dimensions before changing the controller code.

A studio-lit sphere makes it easier to compare two materials under the same lighting. The browser caches thumbnails and prioritizes visible work as you scroll. Before an edit, check whether you want to change every user of a file or just one mesh slot. A local copy leaves the other assignments alone. Textures can still be shared.

![Nine sphere previews from polished brass to glossy red in the Content Browser.](../images/v2/studio-thumbnails.png)

*Compare surface finishes under the same HDR studio lighting.*

Before export, save your work and review Build Settings. In [Platformer](../../examples/Platformer/README.md), [include both levels](../packaging.md#export-from-hazelnut) loaded by name from scripts, then move the exported game to a different directory and confirm it can load its next level. Reopen the game to verify that progress uses the intended save namespace.

### A menu bug in two games

In both games, a title and the screen it described could share a name. After a return to the menu, a lookup for **Settings** or **Controls** could find the text instead of the canvas. The titles now have their own names. In your own project, try reopening each screen from the main menu. If a button highlights without doing anything, check its [action and event owner](../runtime-game-ui.md#build-a-menu) and the entity your script actually found.

## Inside the engine

### A frame can finish before its readers do

An editor thumbnail can still be on screen in a detached window after the renderer has advanced to another frame. Reusing the underlying image too early can show stale content. Hazel's render graph tracks which version a pass produces and which operations read it. The native backend keeps the image alive until those readers finish. A failed batch cannot publish its result as a successful replacement.

Consider a focus click. If the camera has moved, the newest depth buffer can be perfectly valid for the wrong frame. Hazel uses the displayed view for that pick. A shadow draw has a similar obligation to retain the same accepted texture as the material when a cutout image is replaced.

```mermaid
flowchart LR
    A[Ordered view operations] --> B[Check dependencies]
    B --> C[Metal submission]
    C --> D[Display readers]
    C --> E[Pick and depth readback]
    D --> F[Retire after completion]
    E --> F
```

The [graph](../../Hazel/src/Hazel/Renderer/Graph/RenderGraph.h) checks resource ranges, attachment contents and whether reads have a matching writer or valid import. Where the graph drives execution, Metal consumes the checked operations in the supplied order. Same-batch readers need the matching producer. Later reuse needs a committed result. This design preserves ordering and leaves native synchronization with the backend.

The same distinction matters across frames. A temporal effect may consume the previous frame's data in the very next submission, even when the previous graph has finished using it. Native Metal operations still manage synchronization, acceleration structures and reconstruction. Their inputs and outputs participate in the graph's checks.

### A shadow moves even when the wall stands still

Imagine a moving arm casting a shadow across a wall in a fixed shot. Reusing the previous frame solely because the wall stayed put would leave a trail.

The [soft shadow path](../../Hazel/Resources/shaders/Slang/Solar.slang) samples the sun's disk with one visibility ray per eligible pixel. The renderer combines compatible observations over time and accounts for where a moving blocker used to be and where it is now. That helps old shadows clear as the blocker moves. A blocker-distance estimate guides spatial filtering. Fine grain can remain briefly after movement stops.

Animated meshes add a second moving surface. The CPU evaluates the character’s pose. GPU skinning produces deformed vertex data shared by raster and ray work. Keeping those views of the geometry consistent matters when an arm casts a shadow across the body.

### Sampling and editor refresh run at different speeds

A still render can complete a small piece of work between editor frames. Waiting for the next interface refresh before submitting more work wastes that time. Render Studio can now advance on GPU completion and display completed regions as the editor refreshes. This keeps the captured scene stable while you inspect progress or cancel the job.

[StillJob](../../Hazel/src/Hazel/Renderer/Scene/StillJob.cpp) keeps image work separate from display exposure. Cancellation stops new work and lets outstanding work drain. The previous completed image stays available while a replacement runs. Large jobs can still take time to cancel or export.

### What reaches the player

The shader build combines Slang surface and compute programs, GLSL-derived shaders and native Metal libraries. [Delivery verification](../development.md#packages) compares the declared outputs with both host stages and the shader trees extracted from supplied archives. Comparing file names and hashes catches an older library copied into the game even when its size happens to match.

Scripts have a similar distinction. A compiler can produce a DLL that the current project cannot activate. Hazelnut checks a staged build before switching. Failed activation can leave the previous module active. If a worker or event subscription keeps an old generation alive, save and restart. Export uses saved inputs and a reviewed dependency plan, including explicit choices for dynamic content. Review again when an input changes.

### Keep a bad edit recoverable

A save can succeed at the filesystem level and still produce a document too large for the reader. Hazel checks the encoded byte count, including quoted text and escapes, before replacement. When a document is too large, keep the draft open, shorten or split the content and retry. [Save All reports individual results](../settings-and-resources.md#recover-your-work).

Player progress has a separate lifetime. Nutella takes a writer lease for the save namespace and checks spelling even on a case-insensitive disk. If a second copy reports that the namespace is busy, close the first game before retrying. Keeping the same identity lets progress survive relocation. Two unrelated games should never share it.

## Upgrading from Alpha v1

Back up projects and saves, then [open a copy with matching tools](../getting-started.md#opening-older-projects). Migrate explicit OpenGL requests to Automatic, rebuild trusted scripts, check manual reimports and keep the save namespace spelling. Review any use of the reserved bindings slot. Keep the old project and tools for rollback.

### Limits to plan around

Alpha v2 targets local source builds on Apple Silicon with macOS 27 or later and Metal 4. Windows and Linux graphics are unavailable. Cold asset loads, scaler preparation and first Play can take time. High resolutions and overlapping views increase memory use. Avoid native 1440p denoised tracing at four samples per frame. Long-session stability and thermal behavior remain unqualified. See [platform requirements and notices](../platforms-and-dependencies.md) and [Reference material restrictions](../editor-guide.md#preview-path-tracing-on-metal-4).

## Looking ahead

For Alpha v3 and v4 we’re targeting a shorter editing loop with integrated C# editing and builds, live asset reimport, autosave and recovery. Visual scripting is a goal for Beta. Native Vulkan work for Windows and Linux still needs testing on those platforms. Priorities and timing may change.
