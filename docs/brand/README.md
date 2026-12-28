# Hazel identity

Use the [transparent mark](mark.svg) at 24 px or larger, the [wordmark](wordmark.svg) on white, the [icon](icon.svg) for square tiles and the [banner](hero.svg) on either theme. Leave one stem width clear on each side. Keep the angles and proportions intact.

Charcoal `#10191C` grounds emerald `#37E6A2`, pine `#15956E` and mint `#9BFFDA`. Use snow `#F4FAF7` for text on charcoal. The lettering is drawn as paths. Use system sans at weight 600 for headings and regular for body copy, with system monospace for commands.

The banner is vector illustration. For an in-engine scene, extrude the two uprights in dark anodized metal above a slate plane. Light the diagonal bridge with an emerald strip and frame the H with an orthographic camera.

## Runtime artwork

The four SVG files here are the sources. After an approved artwork change, run `python3 scripts/internal/branding.py` on macOS from the checkout root. System WebKit rasterizes the paths for `Hazel/Resources/Brand` and `Hazel/Hazel.ico`. Review and commit those files with `derivatives.json`. The dispatcher checks both sides at build and package time. Regular builds and game exports need no SVG tools.

The editor and macOS packager read the engine version and build number (0.2.1 and 3 for Alpha v2.1) from `Hazel/Resources/Version.txt`. Use [Application settings](../editor-guide.md#set-the-game-identity) to select game artwork independently of the editor.
