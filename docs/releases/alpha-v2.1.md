# Hazel Alpha v2.1

**0.2.1 build 3 · Apple Silicon · Metal 4 · Source prerelease**

This maintenance update helps you keep your edits when a file changes outside Hazelnut. It also fixes prefab spawning in lit scenes.

## Protect your edits

- **Save and Save As** check for changes to the destination before replacing it. Save As tracks the scene version you actually wrote. Edits made while saving stay with the open scene and still need saving.
- **Save and Continue** checks for newer edits before closing a document or switching projects. A late scene, prefab, sprite sheet or animation change can stop the switch. Review the remaining changes and try again. You can cancel a pending quit while Render Studio finishes work.
- **Reimport Image** checks saved sprite sheets, including closed ones. If a new image size would break a sheet, choose **Import separately**. Fix unreadable sheets before replacing the original. Even with matching dimensions, check that the artwork still lines up with each region and clip.
- **Animation Graph** shows which graph, layout and marker edits still need saving. After a conflict, save a copy of each affected file to a new path. Your draft stays open. Use the layout with its matching graph and the markers with their clip library. [Recover animation edits](../animation.md).

A save across several files can finish only partly. If another app writes at the same time or a save reports an uncertain result, compare the destination and any adjacent `.hazel-recovery` folder before retrying. Keep backups. [Settings and recovery](../settings-and-resources.md) explains where to look.

## Play and build

A C# script can now spawn a prefab without its own camera in a Starter 3D scene with an image background or linked daylight. The scene supplies the camera and lighting. Hazel checks the combined scene limits, including space for dropdown menus, and rejects invalid components, missing assets and extra primary cameras.

The daylight code avoids a name collision with the Windows RGB macro. Windows and Linux remain CPU and managed development targets only. Graphics support is unchanged.

## Install or upgrade

Use an Apple Silicon Mac with macOS 27 or later, Metal 4, full Xcode with the macOS 27 SDK and Metal toolchain, Git and Python 3.9+ with pip. **Clone recursively.** GitHub’s source ZIP and tarball omit required dependencies. [Follow the Quickstart](../getting-started.md#prepare-the-source-build) for `v0.2.1-alpha`. Locally built Mac packages use ad-hoc signing.

Quit the editor and game. Back up the project and player saves separately. Open a copy in the new editor, rebuild scripts with the matching tools and ScriptCore, then export with the matching player. Keep the exact spelling and case of `SaveNamespace` to retain progress. Check the moved game before retiring the old build. For rollback, use the old tools with untouched backups.

Alpha v2 projects need no new scene or prefab format. The managed Instantiate signature is unchanged. For earlier projects, see [Opening older projects](../getting-started.md#opening-older-projects). For the original feature tour and limitations, see [Alpha v2](alpha-v2.md).
