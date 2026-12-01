# Pavilion asset credits

Downloaded November 27, 2026. The [download manifest](Assets/Pavilion/asset-downloads.json)
records exact URLs and SHA-256 digests for the original files. All the third-party
inputs below are under [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode).
CC0 permits redistribution and modification without mandatory attribution.
The credits here identify the original authors and distinguish the adaptations.

| Asset and creator | Local destination and changes |
| --- | --- |
| [Flight Helmet](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/FlightHelmet), Public, Gary Hsu (conversion from Maya) | Ultra and High use `Assets/Pavilion/FlightHelmetOriginal`, which embeds the original geometry and 15 original PNGs in a GLB and preserves the source materials. The diagnostic and stress projects use the original Hazel preview in `Assets/Pavilion/FlightHelmet`, with 1K textures and opaque bronze lenses. Both use the original geometry at metre scale. |
| [Dikhololo Sunset](https://polyhaven.com/a/dikhololo_sunset), Greg Zaal | `Assets/Pavilion/Sunset.{hdr,henv}` and the manifest-selected generation under `Assets/Pavilion/Sunset.henv.prepared`. Original 2048×1024 RGBE scanlines, with a unit gamma line and an all-zero Photoshop primaries placeholder removed from the header. The descriptor explicitly declares linear Rec.709/D65. |
| [Marble 01](https://polyhaven.com/a/marble_01), Rob Tuytel | `Assets/Pavilion/Surfaces/marble_01-*.jpg`. Original 1K color, ARM and +Y normals. The production floor and stress floor use different roughness factors with the same maps. |
| [Concrete Floor 02](https://polyhaven.com/a/concrete_floor_02), Rob Tuytel | `Assets/Pavilion/Surfaces/concrete_floor_02-*.jpg`. Original 1K color, ARM and +Y normals. Approximately 2 m repeats in the courtyard. |
| [Concrete Wall 007](https://polyhaven.com/a/concrete_wall_007), Charlotte Baglioni, Dario Barresi and Rico Cilliers | `Assets/Pavilion/Surfaces/concrete_wall_007-*.jpg`. Original 1K color, ARM and +Y normals. Low normal amplitude for the board surfaces. |
| [Wood Table 001](https://polyhaven.com/a/wood_table_001), Dimitrios Savva and Rico Cilliers | Reuses the studio gallery's `Assets/Materials/wood_table_001` images with a warmer factor for the oak. The original download records are in [PolyHaven-original-downloads.json](Assets/Materials/PolyHaven-original-downloads.json). |

Poly Haven's [license statement](https://polyhaven.com/license) covers the listed
HDRI and material inputs. Hazel's original geometry, graphics, optical dust,
Night Flight LUT, scene and authoring recipes use the repository's Apache-2.0
license. The authoring script rasterizes signage with the checkout's packaged
Open Sans fonts under their [bundled license](../../Hazel/Resources/fonts/opensans/LICENSE.txt).
Static reflection captures contain rendered views of these same assets.
The beveled rings, exhibition diffuser, cove geometry and cinematic dirt
mask are original Hazel assets under Apache-2.0.

## Materials Annex

- Clear Coat Car Paint and Clearcoat Wicker are by Eric Chadwick under CC0 1.0.
  Both GLBs are unchanged sources pinned to Khronos glTF Sample Assets
  `4995a638c96dbc94376d3d6164e70fee3ac7f7a2`. Their native prebakes preserve
  the source texture channels and dimensions. The checked-in import manifests
  track the source hashes and cooked assets.
  [Clear Coat Car Paint](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/ClearCoatCarPaint) ·
  [Clearcoat Wicker](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/ClearcoatWicker) ·
  [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/)
- The airfoil coupons, pedestals and walls were made for Hazel and are covered
  by the repository license. The airfoils use the imported car paint and a
  native variant with the clearcoat removed. The gallery uses the existing
  Studio Small 09 HDRI by Sergej Majboroda under CC0 1.0.
  [Repository license](../../LICENSE) ·
  [Studio Small 09](https://polyhaven.com/a/studio_small_09)
- The Clearcoat Diagnostic uses ClearCoatTest, © 2020 Analytical Graphics,
  Inc., model and textures by Ed Mackey, under CC BY 4.0. The diagnostic
  changes `Partial_Coating` from blend to mask with cutoff 0.5 and makes
  `KHR_materials_clearcoat` required. The binary payload, coat factors,
  textures, samplers and geometry come from the pinned Khronos original.
  [ClearCoatTest source and credits](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/ClearCoatTest) ·
  [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
- The Transmission Diagnostic uses Transmission Test by Adobe, © 2020
  Public under CC0 1.0. The checked-in GLB requires
  `KHR_materials_transmission` and omits XMP metadata and the authored
  camera. Its materials, samplers, geometry and BIN payload are preserved.
  The native scene supplies its own camera and environment.
  [Transmission Test source and credits](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/TransmissionTest)
- The volume diagnostics use the original Attenuation Test and Transmission
  Roughness Test GLBs, © 2021 Analytical Graphics, Inc., by Ed Mackey under
  CC BY 4.0. The native scenes supply the cameras and environment.
  [Attenuation Test](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/AttenuationTest)
  [Transmission Roughness Test](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/TransmissionRoughnessTest)
  [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
- The Alpha Coverage Diagnostic uses the unchanged ClearCoatTest GLB,
  including its original blended coating swatch. It carries the same
  CC BY 4.0 credits as the Clearcoat Diagnostic.
  [ClearCoatTest source and credits](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/ClearCoatTest)
- The Dispersion Diagnostic uses the unchanged Dispersion Test GLB, © 2023
  AGI, by Ed Mackey under CC BY 4.0.
  [Dispersion Test source and credits](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/4995a638c96dbc94376d3d6164e70fee3ac7f7a2/Models/DispersionTest)

- The Barn Lamp is by Eric Chadwick, © 2023 Wayfair, LLC, under
  CC BY 4.0. The source GLB is unchanged. The native project cooks the
  original material and texture payloads and adds a strength-zero material
  override for the comparison. [Barn Lamp source and credits](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/AnisotropyBarnLamp)
- Anisotropy Rotation Test and Anisotropy Disc Test are included as
  original Khronos GLBs. The native scenes supply the cameras and lighting.
  [Rotation Test source and credits](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/AnisotropyRotationTest)
  [Disc Test source and credits](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/AnisotropyDiscTest)

## Automotive Gallery and east wing

- **Car Concept** began with Unity Fan's public-domain vehicle. Eric Chadwick
  adapted the glTF for Darmstadt Graphics Group GmbH in 2024 under CC BY 4.0.
  Hazel redistributes the Carmine configuration with the excluded Khronos
  and 3D Commerce marks removed from badge and tire sidewall images.
  [Pinned source and attribution](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/CarConcept)
- **Glass Vase with Flowers** is by Eric Chadwick (vase) and Rico Cilliers
  (flowers), redistributed under CC0. The exhibit places the source volume
  glass and its flowers. The import also retains the source alpha-blend
  comparison. [Pinned source and attribution](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/GlassVaseFlowers)
- **Diffuse Transmission Teacup** is based on Poly Haven's Tea Set 01,
  edited by Eric Chadwick and redistributed under CC0. The source porcelain
  uses diffuse transmission. Hazel also authors an opaque material assignment
  on the same cup and saucer.
  [Pinned source and attribution](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/DiffuseTransmissionTeacup)
- The architecture, exhibition lighting and camera route are Hazel-authored.
  Barn Lamp and Clearcoat Wicker reuse the imported Materials Annex assets.

The [asset audit](../../docs/design/evidence/Exhibitions_v1/assets.json)
records source and imported hashes, triangle counts, extension declarations,
texture dimensions, and independent source-to-cooked decode checks.

## Velvet and thin-film exhibits

**Sheen Chair**, Eric Chadwick for Wayfair, LLC (2020). Creative Commons Zero
1.0 Universal for the model assets. Original metadata and license documentation
are CC BY 4.0. The Pavilion distributes the default Mango/Brown assignment with
the trademark label and alternate variants removed.
[Source and license](Assets/Exhibitions/SheenChair/LICENSE.md)

**Iridescence Lamp**, Eric Chadwick for Wayfair, LLC (2022). Creative Commons
Attribution 4.0 International. The Pavilion imports the original geometry,
materials and images. Exhibit placement and lighting are Hazel-authored.
[Source and license](Assets/Exhibitions/IridescenceLamp/LICENSE.md)
