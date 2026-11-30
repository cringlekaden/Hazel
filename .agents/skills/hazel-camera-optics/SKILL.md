---
name: hazel-camera-optics
description: Implement, redesign, and artistically qualify Hazel's physically based camera and cinematic HDR presentation. Use for automatic exposure, aperture, DOF/autofocus, shutter blur, TAA coexistence, physically plausible lens ghosts/streaks/flare, lens dirt, bloom, grading, LUTs, tone mapping and Pavilion cinematic tour polish.
---

# Hazel camera and optical presentation

Read `docs/agents/AAA_RENDERING_POLICY.md`, the current camera design/qualification records and the Pavilion tour project. Use source and tested settings, not prior design aspirations, to determine implemented features.

## Integrated optics workflow

1. Audit the actual scene-linear HDR -> exposure/pre-exposure -> bloom/flare/dirt/DOF/motion-blur -> tone mapping/grading -> display ordering. Record any separate paths or duplicated manual EV controls. Unify controls deliberately and migrate archives where necessary; do not retain confusing legacy knobs for compatibility alone.
2. Build a photography-inspired reference board with rights-cleared photographs or open source engine references. Specify lens intent and restrained presets (spherical clean, vintage, anamorphic) with a single coherent parameter set.
3. For flare, model source eligibility, brightness, size, occlusion/visibility, ghosts, colored dispersion, aperture patterns/streaks, edge fade and camera motion coherently. Do not fake plausibility by adding stationary colored disks. Test bright sources moving into/out of frame and behind occluders.
4. For dirt, couple localized bright glare/bloom to a physically plausible mask; no permanent dirty-screen overlay or dirt in darkness. Choose licensed textures and document redistribution.
5. For bloom, validate scene-linear threshold/knee, prefilter/downsample, energy distribution, resolution behavior, source shape and camera/exposure interaction. Avoid generic excessive glow. Maintain negative/bright HDR safety and tonal continuity.
6. For DOF/autofocus/shutter, validate depth ordering, coc/bokeh shape, focus pull, cut/reset, velocity/coverage and coexistence with scene TAA. Keep automatic-first camera behavior with editable physical overrides.
7. Produce exact fixed-exposure on/off comparisons, close-up and wide shots, controlled light/occlusion motion, reference imagery and complete 80-second tour playback. Quantify GPU/memory and qualify Metal primary and GL supported tier honestly.

## Completion

Report what was genuinely refined, camera inspector settings, new/removed controls, independently validated behavior, clips, costs, archive migration and owner visual acceptance state. Qualify integrated photographic behavior in motion and record owner review separately from engineering results.
