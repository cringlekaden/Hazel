# Rendering and materials

Open **Starter 3D**. Select **One metre cube**, then **Mesh Renderer → Edit Material** on its surface. Lower **Roughness** and rotate **Directional key** to see the highlight move. Save the material separately from the scene.

[![Material controls and the lit cube](images/material.png)](images/material.png)

## Choose a surface

| Control | Use |
| --- | --- |
| Base color | Paint or metal color. The picker shows sRGB. Script colors are linear. |
| Metallic | Start at 0 for paint, wood or cloth and 1 for bare metal. |
| Roughness | Low values give sharp reflections. High values spread them out. |
| Normal map | Adds surface relief without changing the silhouette. Treat normals and roughness as linear data. |
| Alpha | Use Mask for cutouts and Blend for partial coverage. |

[![Lamp glass and chair fabric under evening light](images/Sponza-Lamp.png)](../examples/Sponza/README.md)

In [Sponza](../examples/Sponza/README.md), select view **5** and press **L** to compare thin-film glass and fabric sheen. View **7** shows clearcoat. Refraction uses the visible scene behind the surface. Nested glass and offscreen objects can look incorrect. [Artist credits](../examples/Sponza/NOTICE.md)

## Light the scene

1. Use **Scene-referred** presentation for lit 3D. **Display-referred** works well for 2D artwork.
2. Import a Radiance HDR panorama with **Import → Import Environment**. Prepare a preview, select **Use as sky** and **Use for lighting**, then **Apply to scene**. Adjust gain and yaw before changing camera exposure.
3. For room reflections, place a **Reflection Probe** inside the room. Set the projection box around the walls and the influence box inside it. Choose **Bake Static Probe**. Up to two probes can be active. Rebake after changing geometry, materials, lights or sky.

### Linked daylight in the experimental Alpha v2 build

To light a scene from solar time, use **Scene Settings → Environment → Source → Linked daylight** in a scene-referred project. Choose one enabled directional light or create and link a sun. Scrub **Start time** to move the sun, shadows, diffuse sky light and reflections together. **Preview** is temporary. Choose **Use preview** to keep its time. **Independent HDRI** returns to the authored settings. Applying a panorama from its asset editor also switches to independent lighting. One undo restores the previous assignment and mode. Static probes keep their last bake.

The [Headland example](../examples/Headland/README.md) includes the complete controls and a calibration court. Before the first save or probe bake, back up the whole project, including prepared assets, and retain your previous matching build. Older readers reject a saved Daylight block even when Linked is off. Unlinking keeps your settings. Newly stamped probe descriptors also require the new reader. To roll back, keep subsequent work separately and reopen the backup with the previous build.

## Adjust quality

[![Rendering controls in the viewport](images/quality.png)](images/quality.png)

Open **Rendering** in the viewport. Try lowering render scale first. For moving images, compare reconstruction modes at the same output size. MetalFX depends on the Mac and selected backend. Spatial reconstruction disables MSAA. Save the scene to keep your request.

**Automatic** selects Metal 4 on supported Apple Silicon Macs. Check **View → Diagnostics** and the player log for renderer details. A legacy project with an OpenGL or GLSLCompatibility request can be updated with **Project Settings → Migrate to Automatic**, then **Save**. [Platform limits](platforms-and-dependencies.md)
