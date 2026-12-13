# Sponza

[![The arcade at sunset](../../docs/images/Sponza-Evening.png)](../../docs/images/Sponza-Evening.png)

Explore the sunlit atrium, follow the upper gallery and inspect the exhibits in each arcade. **Esc** opens the gallery. **Space** starts or stops a looping camera move. **L** changes the light without moving the camera. Loading a different lighting state pauses playback for several seconds.

[Day](../../docs/images/Sponza-Day.png) · [Evening](../../docs/images/Sponza-Evening.png) · [Night](../../docs/images/Sponza-Night.png) · [Glass and upholstery](../../docs/images/Sponza-Lamp.png) · [Flight helmet](../../docs/images/Sponza-Helmet.png) · [Car paint](../../docs/images/Sponza-Toy.png) · [Credits and terms](NOTICE.md)

## Prepare locally

Use a [Release source build](../../docs/getting-started.md#clone-the-source) on Apple Silicon with Metal 4. Allow 40 GB of free working space in addition to the downloads. The prepared project uses about 13 GB. Loading a lighting state takes several seconds and frame rates can be low.

1. Read the [credits and terms](NOTICE.md). Download **Sponza Base Scene** and **Colorful Curtains** from the [Intel Sample Library](https://www.intel.com/content/www/us/en/developer/topic-technology/graphics-research/samples.html). Extract each glTF folder with its original files under `~/Downloads/Sponza`.
2. From the checkout root, run the following commands. Use Python 3.15 for the optional preparation environment. Keep the output in a new folder outside the checkout.

```sh
python3 scripts/hazel.py build --config Release --tests --target HazelProject --target MetalRenderer2DQuadSmoke --target Nutella
python3.15 -m venv build/sponza-tools
build/sponza-tools/bin/python -m pip install numpy==2.5.5 PyYAML==6.0.4
build/sponza-tools/bin/python examples/Sponza/build.py "$HOME/Downloads/Sponza" "$HOME/Hazel-Sponza"
python3 scripts/hazel.py run Nutella --config Release --metal --project "$HOME/Hazel-Sponza/Sponza.hproj"
```

The [recipe](build.py) checks SHA-256 for Intel’s documents, buffers and images, then downloads and verifies the [exhibits, skies and Basis encoder](recipe/sources.json). It imports 40 model groups, verifies [full-resolution texture mips](textures.json), prepares the three skies and bakes six local reflections. Cached inputs stay in `build/sponza-inputs`. If a checksum fails, keep the reported file for comparison and retry with the correct originals or a new `--cache` directory.

## Explore

| Input | Action |
| --- | --- |
| W A S D, Q / E | Fly, descend / rise |
| Right drag or arrows | Look around |
| Left Shift / Left Ctrl | Fast / precise movement |
| 1–8 or V | Go to a view or cycle through views |
| L | Cycle Day → Evening → Night |
| Space | Start the courtyard tour from the entrance or return to free flight |
| Esc | Open the gallery or go back. Use arrows and Enter or click. Controls, Rendering, Reset all and Quit are in the gallery. |

Rendering settings persist in the project save slot. Reset all returns to Day, view 1 and the authored settings. The default requests 67% scale, MetalFX Temporal, 1× opaque sampling, directional shadows, occlusion, screen reflections and bloom. Performance uses 60% with those four effects off. Balanced uses 80% with screen reflections off. Quality uses 100% with all four enabled. All three start at 1×, retain the selected reconstruction and keep the same meshes, local lights, spot shadows and texture mips.

Select 50, 60, 67, 80 or 100%, basic, native TAA, MetalFX spatial or temporal and 1×, 2× or 4× opaque sampling. Spatial reconstruction disables MSAA. The Metal menu shows requests. Check the player log for active reconstruction and any fallback. Apple OpenGL 4.1 uses basic scaling, 1×, no temporal resolve and no XeGTAO. BC7 requires device support. Apple GL used the RGBA8 chain. Software GL and Metal have separate capability limits.

## Reference views

Use **Reset all**, choose the lighting with **L** and press a number. Wait for the image to settle. The screenshots are Nutella Metal captures on Apple M4.

| Key and marker | Position in metres | Rotation XYZ in radians | Comparison |
| --- | --- | --- | --- |
| 1 Atrium | −8.86, 1.53, −0.66 | 0.23, −1.66, 0 | All three lights, curtain folds and floor shadows |
| 2 Upper gallery | 9.25, 7.15, 1.95 | −0.18, 1.38, 0 | Day, balustrade and arches |
| 3 Lower corridor | −9.7, 1.57, −4.72 | 0.055, −1.55, 0 | Day, stone, fine relief and hanging lamps |
| 4 Stone floor | −6.5, 0.36, 1.32 | 0.05, −1.39, 0 | Day, grazing reflection and occlusion |
| 5 Silk and glass | −5.48, 1.51, 2.99 | −0.21, 2.89, 0 | Evening, thin film and chair sheen |
| 6 Flight helmet | 6.56, 1.62, −3.37 | −0.11, 0.31, 0 | Day, leather, metal and lenses |
| 7 Motor study | 6.97, 1.52, 1.21 | −0.46, 0.56, 0 | Night, clearcoat, glass and fabric |
| 8 Lanterns | 8.4, 2.3, −1.12 | 0.16, 1.67, 0 | Night, local lights and emissive bloom |

All views use the physical perspective projection, 20 mm on 36×24 mm, near/far 0.045/95 m, f/4, 1/64 s, ISO 100, EV100 10. The scenes share asset references and marker poses. Each has its own sun or moon, 29 points, three shadowed exhibit spots, prepared global environment and two box-projected local reflections. Exposure, bloom, color grade, flare and vignette are authored per scene.

| Scene | Exposure stops | Global gain / yaw | Local captures |
| --- | --- | --- | --- |
| Day | +0.32 | 1.14 / 0.53 | DayCourt, DayArcade |
| Evening | +0.65 | 0.65 / 1.60 | EveningCourt, EveningArcade |
| Night | +0.45 | 0.39 / 2.10 | NightCourt, NightArcade |
