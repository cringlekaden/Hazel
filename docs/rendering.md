# Rendering and materials

Choose **File → New Project → 3D Lit Scene**. Select **One metre cube** in the hierarchy and expand **Mesh Renderer** in Properties.

1. Click **Make local copy**, enter an unused asset path such as `Cube.hmat` and click **Copy and assign**. Check that the slot says **Local**.
2. Click **Edit shared** on that slot. Check the file path in the Material panel, lower **Roughness** and click **Save**. Every object using that file updates.
3. Select **Directional key** and rotate it with **E** to move the highlight. Save the scene to keep the assignment and light rotation.

**Local** means this slot overrides the mesh’s default assignment. Multiple objects can still use the assigned file. **Make local copy** copies the saved material and keeps textures shared. Undo restores the assignment and leaves the new file in place. To copy unsaved material changes, use **Duplicate** in the Material panel, then assign the new file with **Replace** on the mesh.

![The Copper material inspector shows a lit sphere, a metallic value of 0.61, and roughness of 0.16.](images/v2/material-editor.png)

*In this custom scene, the Copper material stays open alongside the mesh it shades. Watch the highlight on the knot as you edit the roughness.*

## Read a material preview

The Material panel lights a sphere in a studio environment so you can compare surfaces under consistent lighting. If that environment is unavailable, the preview uses direct lights. Check the result on the actual model under the scene lights before you finish.

Content Browser reuses cached thumbnails while you scroll. Pause to let visible tiles fill in. If a tile says **Preview on selection**, select it to give its preview priority. A thumbnail does not tell you whether a draft has been saved. Check the open material and the file path.

![Nine sphere previews from polished brass to glossy red in the Content Browser.](images/v2/studio-thumbnails.png)

*Compare surface finishes under the same HDR studio lighting.*

## Choose a surface

| Control | Use |
| --- | --- |
| Base color | Paint or metal color. The picker shows sRGB. Script colors are linear. |
| Metallic | Start at 0 for paint, wood or cloth and 1 for bare metal. |
| Roughness | Low values give sharp reflections. High values spread them out. |
| Normal map | Add surface relief without changing the silhouette. Treat normals and roughness as linear data. |
| Alpha | Use Mask for cutouts and Blend for partial coverage. |

For a lacquered finish, open **Advanced material settings**, raise **Clearcoat weight** and adjust **Clearcoat roughness**. For fabric, try **Sheen color** and **Sheen roughness**. For a thin-film effect, raise **Iridescence weight** and adjust the film thickness. Rotate the view to see how the highlights change.

Use **Optical transmission** for a material that refracts light. Raster refraction relies on visible scene detail and can miss objects outside the view. Check [Reference material limits](editor-guide.md#preview-path-tracing-on-metal-4) before building a glass object.

## Light the scene

1. Open **Project → Scene Settings → Rendering**. Use **Scene-referred (Neutral)** for lit 3D. **Display-referred** works well for 2D artwork.
2. For an independent sky, choose **Content Browser → Import → Import Environment** and select a Radiance HDR panorama. Save the source and settings, then choose **Prepare lighting**. Select **Use as sky** and **Use for lighting**, then **Apply to scene**. Adjust gain and yaw before changing exposure.
3. For room reflections, place a **Reflection Probe** inside the room. Set the projection box around the walls and the influence box inside it. Choose **Bake Static Probe**. Up to two probes can be active. Rebake after changing geometry, materials, lights or sky.
4. Save the scene. To add a softbox or luminous panel, [place a rectangle light](editor-guide.md#light-a-scene-with-a-rectangle).

### Linked daylight

Back up the whole project, including prepared assets, before your first save or probe bake with this build. Older readers reject a saved Daylight block even with linking off. Newly stamped probe descriptors also need the new reader. Keep your previous build to reopen the backup.

1. In a scene-referred scene, choose **Project → Scene Settings → Environment → Source → Linked daylight**. Check **Sun**. A single enabled directional light can be selected automatically. If there is none, click **Create and link sun**.
2. Set **Position** to **Local solar time**. Drag across the curve to preview the sun, shadows, sky lighting and reflections together. **Preview** advances the clock and **Pause** holds it. Choose **Reset** to return to the start time.
3. Click **Use preview** to set the start time from the current view, or edit **Start time** directly. Save the scene. For a fixed direction, switch **Position** to **Manual angles** and adjust **Azimuth** and **Elevation**.

**Edit sun path** in the linked light’s Properties returns to these controls. If the link breaks, open **View → Problems → Choose linked sun**. [Control daylight from C#](scripting.md#linked-daylight).

**Independent HDRI** restores the independent lighting and keeps the daylight settings for later. Applying a panorama from its asset editor also switches to independent lighting. One undo restores the previous assignment and mode. Static probes keep their last bake.

![Scene Settings shows a linked sun at 17:32 local solar time with an elevation of 5.4 degrees.](images/v2/linked-daylight.png)

*Linked daylight at 17:32 local solar time in the Orbit study. The sun is 5.4° above the horizon.*

![Low sunlight catches the copper knot and casts a long shadow from the blue ball.](images/v2/sunset.png)

*Look along the floor as the sun drops. The blue sphere casts a longer shadow and the fluted base catches the last direct light.*

## Adjust quality

In Edit, open **Rendering** on the viewport toolbar. In a narrow viewport, click **Viewport settings → Rendering**. Choose **Raster** and find **Scene quality**. Lower **Render scale** first, then compare **Reconstruction** modes at the same output size with the camera moving. Check the active result. MetalFX availability depends on the Mac. Save the scene to keep quality changes.

| Goal | Start here |
| --- | --- |
| Compare directional shadows or sharp reflections | [Temporary perspective Edit controls](editor-guide.md#compare-shadows-and-reflections) |
| Check the lighting with more samples | [Path traced · Reference](editor-guide.md#preview-path-tracing-on-metal-4) |
| Navigate with denoising | [Interactive MetalFX preview](editor-guide.md#interactive-metalfx-preview) |
| Save a still and its settings | [Render Studio](editor-guide.md#render-studio-on-metal-4) |

**Automatic** selects Metal 4 on compatible Apple Silicon Macs. Check **View → Diagnostics** and the player log for renderer details. For an older project requesting OpenGL or GLSLCompatibility, open a backup copy and use **Project → Project Settings → Rendering → Migrate to Automatic**, then **Save**. Rebuild the player after migration. [Platform requirements](platforms-and-dependencies.md)
