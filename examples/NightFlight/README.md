# Night Flight

An 80-second cinematic tour of the Pavilion. Inspect the flight helmet, polished stone, wood grain and the transition from the exhibition hall into the archive. The High scene, project settings and camera track are byte-identical to the three tested High inputs in the scheduling qualification ledger.

Space pauses the tour. R restarts. The bracket keys change speed and I enters inspection. The authored scene and track live in **Scenes/Pavilion-High.hazel** and **Pavilion/NightFlight-Cinematic.hcam**. **Pavilion/Reflections/Cinematic** holds the local captures.

From the checkout root, run the qualified High resolution pair on Apple Silicon with

```sh
HAZEL_RECONSTRUCTION=metalfx-temporal HAZEL_INTERNAL_RESOLUTION=1280x720 HAZEL_OUTPUT_RESOLUTION=2560x1440 python3 scripts/hazel.py run Nutella --config Release --metal --fps-limit 30 --project examples/NightFlight/NightFlight.hproj
python3 scripts/hazel.py editor-export examples/NightFlight/NightFlight.hproj --name NightFlight --output dist/games
```

[Asset sources and credits](NOTICE.md)
