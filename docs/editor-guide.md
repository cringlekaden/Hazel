# Work in Hazelnut

[Set up or download Hazelnut](getting-started.md) first. Open a `.hproj` through **File > Open Project…**, or pass it to the source launcher. Hazelnut restores the last successful project when no explicit project is supplied.

![Cairn Relay in Hazelnut](images/Editor.jpg)

## Metal editor and backend selection

Use [Project Settings backend selection](backend-selection.md) to save a request, inspect active capabilities and see restart requirements. Native and CI qualification are reported separately.

The default Automatic request selects OpenGL on Windows/Linux and available native Metal 4 on supported Apple Silicon/macOS configurations. On `feature/3d-foundations`, Apple Silicon
macOS builds can request available native Metal 4 through Automatic; `--metal` and `--opengl` explicitly override the project request
before window creation. Build and stage the offline shader packages using the
[Metal development instructions](development.md#experimental-metal-shader-resources).
See [Metal qualification scope](backend-selection.md#metal-qualification-scope) for native and CI coverage. Screenshots retain their stated platform attribution.

![Metal 4 Hazelnut editor on Apple M4](images/metal-m5-editor.png)
*Native Metal 4 drawable captured after workflow qualification. The retained console
history includes deliberately tested failure and cancellation cases.*

## Create and open content

With no project open, choose **New Project…**, **Open Project…** or a recent project in the viewport. **File > New Project…** starts with a 2D or 3D starter, a project name and a parent folder. Check the derived project destination, then choose **Create and Open**. If the folder is already taken, choose another location or edit the name. Hazelnut keeps the form so you can try again. The starter is ready to edit and play immediately.

Open scenes by double-clicking them in Content Browser or using **File > Open Scene…**. Normal Open reports repairable missing resources while retaining their authored references. Invalid/unsupported documents keep the previous session available.

### Set the game identity

Open **Project → Project Settings… → Application**. The display name follows the project name until you enter a different one. Leave it blank to follow the project again. The script identifier and save namespace stay separate.

Copy 8-bit PNG or JPEG files into the project's Assets folder. Choose a square **Application icon** (16–2048 px, ideally 1024 px). For **Startup splash**, choose **Hazel default**, **Custom** or **Disabled**. Custom shows an image picker. Use up to 4096 px per side and 32 MiB per file. Check the previews and click **Save** to reopen the saved project. **Restore defaults** resets the application fields before saving.

![Application settings with a custom icon and splash on Apple M4](images/hazelnut-application.png)

Move or rename images through the Content Browser to update their references. If an image goes missing, replace it or choose another before export. **Help → About Hazelnut** shows the running editor version, build and graphics backend.

### Move or rename project assets

In the Content Browser, drag a file or folder onto a folder tile or a breadcrumb. Right-click an entry (or focus it and press **Shift+F10**) for **Rename…** and **Move to folder…**. Enter a destination relative to Assets, or enter `.` for the project asset root. Keep the existing file extension. If documents have unsaved edits, choose **Save and Continue** to save them before moving, or cancel to keep editing.

Move an import folder to carry its source snapshot and cooked generations together. Individual meshes, materials, textures, clip libraries, graphs and prefabs can move between ordinary content folders. The editor reopens the saved workspace at the new paths and begins a fresh undo history. An interrupted move recovers when you next open the project.

Serialized managed Prefab, Sprite and SpriteAnimation fields follow their assets. Review literal paths in scripts or external tools yourself. For example, renaming Cairn Relay’s startup scene also requires editing its `Scene.LoadScene` call in `Surveyor.cs` and rebuilding scripts. Keep custom Premake source globs consistent when reorganizing C# files.

## Arrange entities and prefabs

Search the hierarchy by entity name or by a component such as “point light” or “character controller”. Matching ancestors stay visible. Select an entity to edit its **Name** and **Transform** in Properties. Choose **Add Component** and type to filter the available choices. Right-click a hierarchy entry for duplication, parenting and prefab creation. In the Content Browser, **Filter** includes skeletal graphs and skeletal clip collections.

Use the left viewport tools or **Q/W/E/R** to select, move, rotate and scale. Move and Rotate support local and world axes. Scale uses local axes. In a narrow dock, open the selected tool or the gear for the full set.

- **Camera** changes the editor projection, field of view, flying speed and preview aspect. Exposure preview adjusts the editor image until reset or a scene change.
- **Rendering** edits the current scene. Choose a preset or change reconstruction, scale, MSAA and effects individually. **Save** keeps these changes.
- **View** switches surface views. Open **Rendering diagnostics** for temporal, shadow, light and occlusion inspection.
- **Visibility** controls object icons, selection details and the grid. Press **G** in the viewport or use **View > Game view** to hide or restore editor overlays.

Camera, light, reflection probe and audio icons stay visible through geometry. Click an icon to select its entity. The nearest icon wins an overlap, with the lower entity handle breaking depth ties. Use the hierarchy for covered objects or turn off icons to pick the geometry underneath. The editor draws up to 512 visible markers. In spacious views, up to six markers show names where they fit. Select an object to inspect its frustum, range, cone or probe bounds.

Use **Scene Hierarchy > Add Entity** to create a root. Drag onto an entity to parent it; drag onto **Scene Root** to detach it. Reparenting preserves world pose and rejects nonrepresentable transforms. Properties edits local transforms; rigidbody/collider owners must remain roots.

Select an entity to edit its components and typed script fields in **Properties**. Referenced entities are selected by name within the current scene. The viewport offers transform gizmos; Runtime UI Rect entities also expose move/resize editing and anchor presets.

**Create Prefab** saves the selected subtree. Include its referenced owners and local visual/focus targets: detached prefabs reject references outside their subtree. Open a `.hprefab` in Content Browser, edit/save in **Prefab Inspector**, then **Instantiate and Select**. Instances receive independent identities and values; editing the source does not propagate to existing instances. UI styles remain shared assets.

## Save, Undo and runtime copies

**Ctrl+S / File > Save** saves the active scene or asset document. **Save As…** selects a new scene destination. **Save All…** handles eligible dirty documents. Replacement, close and export prompt for a decision when affected drafts are unsaved.

UI property edits and structural creation, duplicate, delete, reparent/reorder, component edits and prefab instantiation share scene/prefab history. Use **Edit > Undo/Redo**, **Ctrl+Z**, **Ctrl+Shift+Z** or **Ctrl+Y**. Text fields retain their local editing undo. History is bounded; [the UI reference](runtime-game-ui.md#inspect-and-edit-ui) describes its coverage and exact conflict guards.

Use the centered viewport buttons or the **Scene** menu to **Play, Simulate, Pause / Resume, Step and Stop**. Play runs a scene copy with scripts; Simulate runs physics without game scripts. Stop returns to the authored document. Runtime edits are not saved into it. Editor Play uses isolated in-memory game saves, cleared on Stop.

## Build scripts and export

**Project > Create Script…** creates C# source. **Build Scripts…** compiles scripts for the editor's configuration and reloads the assembly on success. The build resolves its tools when started. **Reload Scripts** refreshes reflected classes and fields from a prepared assembly. See [Scripting](scripting.md).

**Project > Export Game…** packages the saved project. Check the target, choose a package name and destination, then click **Export**. Use **Reveal Package** to locate the resulting archive. The operation links to its exact Console record for progress, results and diagnostics. See [Packaging](packaging.md#export-from-hazelnut).

## Settings and useful panels

**Project > Project Settings…** groups Application, General, New scenes, Rendering, Input, Physics and Scripting. **Save** reopens the project. **Revert** reloads the saved settings. Use **Scene Settings…** for the current scene. Changes participate in Undo and Redo immediately. Use **Save Scene** or the usual document save.

**Edit > Editor Preferences…** stores personal tools, scale, session behavior and the optional Windows custom caption. Tool choices apply when the next operation starts. **View > Diagnostics…** shows Play and tool readiness, renderer capabilities and installation paths. Project Settings and Graphics preferences flag changes that need a restart.

**View** restores hidden Hierarchy, Properties, Content Browser, Console and Runtime UI Debugger panels. Open `.hsprites`, `.hsgraph`, `.hstyle` and `.hfont` assets from Content Browser to edit sprite sheets, sprite graphs, styles and font families. Follow [Sprite authoring](sprite-authoring.md) or [Runtime UI](runtime-game-ui.md).

Fresh profiles open with the Viewport in the center, Scene Hierarchy on the left,
Properties on the right, and Content Browser below the Viewport. Choose **View >
Reset Workspace Layout** to restore that arrangement. On upgrade, a dedicated empty toolbar split can be reclaimed after the editor backs up the layout to `imgui.before-gallery.ini`. Shared stacks and custom panel positions are preserved. Open **…** inside the viewport to change navigation, grid, aspect or diagnostic views. The 3D floor follows XZ and the planar sprite workspace uses XY.

Preferences, sessions, project workspaces, docking layouts and resource caches have different owners. Their locations and recovery behavior are in [Settings and resources](settings-and-resources.md); preserve them when diagnosing problems.

## Edit an imported mesh material

Open a disposable copy of the [EditorRetest fixture](../tests/fixtures/EditorRetest/README.md)
with **File > Open Project…** and select `TextureCompression.hproj`. In
`Gallery.hazel`, select **Saved LiveBasis edit** in **Scene Hierarchy**.
In **Properties > Mesh Renderer > Surface 1**, check that **ClearcoatBasis**
is inherited from the mesh. Click **Edit Material** and verify **Roughness**
is **0.38**. Under **Textures > Base color**, check
`ColorAlphaBasis/images/0.htex`. Expand **Sampling and source preview**
and check **Wrap S > Clamp to edge**. Expand **Texture diagnostics** for the
codec, mip and allocation details available on your backend.

Click **Reveal in Assets** in the slot to locate
`Imported/LiveBasis/materials/21265d1b04b81b51.hmat` in Content Browser.
Use **Replace → Choose material…** to open the illustrated library. Select the orange **Gallery Amber** sphere. The slot now shows **Entity Override**. **Edit Material** opens a docked document with an independent live preview. Save that document, then focus the viewport and save the scene to persist the assignment. **Restore inheritance** returns this entity to the mesh material.

## Scene foundations

File > New Project creates a working 2D or PBR starter with the bundled templates.
The suggested technical identifier is editable under Advanced identity.
File > New Scene uses the same native
factory and the project's New scene defaults. The adjacent New Scene with projection
menu overrides only projection, retaining the selected content/presentation defaults.
Orthographic PBR and perspective unlit are supported. Lighting supports one
directional key and prepared image-based lighting, with scene-referred
exposure/Neutral presentation.
The metallic–roughness BRDF includes reciprocal GGX multiscattering with
coordinated diffuse energy accounting and an engine-owned converged BRDF table.
Rough metals retain more reflected energy; material values and prepared
environments keep their existing formats. Historical reference images remain
versioned separately. See the mathematics and qualification record
for measured numerical limits, pending owner visual acceptance and the unchanged
directional split-sum approximation.

Use **Camera > Projection** to change editor navigation independently
of runtime cameras. Orthographic pans with middle drag and zooms with the wheel; Perspective
uses Alt-left orbit, Alt-middle pan and Alt-right/wheel dolly. Project workspaces
retain both poses, FOV, speed, grid, icons, details and tool choices. Scene Settings edits a linear-color
background through Undo/Redo; the picker displays familiar sRGB values. See
[settings](settings-and-resources.md) and [color](color.md).

### Find and import assets

In **Content Browser**, use **Filter** to narrow the library and **View** to switch between Grid and List or adjust tile size. Tab from the toolbar into results, use the arrow keys to select an asset, and press Enter to open it. Hover a tile or focus it with the keyboard to see its full name and path. Right-click or press Shift+F10 for asset actions.

Choose **Filter → Needs Import** to find new glTF models and Radiance HDR panoramas. Click the state badge, double-click the tile, or focus it and press Enter. Review the destination and import settings. The browser selects and reveals the published prefab or environment. Open **Source details / Reimport** on a prefab to inspect its source and editable meshes. A **Source missing** badge leads to recovery while the accepted asset remains available. Materials and textures remain available in their asset pickers. If the original moved, choose **Locate project source...** in Source details and select its new location under Assets. Keep its sidecars beside it with their original relative paths. Failed reimport retains the previous accepted generation. Supported model features and recovery

PNG, JPEG, BMP and TGA files in Assets are already assignable textures. Use **Import → Texture** to bring in an external image or **Sprite sheet from image** to create a sheet. **Reimport image** reviews a replacement for an existing image and keeps its project path. Pickers show image content and distinguish same-name choices by their paths.

For a panorama, choose **Import → Import Environment** or open its **Needs Import** tile. The import form suggests the Preview lighting recipe. After preparation, select **Use as sky**, **Use for lighting**, or both, choose **Apply to scene**, then save the scene. Scene Settings also controls yaw and gain. The environment document shows the active stage, elapsed time and Cancel. A failed preparation keeps the previous published lighting available. **Retry preparation** retries the saved settings. **Prepare a preview-quality copy** offers a separate, less expensive result when the current profile costs too much. · Environment contract

### Static reflection probes

In a scene with **Scene-referred** presentation, add a **Reflection Probe**
component to an entity. Import a linear Radiance HDR panorama captured at the
entity position. Create an Environment asset for it, choose **Preview** or a
custom specular face size up to 512 px, and select **Prepare**. Assign the
prepared `.henv` in the probe Inspector, then enable the component. You can
author several probes and enable up to two in the same scene.

The entity's world position is both the capture point and the center of the
influence box. Box sizes are half extents in world units. The projection box
approximates the room's walls and must enclose the influence box. Its offset
lets you place the capture off-center. The viewport shows the capture point
and the selected boxes. Use the blend distance to fade the influence near the
edges and overlap the two volumes around a doorway. Probe boxes are aligned
to world axes and the panorama must use Hazel's world orientation.

Probes blend the local prefiltered radiance into the existing specular IBL.
The scene environment still supplies diffuse light and the optional sky.
Probe settings participate in scene Undo/Redo. Player assets need the
accepted `.henv` generation and its dependencies. Keep the HDR source
in the authoring project for future preparation.

To capture the scene in Hazelnut, select **Bake face size** and click **Bake Static
Probe**. The inspector offers 128, 256 and 512 px per face. The completed bake
becomes the probe's environment assignment and participates in Undo/Redo.
Rebake explicitly after changing the scene. See the
static probe bake workflow and Gallery comparison.

The static reflection study includes
reproduction commands, captures, and current qualification results.

## Navigate the viewport

The navigation selector changes only the private editor view, in both Edit and
Simulate. Planar: pan with middle/right drag, Shift + left drag or Option/Alt +
left drag; scroll zooms. Orbit: Option/Alt + left drag or Space + left drag orbits;
Shift + left drag and middle drag pan; Option/Alt + right drag and scroll dolly.
Hold right mouse for temporary look and WASD movement, Q/E down/up; Shift boosts
speed and Ctrl slows it for close-up inspection. Release right mouse or Escape to
release the pointer. A gesture begun over the image continues outside it.

F frames selected world bounds; Home resets the current navigation mode. Empty
selection does nothing. Camera movement never dirties a scene or changes its
runtime camera. Text fields, menus, popups and active gizmos retain input. Focus
loss, mode changes and viewport closure cancel gestures.

Play uses game input. For a primary perspective camera with unit world scale,
explicitly enable **Inspect camera**
to explore its runtime copy without changing scene camera transforms; **Restore
authored view** or Home restores its starting view. Stop releases inspection.
The [Rendering Showcase](../examples/RenderingShowcase/README.md#inspect-in-motion)
has the same optional native controller in Nutella. Fixed views remain available.

Selected mesh entities use the visible, depth-resolved entity-ID silhouette in
Hazelnut's output. Alpha cutouts and occlusion match picking; fully hidden meshes
have no edge. The edge stays inside selected coverage, at about two logical points
(rounded to framebuffer pixels). Sprite, UI and non-mesh cues retain their existing
behavior. The current silhouette operation requires matching single-sample targets.


### Metal ambient occlusion inspection

The [XeGTAO contact study](../examples/RenderingReference/README.md#xegtao-contact-study-metal-4)
demonstrates the current Metal-only AO implementation. Scene Settings authors
its enable, quality, world radius, strength and falloff. Undo/Redo and Save
use the ordinary scene presentation settings. The **View > Rendering diagnostics > AO...** popup shows
visibility/intermediate views and the last completed native GPU timing sample.
These inspection choices are private to the view. Timing intervals include GPU
synchronization; forward/world time also includes world 2D. They are not exclusive
pass costs. OpenGL displays an explicit inactive-request message.

Sampling is fixed across frames, but noticeable spatial noise and motion shimmer
remain even on Ultra. Static determinism does not imply motion stability.
Functional/correctness acceptance and the incomplete final visual-quality
qualification are recorded in XeGTAO.

### HDR bloom and manual exposure (development branch)

In **Scene Settings**, use scene-referred presentation and enable **Effects > Bloom**.
**Bloom intensity** scales the added highlight light. **Bloom radius** shifts
more of the filter weight to wider scales. The default intensity is 0.08 and
existing scenes keep bloom off. Edits support Undo/Redo, and
**Save** persists the controls. New-scene defaults can seed the enable switch.

**Exposure compensation (EV)** scales the scene by two per positive stop
before Neutral tone mapping. A value of 0 EV leaves the scene scale at unity.
Bloom responds to the same exposure as the scene and keeps the same
scene-linear highlight roll-in. In the material editor, **Emissive strength**
scales the emissive color in linear light. Use it to give a practical light
source HDR radiance. Screen UI, editor overlays, and outlines follow scene
presentation and do not feed bloom.

The HDR bloom study documents the pipeline, native
evidence, and steps to produce matched camera captures.

### HDR temporal antialiasing (development branch)

Choose **Scene Settings > Rendering > Reconstruction > Native TAA** for scene-referred presentation.
Save persists the request. **Project Settings > New scenes** can seed the same setting. Existing scenes default to off.
OpenGL keeps its ordinary rendering and reports the saved TAA request inactive.

The **View > Rendering diagnostics > TAA...** popup shows rigid-mesh motion, projection jitter, history
acceptance/rejection, history contribution and resolved HDR clamped for display,
and raw jittered input (which isolates projection sampling),
plus completed resolve timing and retained HDR/depth/ID history memory/reuse counts.
World 2D and screen UI remain unjittered. Skinning, morphs and vertex deformation
have no temporal correspondence support. AO inspection stays available through
**AO...** and bypasses TAA. Pre-exposure HDR history keeps exposure changes
responsive. No sharpening control is exposed.

TAA is under qualification; **owner visual re-review is pending** after a
geometric-edge correction. Consult the
implementation/evidence record and
manual moving-scene procedure before approving sharpness,
ghosting or AO stability. History memory excludes the separate private radiance/motion targets,
final framebuffer generations and timing heaps.

### Point and spot lights

Use **Scene → Add Point Light / Add Spot Light** and edit the light component in
Properties. Transform controls position and local -Z spot direction. Range is a
world-unit distance independent of scale; spot controls use half angles in degrees.
Intensity is renderer-relative linear incident radiance, not candela or lumens.
Light gizmos support viewport picking; selection shows the influence sphere or
inner/outer cones. **Lights...** in the viewport opens transient radiance,
occupancy/overflow and timing inspection. Metal uses Forward+; OpenGL 4.1 evaluates
the same lighting with a bounded loop. The shared limit is 320 enabled local lights;
excess submission reports an error. Point and spot shadow maps are opt-in.
See [the local-light gallery](../examples/RenderingReference/README.md#locallights_v1-authored-point-and-spot-gallery)
for a reproducible scene and launch commands, and its linked qualification status.

## Directional cascaded shadows (development foundation)

On `feature/3d-foundations`, **Scene Settings → Shadows → Cascaded shadows** enables an
opt-in four-cascade mesh shadow atlas. Changes use the scene history.
Choose 256/512/1024 or **2048 (Ultra)** texels per cascade and a finite world shadow distance; split
distribution trades near resolution against uniform coverage. Bias values are in
world texels: use the smallest normal/depth bias that avoids self-shadowing on
representative geometry. Cascade blend also controls the fade at shadow distance.
PCF retains the established three-texel box per cascade (16 explicit depth
fetches per map). Camera jitter does not move the atlas. Ultra's 4096×4096 depth
atlas uses 64 MiB per view, plus pending resized generations and other view resources.

Enable shadows and a directional key before inspecting. The viewport **Shadows...**
menu inspects visibility, cascade/overlap selection,
individual maps and current/next/blend in RGB. World-texel and normal-offset views
also expose raw numerical channels for capture tools. The unbiased pair keeps
the same fitted atlas and removes only receiver bias. Inspection is transient;
TAA history is inactive until returning to Shaded. Use fixed exposure for comparisons; capture tools can request raw linear channels.

Opaque and masked static meshes participate, including off-camera casters.
World 2D, sprites, point/spot lights and screen UI do not cast these shadows.
The [separate shadow study](../examples/RenderingReference/README.md#directional-shadow-study)
and design/qualification record describe the
current limits. The owner accepted the current CSM appearance for continued
development; broader production qualification remains separate. Windows/Linux and
Intel GPU execution require separate evidence. Directional PCSS is an
archived, unadopted experiment; its mixed-depth
contact path missed the declared cost budget. PCF remains the available filter.

### Spotlight shadow maps

Select a Spot Light, enable **Cast shadows**, and choose a **Shadow resolution**
of 256, 512 or 1024. New and older scenes default to shadows off. The viewport
**Lights…** popup reports how many lights received shadow maps. Up to four
enabled, emitting requests receive maps in ascending entity ID order. Remaining
spotlights keep illuminating the scene. Higher resolutions sharpen the fixed
PCF footprint and increase atlas memory and depth rasterization work.

The light's range and outer half angle define coverage. Opaque and masked
static meshes can cast shadows from outside the camera view. Open the
[spotlight shadow study](../examples/RenderingReference/README.md#spotlight-shadow-study)
to see two overlapping shadow maps, solid contact and a masked caster.
See the spotlight design record for qualification
and platform coverage.

### Point shadow maps

Select a **Point Light**, enable **Cast shadows**, and choose 256 or 512
for **Shadow resolution per face**. The default is off at 256. The first
enabled, emitting request in ascending entity ID order gets omnidirectional
shadows. Additional point lights retain their full unshadowed contribution.
The **View > Rendering diagnostics > Lights…** popup shows admission, atlas memory, and Metal GPU
generation time. The current atlas uses 1.5 MiB at 256 or 6 MiB at 512 per
view, plus pending replacement generations.

Opaque and masked static meshes cast point shadows, including off-camera
casters. Light rotation and scale leave coverage unchanged. See the
[point and spot shadow study](../examples/RenderingReference/README.md#point-and-spot-shadow-study)
and the qualification record.

### Configure a skeletal state machine

Open **State Machine → Open states** in the animation document. Add a clip state from the canvas context menu. Double-click a state to edit its pose graph. Drag an outgoing transition pin to another state, then select the curve to edit its conditions, priority, exit phase and fade. Lower priority numbers run first. A terminal state holds its final pose. Older controller-bound graphs retain their jump, landing and turn roles.

### Gameplay bodies in a 3D scene

Add **Collider 3D** to an entity with a rigid world transform. Select Static for level geometry, Kinematic for a commanded or translating platform, or Dynamic for a responding solid. Set dimensions on the collider and put a scaled visual mesh on a child. Shapes include boxes, spheres, capsules and convex hulls with 4–64 points. A dynamic solid needs an inner radius of at least 0.05 m. Its inspector exposes mass in kilograms, friction, restitution, damping, gravity, initial activation and sleeping.

Use Physics in Project Settings to name collision bits. Existing bit indices stay attached to the same masks when renamed. Both objects' masks must admit the other's category to interact. Select Sensor for gameplay overlap events or Query only for shapes used solely by casts. A sensor reports occupancy at the fixed tick endpoint. A fast object can cross the entire sensor between endpoints.

In C#, get a `Body3DComponent` to set velocity, apply a world-space impulse, wake, sleep, teleport or reset. Commands take effect on a gameplay physics tick. For an untracked kinematic body, `MoveKinematic` requests continuous translation of up to 3.2 m per tick. Teleport cuts the trajectory. Reset restores the authored spawn and initial activation. `Physics3D.Layer` resolves a project name. `Physics3D.RayCast` and `SweepSphere` accept displacement, category mask, participation layers and an optional ignored entity, and return the entity ID, hit fraction, point and normal. Virtual controllers have no rigid inner body and do not appear in these casts.

Override `OnBodyContactBegin` and `OnBodyContactEnd` on either body to observe native contact lifetime. Sleeping can end a native contact. Sensor scripts receive `OnSensorEnter` and `OnSensorExit`. The callbacks carry the other entity ID and fixed tick. A character can stand on a responding body and apply one standing load per tick. Side contact blocks the character. For intentional pushing, issue a managed impulse to the body.

<a id="author-a-skeletal-state-machine"></a>

### Author an animation pose graph

Select the character’s skinned mesh in the hierarchy. Open its bound **Graph** from **Mesh Renderer**, or choose **Create → Skeletal Graph** in the Content Browser. The animation document docks beside the scene. You can drag its tab to another dock.

A new graph opens with **Output Pose**. Drag a take from **Clips** onto the canvas. Drag the diamond on the Animation Player header to the diamond beside **Pose** on Output Pose. Set the player’s **Rate** inline. Choose **Save**, then **Bind to actor** for a new graph. Save the scene to keep the binding and press the scene Play button to see the result.

Use **Inputs → + Input** to create a named value. Drag its name onto the canvas and connect its output to a matching input. Connected ports read the upstream value. Unconnected value ports use their inline defaults. **+ Node** opens the operation menu. A **Blend Space 2D** takes two float axes. Open **Edit samples** to add compatible clips and drag their points around the neutral clip. In Play, turn on **Test position** and drag across the plot to drive its connected float inputs on the inspected actor. **Arrange** lays out the nodes from inputs to output and supports Undo. A **State Machine** produces a pose and opens its own transition canvas. Use the **Graph** breadcrumb to return to the root.

During scene Play the document identifies the inspected actor and highlights evaluated nodes and wires. Select a second rig using the same graph to inspect its independent instance. **Pin** holds the current actor. In **Inputs**, **Test this actor** enables temporary changes to that actor’s inputs. Gameplay can write a subsequent value. Stop the scene to edit structure, save and play again. The editor validates completed edits automatically. An invalid connection or incomplete motion keeps the draft available for repair and preserves the previous compatible preview.

Open **… → Rig & sockets** for rig settings. A Two-Bone IK node belongs immediately before Output Pose. Its target is resolved after physics. Attach props by selecting a child of the rig in the hierarchy and choosing its **Attachment joint** and local **Transform**. **… → Asset preview** opens the independent preview for clip inspection.

The graph file contains runtime behavior. Keep the matching project file under **Editor/AnimationLayouts** to share node positions. Docking, selection, camera, preview time and runtime input changes are editor or instance state. Saving an existing V5 graph writes its V6 pose-graph representation.

### Drive a character pose graph

Assign the graph to the rig's **Mesh Renderer**. Put the character controller and gameplay script on the parent actor. Assign the rig entity to the script's **Rig** field. A reference script reads camera-relative keyboard movement and sends named, typed values to the rig. Each actor owns its graph instance. [CharacterLocomotion.cs](../tests/fixtures/CharacterCourse/ED01/CharacterLocomotion.cs)

In Play, select the rig and open **Mesh Renderer → Open graph → Inputs**. The selected actor's name appears beside **Live**. Values show the last evaluated fixed tick. Hover a value to see its source. **Test this actor** sends an instance-local write. A subsequent script or controller write can replace it. Stop Play, edit structure, save and enter Play to load the changed graph. Graph positions belong to the document's editor layout. The canvas remembers the user's view for each pose subgraph.

For a locomotion machine, use a directional blend space for walking and separate looped run and sprint states. Wire the character-relative axes into the space. **Match gait phase** on a transition between looping clip or blend-space states transfers normalized cycle progress. Set the clips' start times at corresponding stride phases. Jump takeoff and landing use one-shot clips. A grounded-state predicate also handles leaving a ledge without a jump request.

From **+ Node**, choose **Foot Placement**. It inserts into the final pose chain. Select it, choose **Map humanoid joints**, then check the pelvis and the left and right hip, knee and ankle in the inspector. Choose explicit joints for other rigs. Drag a Float input to **Weight** to control influence during Play. Under **Contact settings**, set sole height in rig metres, per-foot probe offsets, acquisition and release thresholds, timing, pelvis travel and knee limits. **Show foot contacts in scene** shows the query, planted target normal, solved leg and pelvis adjustment on the selected actor. A grounded controller supplies the scene-query context. Connect a separate **Two-Bone IK** after Foot Placement to place the hand on the completed lower-body pose. Sockets use the finished pose.
