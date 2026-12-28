# Animation

## Sprite clips

Open [Tiles.hsprites](../examples/Platformer/Assets/Art/Tiles.hsprites) in Platformer. Select a clip, scrub the frames and change a duration. **Play preview** runs inside the sheet. Save, then press the scene’s **Play** button to see your edit.

For your own sheet, right-click an image and choose **Create Sprite Sheet**. Use **Texture and grid** for regular cells or **Draw region** for individual frames. Set pivots in **Region details**. Create a clip and use **Add selected region** for each frame. Give each frame a positive duration in seconds. Keep the region IDs when replacing art.

To replace pixels, right-click the image in Content Browser and choose **Reimport image...**. Save any changes to a sheet using that image first. Reimport checks saved sheets, including ones you have closed. Each sheet needs its recorded image dimensions. Hazel leaves the regions and IDs alone. Check that the new pixels still line up with the old rectangles.

For a different atlas layout, choose **Import separately**, enter a new path under Assets and keep the original. Create or edit a sheet for the new image, check its regions and clips, then switch the references you intend to change. You can resize an image with no conflicting sheet. If Hazel cannot read a sheet, repair it or use a separate path. Images above 64 MiB have no thumbnail. Ordinary image import accepts up to 2,147,483,647 encoded bytes and 67,108,864 decoded pixels, subject to memory and device limits. Check application icons and splash images separately before export.

If a writer changes the source or destination, review them again. If publication was interrupted, check the image and any adjacent `.hazel-recovery` folder before retrying. Change one file at a time and wait for Reimport to finish before editing a sheet in another program.

To play a clip from code, add this class to the project, assign it to an entity with Sprite Renderer and Sprite Animation, then select a clip for **Run** in Properties.

```csharp
using Hazel;

public class Loop : Entity
{
    public SpriteAnimation Run;
    void OnCreate() => GetComponent<SpriteAnimationComponent>().Play(Run);
}
```

## Skeletal animation

In [Endless Runner](../examples/EndlessRunner/README.md), select **Athlete** and open **Graph** on Mesh Renderer. Start Play and change lanes. Watch **Side** and **Pace** in Inputs. [Runner.cs](../examples/EndlessRunner/Assets/Scripts/Source/Runner.cs) writes them on the athlete’s renderer. The controller supplies ground and jump signals.

```mermaid
flowchart LR
  A[Keys] --> B[Player script]
  B -->|Move intent| C[Jolt controller]
  C -->|Ground and jump| D[Pose graph]
  B -->|Side and Pace| D
  D --> E[Skinned mesh]
```

![The Athlete in an orange shirt and yellow shoes is caught mid-stride against green panels.](images/v2/character.png)

*The following study uses the Athlete from [Endless Runner](../examples/EndlessRunner/README.md) with a separate graph built to show a crossfade, a blend space and foot placement. The game uses its own Side and Pace controls.*

### Build a pose

Stop Play. Select a skinned mesh and choose **Create → Skeletal Graph** in Content Browser. To bring an open graph back into view, choose **View → Animation Graph**. Drag a compatible take from **Graph Inputs → Clips** onto the canvas. Connect the yellow Pose pin to Output. Right-click empty space to search for a node, or drag a port into empty space to find compatible operations.

Choose **+ Input** to add a typed control. Drop it on a matching port or place it on the graph and wire it yourself. Use **Details** for the selected item. In a narrow window, open **… → Show sidebar**. The same menu offers **Inputs**, **Clips**, **Rig & sockets** and **Asset preview**.

### Build a state machine

1. From a blank graph, choose **Create state machine**. Drop a clip in empty space for another state, or on a card to replace its take.
2. For a 1D blend, Shift-select two compatible clips and drag the pair into empty space on the map. Review their order, positions, name and input before creating the state. Double-click its card, then choose **Edit** on the blend node.
3. Drop a clip on the axis to add a sample or on a point to replace it. Move a point or edit its position precisely. Drag the playhead to test the mix. Hold Shift for free movement between snap points. For directional motion use a 2D blend with independent X and Y inputs.
4. Use the path or **Back** to return. Option-drag between cards on macOS, Alt-drag elsewhere, or right-click a card and choose **Make transition**. Drag an input onto Transition in the lower pane, set the comparison and choose **Create**. For a Boolean, click the true/false choice. Multiple conditions must all pass.
5. Select an arrow to edit its rule. Edit the comparison threshold and Output duration directly. Priority and exit phase are in the left column. Lower priority numbers run first. Right-click the arrow for reverse, destination and delete actions.

Save the graph. To use it on the selected mesh, choose **Bind to actor**, then save the scene. **Pin** keeps one actor in view. **Preview** runs the asset separately. During Play, **Test on actor** changes the selected instance and gameplay can overwrite the test on its next update. If a take is missing, check the imported skeleton and clip collection before rebinding.

![The Athlete shifts from idle into a run as the graph shows the transition halfway through.](images/v2/live-transition.png)

*Play highlights both states during the transition. Here the blend from Idle to Run is 51% complete.*

### Recover an animation edit

**Save** can update three files. The graph (`.hskgraph`) holds animation behavior. Node positions live in `Editor/AnimationLayouts/<graph path>.layout` under the project. Clip markers live beside the source mesh or clip library, with `.hmarkers` added to its filename. **Save Markers** writes only that marker library.

If another writer changes a file, read which saves finished and which edits remain. Choose **Save graph copy**, **Save layout copy** or **Save markers copy** for each outstanding edit you want to keep. Give each a new filename with the matching extension. Check the reported path after each copy. The original stays open and dirty. **Cancel** returns to the draft or the pending save prompt.

To check a copy safely, duplicate the project first. Put the copy at the matching original path in the duplicate, keeping a layout with its graph and markers with the same source library. Reopen the graph and inspect the edited nodes or clip. A graph copy alone contains neither node positions nor markers. Preserve both versions before resolving a conflict. **Reopen** asks what to do with unsaved edits. **Discard** abandons all remaining edits in that graph document, including unsaved markers. After a partial save, retry writes only the outstanding files.

### Watch the graph run

Double-click **State Machine**. Use **Preview** for an isolated run with test inputs, or start scene **Play** to follow a character. In Play, select its skinned mesh or pin it before switching selection. Widen the graph if the status is hidden, then hover **Play** in its toolbar to check the actor. Graph Inputs shows evaluated values. **Details → Inputs** keeps the controls for testing the instance.

The entry label marks where the graph starts. A green light shows which state is contributing now. During a crossfade, follow the filled arrow toward the destination. The advancing line and percentage show how much of the destination pose is in the mix. The two card bars show complementary weights. Gold marks selection, including when you inspect a different rule. Open the pose to see which nodes are producing it. A blend’s sample percentages are local to that blend.

Pause to hold the evaluated frame. Stop clears the lights. An unbound actor, a failed reload or a different saved revision can leave the map dark during Play. Check the actor and graph, save any intended edits and restart Play. Scrubbing a blend in isolation can show **Mix only** even when that state is outside the active pose.

![A marker at 0.66 lies between the jog and sprint clips while the Athlete runs in Play mode.](images/v2/blend-space.png)

*At a Pace of 0.66 the live marker sits between Jog and Sprint. Watch the pose and the weights together.*

### Check foot contact

1. Place a [Character Controller](physics.md#character-controller) on the mesh or its direct parent. Give the character a floor with a static **Collider 3D**.
2. Open the bound state machine’s graph. Choose **… → Add Foot Placement in Graph** or **Show Foot Placement**. Connect the pose through **Foot Placement** to **Output Pose** or the final IK node.
3. Select **Map humanoid joints**. Check the pelvis and each hip, knee and ankle against your skeleton. Correct ambiguous matches, click **Apply mapping** and save the graph. Save the scene separately for actor or collider changes.
4. In Play, select the bound mesh and the Foot Placement node. Enable **Show foot contacts in scene**. The left probe is solid, the right dashed. White shows ankle movement. Check each foot’s status and use **Select surface** to inspect a hit. Isolated preview only shows the pose.

![Two orange contact probes appear below the Athlete beside a graph connecting the state machine to Foot Placement and Output.](images/v2/foot-placement.png)

*The state machine feeds Foot Placement with a weight of 0.8. The orange probes show where the solver looks for the ground. Check for sliding in motion.*

If feet slide, compare the clip’s travel with the character’s speed and direction. Foot placement alone cannot fix a forward gait played through a reversal.

**Two-Bone Reach** stores a world target on the graph. Actors that need different scene targets need separate graphs. After duplicating a rig or instantiating a prefab, check the target before testing.
