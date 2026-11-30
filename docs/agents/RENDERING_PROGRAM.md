# Rendering quality and capability program

This is a living execution guide, not a fixed declaration of implementation status. Verify actual HEAD, scene settings, source, tests, and qualification files before editing this program. Record each accepted milestone with evidence paths, native platforms, timing scope, numerical tests, visual review, and SHA.

## Goals, in order

### Stage 1 — Image stability

Audit all runtime dataflow: source assets, material/normal frequency, geometry coverage, sample ownership, HDR, light shape, forward inputs, velocity/IDs, SSR/probe fallback, TAA and final presentation. Establish a genuinely independent high-sample reconstruction reference. Compare the exact problematic 80-second tour segments. Choose a coherent system-level correction, even if it requires major pipeline changes. Validate stability of thin geometry, local highlights, grazing reflections, floor, helmet, shadows, exposure and scene motion. See the [living recovery record](../design/rendering-production-recovery.md).

### Stage 2 — Pavilion showcase

Improve the environment's art direction, material choices, lighting and cinematography. Keep the continuous tour and inspection workflow. Document scene-authoring changes separately from renderer corrections and capture matched footage.

### Stage 3 — Camera and image formation

Audit legacy and new camera settings: remove redundant or contradictory controls with explicit migration where needed. Maintain coherent physical camera and automatic-first behavior. Refine lens flare ghosts, source shapes, spectral tint, aperture/streak response, occlusion, edge fade and temporal motion; make lens dirt proportional to bright HDR glare; refine bloom threshold/soft knee/pyramid/energy distribution and post order. Qualify DOF/autofocus, shutter blur, exposure adaptation, grading, LUTs and TAA interactions. Compare against photographic and reference-renderer exemplars with identical exposures and movement.

### Stage 4 — Asset fidelity and advanced materials

Fix source asset loss first. Audit original textures versus cooked assets; no JPEG for data maps as a default. Preserve alpha when meaningful. Implement correct import semantics for KHR_materials_emissive_strength, UV1+, KHR_texture_transform, samplers, scene cameras/lights, variants, and proper color-space handling. Use Khronos official sample assets, source-versus-cooked manifests and numerical pixel/math tests. Preserve legal redistribution metadata and offline packaging.

#### Material architecture

Design a coherent optional-lobe material model. Sequence should be evidence-led: IOR and specular foundation, clearcoat, actual transmission, then volume/absorption, followed by anisotropy, sheen, iridescence as needed. Handle separate alpha coverage, sorting/OIT decisions, refraction scene inputs, SSR/probes, shadows, picking, TAA, capture and all relevant IBL paths. Test white furnace, Fresnel, energy and roughness boundaries against independent references. Do not silently substitute opaque bronze for transmitted glass.

### Future roadmap

Evaluate KTX2/BasisU, meshopt, Draco, skinning, morphs, animation, variants and robust glTF producer diagnostics with realistic asset workflows. Add future atmosphere and environment effects only after the owner accepts current rendering quality and the priorities are reassessed.

## Reusable process for every track

1. Reconcile HEAD, worktree, existing docs and failed experimental branches. Select actual problem scenes and reference output.
2. Establish independent truth: mathematical/reference images, matched motion, original asset semantics, photographic references where optics are involved.
3. Draw current and proposed signal/data flow, responsibilities, memory lifetimes and migration. Evaluate alternatives objectively.
4. Implement a coherent integrated vertical slice, not a disconnected shader experiment. Preserve baseline as an executable control.
5. Iterate on *real* product footage. Do not stop a multi-phase authorized program after one negative candidate; abandon incorrect hypotheses but continue toward the goal.
6. Qualify independent fixtures, native Debug/Release, source-free packaging, GPU completion safety, editor/player behavior, and matched cost/quality frontier.
7. Land individually coherent checkpoints; update architectural docs, visual evidence and tracked limits. No owner-acceptance claim without owner review.

## Decision hierarchy

Product quality and correctness > clean ownership and maintainability > stable supported-platform behavior > measured performance and memory > implementation convenience. This is not license for unlimited cost: an unoptimized proof is research; production must have measured, defensible quality tiers and resource limits.

## Existing evidence to read, not overwrite

Pavilion README/QUALIFICATION/PAVILION-2; camera-system qualification and camera-color docs; glTF audit; temporal-quality and direct-specular studies; SSR intersection, reflection-phase0, reflection-phase1, hit-temporal and sampling-feasibility records. Some may only exist in the current local checkout or local commits. Do not assume their presence on remote.
