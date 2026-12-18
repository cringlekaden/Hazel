#!/bin/zsh
set -eu
cd "${0:A:h}/../.."
app=bin/Release-macos-arm64/Nutella/Nutella
if [[ ! -x "$app" ]]; then
    print -u2 'Build Release Nutella in the Hazel workspace first.'
    exit 1
fi
export HAZEL_OUTPUT_RESOLUTION=1280x720
exec "$app" --metal --path-denoised=50,1,4 --project examples/RenderingReference/RenderingReference-Kinetic.hproj
