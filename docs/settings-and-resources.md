# Settings and recovery

| Change | Stored in |
| --- | --- |
| Startup scene, save namespace, input and renderer requests | Project `.hproj` |
| Personal tools, UI scale and recent projects | `preferences.yaml` |
| Last session, editor camera and docking | `session.yaml`, `workspaces/` and `imgui.ini` |
| Player progress | `Hazel/Games/<namespace>/slot-<name>.save` |

The default data directory is `%LOCALAPPDATA%` on Windows, `~/Library/Application Support` on macOS and `$XDG_DATA_HOME` (normally `~/.local/share`) on Linux. Editor files live under `Hazel/Hazelnut`.

Start Hazelnut with `--no-restore` if reopening the last session fails. To try a fresh profile without changing your own, point `HAZEL_DATA` at a new directory. Use `HAZEL_SAVE_ROOT` separately for test saves. Back up saved games before changing a namespace.

## Fonts, styles and caches

Keep licensed font files with their project families and styles in Assets. Leave the family blank for Open Sans. If a glyph is missing, check the selected face and its coverage. Copy the project and imported assets when moving computers. Each installation builds its own resource caches.
