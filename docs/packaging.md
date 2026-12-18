# Export a game

## Export from Hazelnut

1. Set the startup scene and [application identity](editor-guide.md#set-the-game-identity) in **Project → Project Settings**. Save the work you want to ship.
2. Open **Project → Build Settings** or **Project → Export Game**. Both open the same dockable window. Check the project and Release target. Choose a folder outside the project and a package name starting with a letter or digit. Use letters, digits, underscores and hyphens.
3. Click **Review files**. Opening the window does no build or save. Review uses saved files. Select a row to inspect its source, reason, estimated bytes and destination. **Details** shows the plan ID and input digest. Search by path or reason.
4. Use **Decide** to resolve possible dynamic files. The planner follows authored references from the startup scene, artwork, camera tour and extra roots. It cannot discover arbitrary script loads. For `Scene.LoadScene("Scenes/Level1.hazel")`, include `Assets/Scenes/Level1.hazel` and click **Refresh**. Its prefab, images, audio and other dependencies follow automatically. Choose **Exclude file** for unused candidates. Remove a choice under **Dynamic content** to reconsider it. Folders, links, tool files, source scripts, saves and retired generations cannot be extra roots.
5. Inspect **Changes** and **Excluded**. The first comparison shows what the old broad copy would have carried. Later reviews compare against the last saved selection. **Revert** drops draft choices. **Save selection** writes portable decisions and a review baseline beside the descriptor in `Game.hproj.build.json`. Package location, name and window state stay in your workspace. Reopen and refresh to check for external edits.
6. Click **Export**. For open drafts, **Export Saved Files** preserves your edits and uses disk content. **Save All and Review** returns you to review after saving. Changed inputs require a new review. Existing archives and checksum files block publication. Pick a new name or folder and retry. **Reveal Package** opens the result.

## If tools are missing

Use matching Release products and Python 3.9 or newer on the creator machine. If discovery fails, select the absolute Python executable in **Edit → Editor Preferences**, or install Python 3 and retry Automatic. Players need neither Python nor the creator tools. For an installed editor place **HazelAuthoringTools** beside **Hazelnut.app**. The tools include a player template and private .NET SDK. Check **Edit → Editor Preferences → Developer Tools**, choose **Use Automatic** to clear a stale path and retry. The Console shows the failing operation. Use only projects you trust for script builds.

## Prepare the Mac editor

Build Release Hazelnut, Nutella, ScriptCore and the matching helpers. Run `python3 scripts/hazel.py package --app Hazelnut --output "$out"` and `python3 scripts/hazel.py package-tooling --output "$out"` into a new folder. Check each archive and its checksum. Keep the app read-only. Copy the bundled **Starter2D** project to a writable folder before editing, or use **New Project**. The editor requires the reviewed starter and template sources. Keep local edits in a separate project.

With `package --app all --project "$project"`, the reviewed project supplies the game. Hazelnut always uses Starter2D. The game is published first. If Hazelnut fails, check the reported game archive and checksum and retry the editor separately in an unused folder.

## Preserve player progress

Keep the exact **SaveNamespace** spelling for updates. With a stable, nonempty namespace, moving the app or changing its display name leaves the save location and bundle identifier intact. The Mac identifier hashes the namespace, falling back to ScriptProject or Name when blank. A blank namespace disables persistent project saves. There is no automatic migration.

For an update, compare the two Mac game ZIPs from a prepared checkout. Use the previous game's SHA-256 from your trusted records and the proposed game's verified SHA-256. Use a private scratch folder on the volume you want to test. The comparison creates temporary empty folders and never opens player saves.

```sh
python3 -I -B scripts/macos/review_upgrade.py "$previous_zip" "$previous_sha256" "$proposed_zip" "$proposed_sha256" --scratch "$work"
```

A case-only rename is incompatible even when both spellings reach the same folder. Restore the exact previous **SaveNamespace** in the project, refresh Build Settings, save the review and export again. Going from blank to explicit changes persistence even when the app ID stays the same. A copied tutorial with matching identity can share and overwrite the same progress. Confirm intentional sharing and compatible save formats before treating a match as an update.

Give an independent fork a unique namespace. Keep the required attribution and check redistribution rights separately for the starter, templates, games, fonts, SDK and dependencies.

## Export from source

On Apple Silicon, start in a [prepared checkout](getting-started.md#clone-the-source). This example reviews a disposable Platformer copy. It needs both levels in addition to the menu. Keep the review JSON private and outside the project.

```sh
python3 scripts/hazel.py build --config Release --tests --target Nutella --target HazelProject --target SpriteAssetAudit --target PackageAudit
work=$(mktemp -d)
cp -R examples/Platformer "$work/Game"
project="$work/Game/Platformer.hproj"
review_game() {
  python3 scripts/hazel.py editor-export "$project" --name Platformer --output "$work/out" "$@"
}
review_game --review "$work/legacy.json"
review_game --review "$work/plan.json" --include Assets/Scenes/Level1.hazel --include Assets/Scenes/Level2.hazel
python3 -m json.tool "$work/plan.json" | less
```

Check `blockers`, `excluded`, `removed`, `files` and compiler `inputs`. A completed review can report blockers. Resolve each one before saving. Repeat `--include` or `--exclude` for individual project-relative files. Use `--replace-selection` to start with empty choices. After inspecting this exact plan, repeat its choices to save it.

```sh
plan=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["id"])' "$work/plan.json")
review_game --review "$work/saved.json" --include Assets/Scenes/Level1.hazel --include Assets/Scenes/Level2.hazel --save-selection "$plan"
review_game --plan-id "$plan"
(cd "$work/out" && shasum -a 256 -c Platformer-macos-arm64-Release.zip.sha256)
ditto -x -k "$work/out/Platformer-macos-arm64-Release.zip" "$work/Install"
```

For installed CLI use `python3 /path/to/HazelAuthoringTools/scripts/hazel.py --authoring-cache "$work/cache" editor-export …` with an absolute writable cache. Automation can supply the saved ID. A direct game package also checks the saved selection. Legacy projects without ambiguous files can still export without a settings file. Never preapprove unknown files solely because they are tracked or ignored.

## What travels with the game

The player uses the current cooked dependencies, required attribution, compiled Metal libraries, private runtime, ScriptCore and required game assemblies. Keep project attribution in standard files such as `LICENSE`, `NOTICE.txt` and `Credits.txt`. A project README is excluded. Inspect all notices and redistribution rights. The offline script build accepts the Hazel .NET 10 recipe, `Scripts/Source/**/*.cs` and project-owned sibling DLL references. Custom build steps and outside inputs require migration. Compiler sources, local review details and settings stay behind.

The plan identifies selected bytes, tool identities and named producers. Generated rows use template sizes or zero for pending outputs. The estimate excludes growth during compilation and signing. Final `build.json` records the plan ID. `SHA256SUMS` covers the other signed files, and the adjacent checksum covers the ZIP. Verification checks exact membership, modes, sizes, hashes and the extracted signature before publication. Repeatable selection does not guarantee identical ZIP bytes.

Use Apple Silicon with macOS 27+ and Metal 4. Open **Nutella.app** in the extracted folder, test all scripted transitions, quit and reopen to check progress. Players need no SDK. Keep the game together. Local Mac builds use ad-hoc signatures. Public download trust requires separate signing and notarization.
