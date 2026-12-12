# Hazelnut material authoring fixture

This is the saved texture-closure Gallery from the local EditorRetest
checkpoint. The scene, quad, color/packing/normal textures and glTF files are
Hazel's synthetic test content. The fixture preserves the imported manifests,
cooked resources and accepted authoring edits. Copy the entire folder to a
writable scratch location before making edits.

## Close and reopen

1. Launch Hazelnut with a fresh profile and use **File > Open Project…** to
   open the copy's `TextureCompression.hproj`. It starts in `Gallery.hazel`.
2. Select **Saved LiveBasis edit** in **Scene Hierarchy**. In **Properties >
   Mesh Renderer > Surface 1**, click **Edit Material**. The slot inherits
   **ClearcoatBasis**. Check Roughness **0.38**, Base color
   `ColorAlphaBasis/images/0.htex`, and **Sampling and source preview >
   Wrap S > Clamp to edge**.
3. Click the material title bar's **×**. Select another entity and return
   to **Saved LiveBasis edit**. Repeat the open/close twice. Close with a
   changed roughness, choose **Cancel**, and verify that the draft and material
   keyboard focus return. Undo the draft and close the clean panel.
4. Reopen **ClearcoatBasis**, quit normally and launch again with the same
   profile. Check the restored scene, selected entity, active material tab and
   saved material values. Select **Reveal in Assets** to locate
   `Imported/LiveBasis/materials/21265d1b04b81b51.hmat`.
5. Create a scratch **PBR** project. Search **Content Browser** for the
   starter's `Neutral.henv`, open it and close it using its title-bar **×**.
   Reopen it twice and check that Scene Hierarchy responds after each close.

## First-use authoring and export

1. From Content Browser, use **Import… > Mesh / glTF…** to select
   `FixtureSources/ClearcoatBasis.gltf` and import it to a new folder such as
   `Imported/OwnerRetest`. Use Console from the status strip to inspect
   import progress.
2. On **Saved LiveBasis edit > Surface 1**, use **Replace > Choose material…** and search
   for **ClearcoatBasis**. Use the disambiguating path to select the new
   material. Open it with **Edit Material**. Set Roughness to **0.38**, choose
   `ColorAlphaBasis/images/0.htex` for Base color and set Wrap S to **Clamp to
   edge**. Undo and redo one drag. Save the material, click the Viewport and
   save the scene. Use **None** to return to the inherited material if desired.
3. Quit and relaunch. Verify that the saved assignment and reopened material
   values match. Open **Project > Export Game…**, choose an absolute output
   folder and a package name, and click **Export Release Game**. Inspect its
   Console operation and run Nutella from the extracted archive.
4. Repeat with the matching authoring tools absent, then installed. On a profile
   with a stale SDK override, choose **Edit > Editor Preferences… > Developer
   Tools > Use Automatic > Apply and Save**, then retry export.

Record OS, backend, input device, scale and outcome for each pass. Keep the
physical owner verdict separate from automated editor smoke results.

### Gallery Phase 1 visual assignment

The root-level material `Assets/Gallery Amber.hmat` is a warm orange dielectric with roughness 0.65. In a disposable project copy select its orange sphere in Surface 1 → Replace. Edit Material, set roughness to 0.22, Undo to 0.65 and Redo to 0.22. Cancel a dirty close, save Material, focus the viewport and save the scene. Relaunch and check Entity Override, the same amber sphere and 0.22. Restore inheritance and save the scene. The slot must resolve to the original ClearcoatBasis, roughness 0.38, with the color map and wrap mode specified above.
