#!/bin/bash
# From the repo root after building Release Nutella. Keep private projects out.
set -eu
host=bin/Release-macos-arm64/Nutella
studio=examples/RenderingShowcase
scratch=$(mktemp -d "${TMPDIR:-/tmp}/hazel-path.XXXXXX")
trap 'rm -rf "$scratch"' EXIT
stage="$scratch/original"
mkdir -p "$stage/Resources/shaders" "$stage/Project/Assets" "$scratch/data" "$scratch/saves"
cp "$host/Nutella" "$stage/"
cp -R "$host/Resources/"{Brand,BRDF,UI,fonts,Version.txt} "$stage/Resources/"
cp -R "$host/Resources/shaders/metal" "$stage/Resources/shaders/"
cp "$studio/RenderingShowcase-PathStudio.hproj" "$stage/Project/"
(cd "$studio/Assets" && rsync -aR Scenes/SurfaceDetail.hazel Native/Direct_v1 Reference/Direct_v1 Materials \
    Environments/Studio.henv{,.accepted,.prepared} Prepared/BRDF/8916c405* "$stage/Project/Assets/")
mv "$stage" "$scratch/Player relocated"
cd "$scratch"
unset HAZEL_RESOURCES HAZEL_DOTNET
export HAZEL_DATA="$scratch/data" HAZEL_SAVE_ROOT="$scratch/saves" HAZEL_OUTPUT_RESOLUTION=1280x720 HAZEL_PATH_TRACE=1
"./Player relocated/Nutella" --smoke-test --metal "${1:---path-trace}" --project "Player relocated/Project/RenderingShowcase-PathStudio.hproj" > player.log 2>&1 || { cat player.log; exit 1; }
cat player.log
grep -Eq 'displayed=[1-9]' player.log
grep -q 'SMOKE PASS' player.log
if [[ "${1:-}" == --path-denoised* ]]; then grep -Eq 'PATH_FX frame=[1-9][0-9]* valid=1' player.log; fi
