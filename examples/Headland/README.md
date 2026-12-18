# Headland Observatory

The arcade faces the morning sun. Start in its shade, watch the stripe of light cross the limestone, then switch to the armillary sphere. The second scene replaces the architecture with measured surfaces. Both use the engine's Linked daylight mode. No scripts, texture downloads or offline sky bake are required.

This is an experimental Alpha v2 example. Use matching Hazelnut, Nutella, ScriptCore and produced shader stages. Native macOS arm64 Metal 4 is the exercised configuration.

## Make a project

From the checkout root, choose a **new** destination with room for a project. The generator needs Python 3 and the existing native material, Neutral and BRDF templates.

```sh
python3 -B examples/Headland/generate.py "$HOME/Headland-review"
```

The destination must not exist. Open the resulting **Headland.hproj** in Hazelnut. Open **Scenes/Meridian.hazel**, inspect **Arcade** and use **Scene Settings → Environment**. **Scenes/Court.hazel** opens the calibration court. Copy the whole project directory to move it. Regenerate in a separate directory to preserve edits.

## Author another sky

1. Use a scene-referred project. Choose **Linked daylight** under **Source**. Select the one enabled directional light by name and ID. With none enabled, choose **Create and link sun**.
2. Drag **Start time** for a saved solar time. Choose **First light** for a rising sun at +5°, **Solar noon** for 12:00, **Evening** for a falling sun at +5° or **Twilight** for a falling sun at −2°. Each selection is one undo step. A disabled event has no crossing at this latitude and date. A sun that just touches the target does not cross it. **Preview** advances the clock temporarily. **Pause** holds the preview, **Use preview** records that time as the new start and **Reset** returns to the authored time. The temporary clock does not dirty the scene. A start-time drag is one undo action.
3. **Run in Play** starts the runtime clock. Speed is solar minutes per real second, from −240 to 240. Stop returns to the edit scene. Scripts may override time, pause, speed or haze in the running instance using [Scene](../../docs/scripting.md#linked-daylight).
4. **Location** adjusts latitude, season and north. Meridian uses 36° north, day 81 and a north offset of −84°. Solar noon is 12:00. The day of year stays fixed through midnight. The seasonal declination is approximate. There is no dependence on the computer clock, time zone or date. At high latitudes the sun may stay above or below the horizon all day.
5. Use **Manual angles** for a held direction. Azimuth is clockwise from north before the north offset. The local frame has +Y up, −Z north and +X east at zero offset. One unit is one metre. The local atmosphere assumes a 2 m observer above the ground datum across all views.
6. **Haze** scales aerosols from 0.25× to 3×. **Distance haze** adds a separate primary-view atmospheric segment to surfaces up to 12 km. It is approximate for transparent and reflected views. There is no moon or starlight. A fixed exposure will look dark after sunset.

**Lighting sources** shows direction, incident linear RGB, active generation and exposure. When the linked entity is missing or disabled, or several directional lights are enabled, open **Problems → Choose linked sun**. Enable the intended light, disable competitors or explicitly select its replacement. Names and order never choose the sun. A parent rotation does not change its linked world direction. **Independent HDRI** restores authored lamp and environment settings. Check for duplicated light if a bright sun is already present in a panorama.

Local reflection probes keep their baked pixels. Check the source in the probe inspector and choose **Bake Static Probe** deliberately after a lighting change. No probe is placed in either example. Reference stills hold their accepted lighting while the editor clock moves. Expect noise on indirect highlights.

## Review controls

The optional `--daylight-review` argument opens a linked scene at its primary camera and Environment settings in Hazelnut. In Nutella it enables the keys below for scenes without a camera tour. Omit it for normal game input.

| Key | Nutella action |
| --- | --- |
| Space | Play or pause the solar clock |
| [ or ] | Hold to scrub backward or forward, then stay paused |
| 1 to 5 | Fixed Headland comparison bookmarks at 06:25:12, 12:00:00, 17:37:12, 18:09:36 and 18:25:48 |
| J, minus, equals | Reverse direction, halve speed, double speed |
| H | Cycle aerosol amounts |
| B | Toggle automatic exposure with 0.25 stops of compensation and light bloom, then restore the previous response |
| R | Restore the authored clock and haze |
| V | Cycle cameras |
| I | Toggle inspection. Hold the right mouse button with WASD and Q/E to fly. Escape releases the pointer |
| Tab | Show or hide the review readout |

The comparison keys recall the same local hours in every season. For a specific solar elevation use the editor presets. Meridian starts paused at 06:25:12 with +1.52 stops. Court uses manual angles. The clock keys apply to solar time only. The camera override is available in raster review. Keep exposure fixed when comparing lighting.

## The calibration court

Meter looks from (0, 4.3, 8.1) toward the floor. Post looks straight down from (1.4, 9, 0.3). The top of the 25 × 22 m floor is y = 0. The level 0.99 m cards at z = 0.6 are linear 2.4%, 18% and 82% diffuse reflectance from left to right with zero specular factor. Use scene-linear values for measurements. Display codes include the camera transform.

The 2 m post is centred at (1.4, 0, 0.3), radius 0.054 m. Its sun is at azimuth 124°, elevation 35°. The shadow points along (−sin 124°, 0, cos 124°) and its centre travels 2 / tan 35° ≈ 2.856 m on the plane. Account for the post radius when measuring its edge. The grey floor extends into the shelter. A 6 m marker stands at z = −42. The larger chrome ball has roughness 0.065. The seven smaller metal balls progress through 0.045, 0.16, 0.30, 0.45, 0.64, 0.82 and 1.00. Court uses zero exposure compensation, no AO and no distance haze.

## Source and license

The generator creates the architecture, landscape, sea normal field, instrument, trees, calibration geometry, procedural surface maps and scenes locally. The sea is a fixed mesh with a capillary normal field and 0.40 roughness. A broader water reflection limits noise in indirect sunlight. Stone and brushed finishes use generated textures. The native material schema, the constant linear 0.25 Neutral diagnostic and the prepared BRDF table come from Hazel templates. The generated kit includes its notice and the repository's Apache 2.0 license. No third-party scene or photograph is included.
