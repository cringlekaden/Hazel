# Settings and recovery

Save each change where you made it. In Hazelnut, the **File** menu names the active document. **File → Save All** lists the documents it can save. Save project settings and export selections separately.

| Change | Where to save it |
| --- | --- |
| Entities, light placement, camera settings and material assignments | The scene (`.hazel`) |
| Shared material properties, animation graph or prefab | The corresponding asset in the project |
| Startup scene, save namespace, inputs and renderer request | **Project → Project Settings → Save** writes the `.hproj` and reopens the project |
| Additional levels or files loaded by script | **Project → Build Settings → Save selection** writes a `.hproj.build.json` beside the project |
| Personal tools, UI scale and recent projects | **Edit → Editor Preferences** in the local editor profile |
| Render Studio quality presets | **Save...** in Render Studio, stored in the local editor profile |

## Recover your work

- **A file changed outside Hazelnut.** In **Document changed externally**, choose **Save Copy** and use a new filename. Compare it with the changed file while you still have both. **Reopen** uses the unsaved document prompt. Hazel does not merge the versions.
- **A file is too large or a write failed.** Keep the draft open. Check which files succeeded, correct the reported problem and retry the failed save. If Hazel reports a write followed by a reopen error, inspect the destination first. [Document limits and save behavior](editor-guide.md#play-a-scene)
- **A project or scene fails to open.** Check **View → Problems**. Use **Reveal resource** if available, repair the source or missing file and click **Retry Open**. **Open recovery folder** appears when a backup is available. Keep the original until you have reopened the repaired copy.
- **A panel disappeared.** Try **View → Reset Workspace Layout** before replacing any preferences. If the last session prevents startup, launch Hazelnut with `--no-restore` and open a known project explicitly. This skips session restoration. To try a clean profile, use the separate directory described below.

Before opening a project in a newer build, copy the entire project and back up player progress separately. Preserve the previous editor, tools and game. For rollback, keep subsequent edits apart and open the backup with the previous build. A recovery copy for an individual file cannot restore all the assets it references.

## Locate settings and saves

On macOS, choose **Go → Go to Folder** in Finder and enter `~/Library/Application Support/Hazel`.

- `Hazelnut/` contains `preferences.yaml`, `session.yaml`, per-project camera and workspace settings under `workspaces/`, docking in `imgui.ini` and still presets in `studio-presets.yaml`. Look under `recovery/` for saved originals, including `recovery/rendering-v1/` after renderer migration.
- `Games/<namespace>/slot-<name>.save` holds standalone player progress. Back up the entire namespace folder with the game closed, including any saved control bindings.

For a test launch, set `HAZEL_DATA` to a new writable directory for the application profile and `HAZEL_SAVE_ROOT` to another for game saves. Use absolute paths. The first replaces the application directory directly. The second replaces the Games directory and still contains one subfolder per namespace. Changing the profile alone leaves normal player saves in use. Unset both variables to return to the usual locations.

## Protect player progress

In **Project → Project Settings → General**, set **Save namespace** to a unique value such as `games.Catch`. A blank namespace disables game saves. Use at most 96 ASCII letters, digits, dots, dashes or underscores. Avoid device names and a final dot. Keep spelling and capitalization identical across updates, including slot names. Moving the application preserves the same progress. A different namespace starts another history. A copied project with the same name in this field can overwrite the original game’s progress.

Editor Play keeps temporary data in memory until Stop. To test persistence, close and reopen the standalone game. If the namespace is busy, close the other game instance and retry. For a spelling mismatch or unreadable file, preserve the folder before correcting the project or trying a compatible build. [Save API and recovery](runtime-game-ui.md#protect-existing-progress) · [Check an update](packaging.md#preserve-player-progress)

## Fonts, styles and caches

Keep licensed font files with their project families and styles in Assets. Leave the family blank for Open Sans. If a glyph is missing, check the selected face and its coverage. When moving computers, copy the project with imported and prepared assets. Each installation builds its own resource caches.
