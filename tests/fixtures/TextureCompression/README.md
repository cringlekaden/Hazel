# Authored texture compression

The gallery pairs two KTX2 materials on the left with PNG base-level controls
on the right. The top row shows color and straight alpha. The lower row uses
clearcoat, a shared packed map and an independent normal texture. The small
quads increase minification. The KTX2 sources deliberately change color
in each authored mip, while the PNG controls generate mips from one color.

Start at the root of a [prepared Release checkout](../../../docs/getting-started.md#prepare-the-source-build) on Apple Silicon. Choose a new scratch directory for each run.

```sh
work=$(mktemp -d) &&
  python3 tests/fixtures/TextureCompression/prepare.py \
    --importer bin/Release-macos-arm64/HazelProject/HazelProject \
    --output "$work/TextureCompression" &&
  python3 scripts/hazel.py run Hazelnut --config Release --metal --no-restore \
    --project "$work/TextureCompression/TextureCompression.hproj"
```

Open a Basis material in Hazelnut and expand **Sampling and source preview**
to see the encoding, selected GPU format, authored mip count and payload size.
The runtime logs the representation selected for each uploaded image.

For an editor acceptance pass, use a disposable generated project. Open
`FixtureSources/ClearcoatBasis.gltf` with **Content Browser → Import → Mesh / glTF** and
set the destination to `Imported/LiveBasis`. Open its **Model.hprefab** and
inspect **Imported model > Node 1**, then open the material in `materials/`.
Its BaseColor preview should show ETC1S, 16 × 8 and five authored mips.
Metal selects BC7 on the supported device. Forced RGBA8 provides the runtime decode control.
Set Roughness to 0.38, change BaseColor to
`ColorAlphaBasis/images/0.htex`, and set Wrap S to Clamp to edge. Use the
material panel's **Undo** and **Redo** to verify both states, then save and
reopen the project. Look for the same reference, roughness and wrap mode.
Use **Instantiate prefab** from the import metadata panel to place the
edited instance in the scene. Save the scene and run Nutella from the
selected project or a relocated archive.

## Check the cooked package

For a repeatable package check, use a fresh generated copy before adding a second import.
[Review and export](../../../docs/packaging.md#export-from-hazelnut) with package name
`HazelTextureCompression`. Choose `$work/out` as the output folder, using the full
path from your shell. Resolve any dynamic file choices before exporting.

From the same shell, run the package check to exercise Metal BC and the forced
RGBA8 fallback on the extracted game.

```sh
PYTHONPATH=scripts python3 tests/fixtures/TextureCompression/qualify_package.py \
  "$work/out/HazelTextureCompression-macos-arm64-Release.zip" \
  "$work/evidence"
```

Check the project inventory for cooked textures and geometry. The original glTF
and KTX2 files stay in the authoring project. See [import and reimport](../../../docs/assets.md#images-and-models).
