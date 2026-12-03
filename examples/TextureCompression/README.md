# Authored texture compression

The gallery pairs two KTX2 materials on the left with PNG base-level controls
on the right. The top row shows color and straight alpha. The lower row uses
clearcoat, a shared packed map and an independent normal texture. The small
quads increase minification. The KTX2 sources deliberately change color
in each authored mip, while the PNG controls generate mips from one color.

From the Hazel root on Apple Silicon, with the normal Release prerequisites
available:

```sh
python3 scripts/hazel.py build --config Release --target Hazelnut --target Nutella \
  --target HazelProject --target SpriteAssetAudit
python3 examples/TextureCompression/prepare.py \
  --importer bin/Release-macos-arm64/HazelProject/HazelProject \
  --output build/TextureCompression
bin/Release-macos-arm64/Hazelnut/Hazelnut --metal --no-restore \
  --project "$PWD/build/TextureCompression/TextureCompression.hproj"
python3 scripts/hazel.py package --app Nutella --name HazelTextureCompression \
  --project "$PWD/build/TextureCompression/TextureCompression.hproj" \
  --output build/TextureCompressionPackage
PYTHONPATH=scripts python3 examples/TextureCompression/qualify_package.py \
  build/TextureCompressionPackage/HazelTextureCompression-macos-arm64-Release.zip \
  build/TextureCompressionPackage/evidence
```

Open a Basis material in Hazelnut and expand **Sampling and source preview**
to see the encoding, selected GPU format, authored mip count and payload size.
The runtime logs the representation selected for each uploaded image.

For an editor acceptance pass, use a disposable generated project. Open
`FixtureSources/ClearcoatBasis.gltf` with **Content Browser > Import glTF** and
set the destination to `Imported/LiveBasis`. Open its **Model.hprefab** and
inspect **Imported model > Node 1**, then open the material in `materials/`.
Its BaseColor preview should show ETC1S, 16 × 8 and five authored mips.
Metal selects BC7 on the supported device. Apple OpenGL selects RGBA8.
Set Roughness to 0.38, change BaseColor to
`ColorAlphaBasis/images/0.htex`, and set Wrap S to Clamp to edge. Use the
material panel's **Undo** and **Redo** to verify both states, then save and
reopen the project. Look for the same reference, roughness and wrap mode.
Use **Instantiate prefab** from the import metadata panel to place the
edited instance in the scene. Save the scene and run Nutella from the
selected project or a relocated archive.

Extract the archive and open `Nutella.app`, or launch its executable with
`--metal` or `--opengl`. Start it with `HAZEL_FORCE_RGBA8_TEXTURES=1` to
compare Metal fallback against BC7. The packaged project has only cooked
assets. The [texture pipeline record](../../docs/design/production-texture-pipeline.md)
details platform qualification and migration.
