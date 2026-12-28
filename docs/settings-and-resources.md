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

- **A file changed outside Hazelnut.** In **Review save conflict** or **Document changed externally**, choose **Save Copy** with a new filename to keep the draft. **Reopen** uses the unsaved document prompt. If Save As fails, the active scene keeps its old path or stays untitled. Check that path before using Save again.
- **An animation file changed.** Use the separate copy actions for each unsaved graph, layout or marker file. Check each reported path. Copying keeps the live draft open. Earlier successful saves remain on disk. [Recover an animation edit](animation.md#recover-an-animation-edit)
- **A save or image import stopped partway through.** Inspect the destination even after cancellation or timeout. It may already contain the new version. Follow the recovery steps below before retrying.
- **A file is too large or a write failed.** Keep the draft open. Check which files succeeded, correct the reported problem and retry the failed save. [Document limits and save behavior](editor-guide.md#play-a-scene)
- **A project or scene fails to open.** Check **View → Problems**. Use **Reveal resource** if available, repair the source or missing file and click **Retry Open**. **Open recovery folder** appears when a backup is available. Keep the original until you have reopened the repaired copy.
- **A panel disappeared.** Try **View → Reset Workspace Layout** before replacing any preferences. If the last session prevents startup, launch Hazelnut with `--no-restore` and open a known project explicitly. This skips session restoration. To try a clean profile, use the separate directory described below.

### If you find a .hazel-recovery folder

A checked save uses a folder beside the destination, for example `Start.hazel.hazel-recovery`. Hazel refuses another checked save to that file while the folder exists.

1. Let other saves finish. Keep your draft under a new name. Copy the destination, if present, and the whole recovery folder to a safe place outside the project.
2. Compare the copies. On macOS and Linux, `revision` can hold a staged draft or the file displaced by the save. On Windows, look for the displaced file under `previous`. The destination can briefly be absent. A staged file can be incomplete. Give a **copy** of each candidate its original extension before inspecting it.
3. Move the recovery folder aside once you have preserved everything. Open the version you choose explicitly, or restart Reimport to review the current image. Keep the copies until you have verified the result.

Use a local filesystem that supports checked replacement. If the operation is unavailable, save under a fresh name on supported storage. Close other programs writing in place and let sync finish first. Hazel cannot coordinate writes through old open handles or changes still arriving from other devices.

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
