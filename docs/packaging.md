# Export a game

## Export from Hazelnut

1. Save your scenes and assets. In **Project → Project Settings** choose the startup scene and [application artwork](editor-guide.md#set-the-game-identity).
2. Open **Project → Export Game**. Check the host platform and choose a directory outside Assets. Start the package name with a letter or digit. Use letters, digits, underscores and hyphens.
3. Click **Export**. If asked, save drafts or choose **Export Saved Files** to leave drafts out. Use **Reveal Package** when it finishes. Pick a new name or folder if the archive already exists.
4. [Verify and extract](getting-started.md#verify-and-run-a-download) into a different folder. Launch Nutella, play, quit and reopen to check progress. Test on a computer without the source project.

Each operating system produces its own build. Windows and Linux use the executable in the archive. On a Mac use `ditto -x -k Game.zip Install` and open **Nutella.app** inside the extracted directory. Local Mac builds are ad-hoc signed. Public download trust requires separate signing and notarization.

## If tools are missing

A source build uses its checkout. For an installed editor, place the matching **HazelAuthoringTools** folder beside the executable or beside **Hazelnut.app**. Install Python 3.12. The tools include the .NET SDK and a player template. Check **Edit → Editor Preferences → Developer Tools**, choose **Use Automatic** to clear a stale path and retry. The Console shows the failing operation.

## Export from source

From a [prepared checkout](getting-started.md#clone-the-source), run the following command. Use `python` on Windows.

```sh
python3 scripts/hazel.py editor-export examples/Platformer/Platformer.hproj --name Platformer --output dist/games
```

This builds Release tools, the player and assigned scripts. The archive and checksum appear under `dist/games`. [Engine packaging commands](development.md#packages)

## What travels with the game

Keep the archive together. It includes the startup project, compiled scripts, runtime, cooked assets, shaders, licenses and a file inventory. Players need no compiler. Keep glTF source files, C# sources and editable project files separately. Check redistribution rights for all assets and dependencies before sharing a game.
