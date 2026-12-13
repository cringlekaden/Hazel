# Sponza credits

The scene, baked reflections and Hazel screenshots incorporate the assets below.
The original models and their adaptations retain their respective licenses. No affiliation
or endorsement is implied. Redistribute these notices with the project and player.

## Palace and curtains

[Frank Meinl and Anton Kaplanyan, Intel Sample Library, 2022](https://www.intel.com/content/www/us/en/developer/topic-technology/graphics-research/samples.html).
Sponza Base Scene and Colorful Curtains from Intel. Add-on crew
Katica Putica, Cristiano Siqueira, Timothy Heath, Justin Prazen, Sebastian Herholz,
Bruce Cherniak and Anton Kaplanyan. Reference photos by Katica Putica, Princino.photo,
Dubrovnik, Croatia. See [Intel's bundled notice and complete license](NOTICE-Intel.txt).

Intel's catalog identifies these downloads as Creative Commons Attribution. Both selected
packages contain the same [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/legalcode)
grant, including sharing and adaptation with attribution, change disclosure and no
additional restrictions. Their introductory text also describes limited commercial
uses. The documentation shows non-commercial research renders with attribution. This project distributes no Intel model, texture, cooked asset, probe data or game archive. Check the supplied terms before reusing or distributing any content.

| Original input | SHA-256 of glTF document |
| --- | --- |
| NewSponza_Main_glTF_003.gltf | e04c4c540c74bdddcbd3f590a85c14119bfd5839702246a23b3a737c0cce2400 |
| NewSponza_Curtains_glTF.gltf | b56968aeb691970b63027ae3ffbb0d77f1d736e7bdace5c70be106d6dcfbb516 |

Hall and Silk group primitives by material, bake node transforms, repair unusable
tangent frames and exclude faces under Hazel's precision threshold. No mesh
simplification or texture downsampling. Original 4096² maps are compressed as UASTC
KTX2 with mips, with linear data and sRGB color declared separately. Compression is
lossy. Hazel cooks RGBA8 and BC7. Adjusted floor roughness, lamp color and glazing,
and decal metalness. Replaced the source cameras and punctual lights with native
Hazel staging. Capture assets use the lighting of their named scene.

## Exhibits

All five Khronos glTF inputs use [glTF Sample Assets revision e124e8d8](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models).
Links below identify the model-specific rights holders and license records.
Models are imported, cooked, scaled, lit and arranged in Hazel. Normalized redundant
relative URI prefixes on the chair and removed the car's camera declarations.
The licenses exclude logos and associated trademarks.

| Asset | Author and terms |
| --- | --- |
| [Anisotropy Barn Lamp](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/AnisotropyBarnLamp/metadata.json) | Eric Chadwick, copyright 2023 Wayfair, LLC, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| [Iridescence Lamp](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/IridescenceLamp/metadata.json) | Eric Chadwick, Wayfair, LLC 2022, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| [Sheen Chair](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SheenChair/metadata.json) | Eric Chadwick, Wayfair, LLC 2020, [CC0](https://creativecommons.org/publicdomain/zero/1.0/) |
| [Toy Car](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/ToyCar/metadata.json) | Guido Odendahl, extensions and scene composition by Eric Chadwick, 2020, [CC0](https://creativecommons.org/publicdomain/zero/1.0/) |
| [Flight Helmet](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/FlightHelmet/metadata.json) | Public, Maya conversion by Gary Hsu, 2018, [CC0](https://creativecommons.org/publicdomain/zero/1.0/) |

[Poly Haven CC0](https://polyhaven.com/license), assets.
[Round Wooden Table 01](https://polyhaven.com/a/round_wooden_table_01) by Ulan Cabanilla,
2K glTF, scaled for the exhibits. Greg Zaal's 2K Radiance environments
[Kloofendal 48d Partly Cloudy](https://polyhaven.com/a/kloofendal_48d_partly_cloudy),
[Dikhololo Sunset](https://polyhaven.com/a/dikhololo_sunset) and
[Rogland Clear Night](https://polyhaven.com/a/rogland_clear_night) use linear Rec.709/D65.
Removed Photoshop header placeholders where present. Scanlines are unchanged.
