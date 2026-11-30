# Visual acceptance and reproducible comparison contract

## Required comparisons

Each visual-quality change needs three views of the same workload: (A) production unchanged baseline, (B) candidate, (C) independent truth/reference where feasible. Lock camera path, scene, assets, physical resolution, projection, frame timing, exposure/tonemapping and feature toggles. Capture linear HDR before camera effects and final display output. Use both native playback footage and controlled still/fixture probes. State what is being compared; do not conflate shimmer, blur, ghosting and energy loss.

## Reference quality

Construct an independently integrated pixel-footprint reference, including fractional geometry coverage, material interpolation, source lighting, and pixel reconstruction where relevant. Distinguish spatial integration from temporal or shutter integration. Track convergence (e.g., 64, 256, 1024+ samples only where necessary). If a mature renderer is used, match the geometry, lights, BRDF and color pipeline, not merely the artistic look. An independent mirrored view proves geometric reflection availability, not SSR physical correctness.

## Evaluate moving footage

Inspect at native speed and slow motion. Include Pavilion Arrival rings, Exhibit and Helmet, floor sweep, exit, exposure transition, hero close-up, flare/dirt source movement and the tour wrap. Record artifactual luma spikes, temporal contour transitions, edge crawl, motion trails, sampling loss, ghosting, exposure pumping and loss of detail. Analyze isolated direct specular, indirect IBL, SSR, shadows, optics and postprocessing controls to avoid misattribution.

## Metric categories

- Spatial reference error: mean/p95 error, high-luma energy, highlight extent and integrated radiance in linear HDR.
- Coverage and identity: visible-subpixel coverage, source identity, depth/velocity agreement and disocclusion validity.
- Temporal: fixed world-space/perceptual region variation, contour residual, instability frequency, ghosting tails and convergence after cuts.
- Artistic: appearance of physical materials and light fixtures, readable subject silhouettes, photographic lens behavior, background and close-up quality.
- Engineering: scene/pipeline invariants, deterministic capture setup, identical settings, native Debug/Release tests, package paths, actual presented performance and peak GPU residency.

## Gate design

Declare gates before selecting candidates and include non-regression in other scenes. Do not optimize one RMS measure at the expense of moving images or use alpha/roughness dilution to pass. Allow architecture-level prototyping before choosing a realistic target, but require an explicit production cost/quality decision. Failure of a research candidate is not failure to finish the authorized product program. Failures of safety/correctness or a deliberate stop decision must still be reported.

## Acceptance states

- NUMERICAL PASS: independent oracles and required code/resource tests passed.
- VISUAL CANDIDATE: integrated reference and clips are ready for human evaluation.
- OWNER VISUAL PASS: owner actually reviewed playback and accepted the quality.
- PRODUCTION PASS: numerical, platform/resource, packaging, performance and owner visual gates all satisfied. Independently qualify and land in-scope engineering checkpoints against their own declared gates while the overall program remains open.
- INCOMPLETE: missing gates, untested hardware or unresolved visible defects.

Use the existing repository verdict labels where a test harness requires them; do not invent an automated owner-approval signal. Historical CSM parity and IBLQuality_v2 failures remain open until their actual gates are rerun and passed.
