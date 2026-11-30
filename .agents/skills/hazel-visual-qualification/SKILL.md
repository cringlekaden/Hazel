---
name: hazel-visual-qualification
description: Qualify Hazel's integrated 3D rendering visually and numerically. Use for Pavilion showcase motion comparisons, shimmer, TAA, SSR, direct specular, reflection/probe quality, shadows, HDR, camera artifacts, regression capture, GPU benchmarks, or deciding whether a graphics candidate reaches AAA production quality.
---

# Hazel visual and integrated qualification

Read `docs/agents/VISUAL_ACCEPTANCE.md` and applicable `docs/agents/QUALITY.md` before designing acceptance tests. Do not treat a renderer's own output as its independent ground truth.

## Capture design

- Freeze camera path, native resolution, exposure, tone mapping, frame time, scene and asset versions; capture unchanged production control and candidate under the same conditions.
- Render independent high-sample pixel-integral references when diagnosing subpixel geometry, specular energy or temporal instability; verify convergence and include foreground/background fractional coverage. Separate spatial from shutter integration.
- Use the actual Pavilion Arrival ring, Exhibit, Helmet, floor sweep, passage and tour seam. Add small analytic fixtures only to establish causes and mathematical contracts.
- Record pre-TAA linear HDR, direct/indirect specular, SSR hit/coverage/fallback, history rejection, motion, IDs/depth and final display as applicable.

## Analysis

Measure reference radiance/coverage error, highlight width and energy, temporal contour and flicker, disocclusion ghosts, preserved detail, exposure convergence and perceptual playback. Beware improvements in one RMS measure that degrade moving image, geometry correctness or other clips. Isolate direct specular from SSR. Include backend-specific Debug/Release, native GPU presentation, 3-in-flight resize/cancellation and source-free packaging tests when relevant.

## Acceptance

Output a decision matrix distinguishing independent numerical PASS, representative motion result, GPU/memory scope, asset/editor integration, owner visual acceptance and unsupported hardware. Use PASS/FAIL/INCOMPLETE/NOT RUN honestly. Present before/after clips, not screenshots alone. The owner's review of actual Nutella motion is the final visual gate. Keep rejected tests archived and absent from production.
