# Export a game

## Export from Hazelnut

1. Set the startup scene and [application identity](editor-guide.md#set-the-game-identity) in **Project → Project Settings**. Set a unique **Save namespace** under **General** for persistent progress. Save project settings, the scene and the assets you changed. Save edited C# files in your external editor.
2. Open **Project → Build Settings** or **Project → Export Game**. Both open the same dockable window. Check the project and Release target. Choose a folder outside the project and a package name starting with a letter or digit. Use letters, digits, underscores and hyphens.
3. Click **Review files**. Opening the window does no build or save. Review uses saved files. Select a row to inspect its source, reason, estimated bytes and destination. **Details** shows the plan ID and input digest. Search by path or reason.
4. Use **Decide** to resolve possible dynamic files. The planner follows authored references from the startup scene, artwork, camera tour and extra roots. It cannot discover arbitrary script loads. In Platformer, select `Assets/Scenes/Level1.hazel` and choose **Include file**. Repeat for `Assets/Scenes/Level2.hazel` because the game calls `Scene.LoadScene("Scenes/Level2.hazel")`. Click **Refresh** and check that both scenes and their dependencies appear. Choose **Exclude file** for unused candidates. Remove a choice under **Dynamic content** to reconsider it. Folders, links, tool files, source scripts, saves and retired generations cannot be extra roots.
5. Inspect **Changes** and **Excluded**. The first comparison shows what the old broad copy would have carried. Later reviews compare against the last saved selection. **Revert** drops draft choices. **Save selection** writes portable decisions and a review baseline beside the descriptor. For `Game.hproj` the file is `Game.hproj.build.json`. Package location, name and window state stay in your workspace. Reopen and refresh to check for external edits.
6. Click **Export**. Export rebuilds assigned scripts from saved C# source in a temporary copy. For a binary-only project it checks the supplied game module and its dependencies. For open drafts, **Export Saved Files** preserves your edits and uses disk content. **Save All and Review** returns you to review after saving. Changed inputs require a new review. Existing archives and checksum files block publication. Pick a new name or folder and retry. **Reveal Package** locates the archive. [Verify and move the game](#verify-and-move-the-game).

## If tools are missing

Creators need matching Release products and Python 3.9 or newer. For an installed editor, place **HazelAuthoringTools** beside **Hazelnut.app**. The tools include a player template and a private .NET SDK. Players need neither Python nor the creator tools.

If discovery fails, open **Edit → Editor Preferences → Tools → Machine overrides**. **Use Automatic** clears both custom paths. To keep one override, edit the other field directly. Use absolute paths for **Build tools folder** and **Python executable**. Click **Save** and retry the operation. Check **View → Console** for details. Build scripts only for projects you trust.

## Prepare the Mac editor

Start with the [Release source build](getting-started.md#prepare-the-source-build), including Hazelnut, Nutella, ScriptCore and the matching helpers. Keep the checkout’s Starter2D project and templates pristine. Use a new folder for each pair of archives.

The first command group builds both archives. For each ZIP it compares the SHA-256 and file name with the matching `.zip.sha256` sidecar. Only after both checks succeed does it extract the packages with `ditto`, which preserves executable permissions.

```sh
verify_hazel_zip() {
  test -s "$1" && test -s "$1.sha256" &&
    shasum -a 256 "$1" | cmp - "$1.sha256" &&
    printf '%s OK\n' "$1"
}

editor=Hazelnut-macos-arm64-Release
tools=HazelAuthoringTools-v1-macos-arm64-Release
out=$(mktemp -d) &&
  python3 scripts/hazel.py package --app Hazelnut --output "$out" &&
  python3 scripts/hazel.py package-tooling --output "$out" &&
  (cd "$out" && verify_hazel_zip "$editor.zip" && verify_hazel_zip "$tools.zip") &&
  ditto -x -k "$out/$editor.zip" "$out/unpacked" &&
  ditto -x -k "$out/$tools.zip" "$out/unpacked" &&
  mv "$out/unpacked/$tools/HazelAuthoringTools" "$out/unpacked/$editor/" &&
  printf 'Ready in %s\n' "$out/unpacked/$editor"
```

Check for **OK** on both archives and the final **Ready** path. If any line fails or output is missing, stop, correct the cause and repeat the group with a fresh folder.

Move the whole `Hazelnut-macos-arm64-Release` folder to your chosen location. Keep **HazelAuthoringTools** next to **Hazelnut.app**. The `v1` in the tools filename identifies the tools format. Match both packages to the same build. Keep the application bundle intact and use **File → New Project** to create a writable project elsewhere.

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

On Apple Silicon, start in a [prepared checkout](getting-started.md#prepare-the-source-build). This example reviews a disposable Platformer copy. It uses the Release player, Metal shader tools, HazelProject, SpriteAssetAudit, PackageAudit and ScriptCore from the full build. The game needs both levels in addition to the menu. Keep the review JSON private and outside the project.

Use the following groups in order in the same shell. Stop at any failed command. The first review clears previous choices in memory so you can see why a fresh export is blocked.

```sh
review_game() {
  python3 scripts/hazel.py editor-export "$project" --name Platformer --output "$work/out" "$@"
}
work=$(mktemp -d) &&
  cp -R examples/Platformer "$work/Game" &&
  project="$work/Game/Platformer.hproj" &&
  review_game --review "$work/legacy.json" --replace-selection
```

A successful review writes JSON even when export is blocked. For this first review, expect **Blocked: Choose Include or Exclude** for possible dynamic files. Check `legacy.json`. Stop if the report is missing, the plan ID is empty or a different blocker appears. Resolve the reported problem first.

```sh
review_game --review "$work/plan.json" --replace-selection \
  --include Assets/Scenes/Level1.hazel --include Assets/Scenes/Level2.hazel &&
  python3 -m json.tool "$work/plan.json" > "$work/plan.txt" &&
  less "$work/plan.txt"
```

Check `blockers`, `excluded`, `removed`, `files` and compiler `inputs`. Both levels must be included and `blockers` must be empty. Repeat `--include` or `--exclude` for individual project-relative files when adapting this to your own game. After inspecting this exact plan, repeat its choices to save it. Reopen the saved selection, then export against the same ID.

```sh
plan=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["id"])' "$work/plan.json") &&
  test -n "$plan" &&
  review_game --review "$work/saved.json" --replace-selection \
    --include Assets/Scenes/Level1.hazel --include Assets/Scenes/Level2.hazel --save-selection "$plan" &&
  review_game --review "$work/reopened.json" &&
  review_game --plan-id "$plan" &&
  (cd "$work/out" && shasum -a 256 -c Platformer-macos-arm64-Release.zip.sha256) &&
  ditto -x -k "$work/out/Platformer-macos-arm64-Release.zip" "$work/Install"
```

For the installed CLI, set `tools_dir` to the absolute path of **HazelAuthoringTools**. Use an absolute writable cache outside the installation. Confirm the tools before repeating the review and export steps with the installed script and the same cache option.

```sh
python3 "$tools_dir/scripts/hazel.py" --authoring-cache "$work/cache" authoring-preflight --operation export --config Release
```

After an update, refresh the plan. The ID depends on the selected files, the player and the tools. Automation can supply the saved ID. A direct game package also checks the saved selection. Legacy projects without ambiguous files can still export without a settings file. Never preapprove unknown files solely because they are tracked or ignored.

## What travels with the game

The player uses the current cooked dependencies, required attribution, compiled Metal libraries, private runtime, ScriptCore and required game assemblies. Keep project attribution in standard files such as `LICENSE`, `NOTICE.txt` and `Credits.txt`. A project README is excluded. Inspect all notices and redistribution rights. The offline script build accepts the Hazel .NET 10 recipe, `Scripts/Source/**/*.cs` and project-owned sibling DLL references. Custom build steps and outside inputs require migration. Compiler sources, local review details and settings stay behind.

The plan identifies selected bytes, tool identities and named producers. Generated rows use template sizes or zero for pending outputs. The estimate excludes growth during compilation and signing. Final `build.json` records the plan ID. `SHA256SUMS` covers the other signed files, and the adjacent checksum covers the ZIP. Verification checks exact membership, modes, sizes, hashes and the extracted signature before publication. Repeatable selection does not guarantee identical ZIP bytes.

## Verify and move the game

From the folder containing the game ZIP and its checksum, run the following commands for a package named `Catch`. Substitute the package name you chose in Build Settings. Use a new extraction folder.

```sh
game=Catch-macos-arm64-Release.zip
shasum -a 256 -c "$game.sha256" && ditto -x -k "$game" Install
```

Move the extracted game folder away from your project. On an Apple Silicon Mac with macOS 27 or newer and Metal 4, open **Nutella.app**. Play through a level transition or earn a high score. Quit and reopen to check progress. If a level is missing, review its exact spelling and dynamic selection, then export again. For missing progress, check the [save namespace](#preserve-player-progress).

Keep the game together. Players need no SDK. Local Mac builds use ad-hoc signatures. Public download trust requires separate signing and notarization.
