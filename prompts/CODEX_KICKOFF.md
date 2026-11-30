# Codex kickoff: Hazel AAA rendering recovery and expansion

Continue Hazel on `feature/3d-foundations`. The owner authorizes the whole program below, including large architectural refactors if they produce a demonstrably better and cleaner engine. Do not treat existing shader layouts, TAA implementation, camera setting structure, asset importer limitations, or narrow historic incremental-cost gates as immutable. Use source evidence to guide architecture, then implement qualified vertical slices.

## First: integrate and reconcile the AI guidance

Read the newly installed root `AGENTS.md`, `docs/agents/AAA_RENDERING_POLICY.md`, `RENDERING_PROGRAM.md`, `VISUAL_ACCEPTANCE.md`, and `AI_AUDIT_NOTES.md`.

Read the **actual local** existing `docs/agents/PROJECT.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `QUALITY.md`, `STYLE.md`, `USAGE.md`, `PUBLIC_DOCS.md`, `AGENT_MAINTENANCE.md`, and each existing `.agents/skills/*/SKILL.md`. Unlike the new package author, you have the local checkout. Reconcile contradictory language; preserve valid engineering contracts. Modernize stale Metal-only roadmap/status and model recommendations so they no longer imply the post-parity renderer features are still future work. Avoid duplicating giant prompts in every skill. Do not discard original skills. Run `python3 tools/check_ai_guidance.py` after reconciliation and document decisions.

Inspect branch/HEAD/worktree and checkpoint refs. Local may have docs-only `ecf7ad7` / `9174125` while production remote was reported as `9843626`; determine actual state and preserve unrelated edits. Never force-push or blindly reset. Check valid native build and launch scripts.

## Product objective

The owner wants **convincing AAA-grade moving image quality**, not mere feature existence. Fix the Pavilion so it is genuinely impressive; make its full camera system coherent and its flare, dirt, and bloom photographic; then implement high-fidelity material import and the substantial missing glTF extensions. Favor justified architectural replacement over endless narrowly bounded shader experiments. This program is authorized end to end. Use independently qualified checkpoints, not repeated scope approval after each successful stage.

Known evidence to investigate, not misreport as solved:

- TAA camera-cut detector previously caused 81 unwanted resets, subsequently fixed.
- Ring center sample 448 scene-linear luma versus 44.9 for the 256-sample spatial pixel average, with 0.089-pixel highlight width.
- Mixed subpixel coverage associated with 37%, 56%, 71% of measured squared motion error in Arrival, Exhibit and Helmet.
- Isolated roughness, SSR spatial, SSR Hi-Z, planar, one-sample history and duplicate-pass MSAA tests failed Pavilion quality or cost gates.
- Selective 4x sample shading improved some TAA-off clips but regressed ordinary Metal TAA and was prohibitively expensive when opaque geometry was rendered twice.
- SSR remains fixed-step in production; direct glossy highlights and SSR visibility changes are separate phenomena.
- The Flight Helmet's original `KHR_materials_transmission` visor was deliberately replaced by opaque bronze during import; its original source textures and channel semantics require an explicit fidelity decision.
- Historic CSM parity and `IBLQuality_v2` failures are not PASS. Windows/Linux/Intel remain platform-specific verification gaps until tested.

## Workstream A: coherent image-quality recovery

Audit **actual** source-level dataflow from geometry/coverage/material/light evaluation through motion, SSR/probes, TAA and HDR camera presentation. Identify exactly where data become undersampled or invalid for reconstruction. Use independent spatially integrated reference pixels and moving sequences with matched exposure/transform/frame timing. Compare trustworthy production-engine techniques (Filament, Unreal, Godot, AMD, current official docs), including projected-space NDF filtering, light source shape, coverage-aware reconstruction and temporal sample ownership. Do not blindly copy algorithms or make a renderer conversion to deferred just because it is common.

Write an architecture decision that includes old and new diagram, attachment ownership, backend tiers, correctness invariants, GPU lifetimes, memory and migration. Then **implement the coherent vertical slice** to demonstrate moving-image improvement. Architectural scope is approved, including changing render pass structure, shading/filtering, temporal data inputs, camera renderer integrations and obsolete paths. Iterate based on Pavilion footage rather than stopping after one local candidate fails. Avoid rerunning previously rejected SSR or GGX tweaks without a substantially new causal hypothesis.

Use Arrival ring, Exhibit, Helmet, floor, passage, archive and entire tour. Separate direct-specular, coverage, SSR, shadows, AO, optics and TAA controls; make the integrated image look good without false energy, dull surfaces, ghosting, smearing or hidden artifacts. Fix actual asset/art issues where justified, but document them separately from renderer correctness. Keep the 80-second tour interactive and smooth.

## Workstream B: art direction and whole-showcase acceptance

Polish Pavilion composition and materials into an appealing professional-quality tech demo. Use legal source-faithful textures, correct real-world scale and lighting, meaningful contrast, polished cinematography, good reflective surfaces and clear feature demos. Update authoring and runtime settings if they obscure important features or force unnatural optics. Produce verified Hazelnut and Nutella commands and full motion evidence with Metal primary Ultra/High and OpenGL supported tier. Do not claim owner visual approval before the owner reviews actual footage.

## Workstream C: complete camera and photographic optics

Audit the six-phase camera system, serialized project settings, inspector and runtime presets for redundant/obsolete exposure controls. Consolidate into one predictable automatic-first physical camera system with editable overrides; migrate old archives when needed. Improve realistic lens flare and dirt using controlled photographic and engine references, source occlusion, ghost/streak shape and movement, aperture/lens signatures and HDR radiance-driven dirt. Refine bloom energy, size, soft knee, multiresolution distribution and coupling to exposure and tone map. Qualify DOF/autofocus, shutter motion blur, TAA, grading/LUTs and cuts/scene transitions under motion. Distinct photo/film presets are allowed; arbitrary cheap circular ghosts and a fixed dirt overlay are not acceptable substitutes.

## Workstream D: import fidelity and advanced glTF/PBR

Start with the actual Pavilion `GLTF-AUDIT.md` and source GLB/JSON data. Repair loss from JPEG-compressed normal/ORM maps, missing channels/alpha, texture/UV/sampler semantics and discarded source extensions. Add required glTF translation where the native engine already provides semantics (emissive strength, lights/cameras, variants as justified).

Design a coherent extensible material parameter/BSDF scheme, not an independent shader patch for every extension. Qualify IOR and specular, clearcoat, genuine transmission and volume, anisotropy, sheen, iridescence and applicable compression/animation/geometry features in evidence-led order. Explicitly distinguish alpha coverage from transmission. Restore the Flight Helmet lens to its original intended physical appearance once supported. Use Khronos extension fixtures and independent numeric, white-furnace, direct/indirect IBL, temporal and packaging tests. Avoid claiming glTF support based on JSON parsing alone.

## Program execution and quality gates

Maintain a short living `docs/design/rendering-production-recovery.md` with current architecture, prioritized failures, evidence links, accepted/rejected designs, dependent work, SHAs and next steps. For each coherent milestone: establish an independent reference; implement/qualify on native supported APIs; capture final motion; measure actual GPU time and peak memory; verify GPU completion/resize/cuts/retirement and source-free packaging; update docs and project controls. Track TAA/off and on, Debug/Release, High/Ultra, and metal vs GL differences honestly.

Use owner-reviewed playback as the final visual gate. Favor full representative quality first and optimize using measured hot paths. No arbitrary 0.25-ms or 1.5-ms cap from failed experiments can veto a clearly better architecture, but no pathological multi-pass cost qualifies without optimization or explicit tier choice. Commit and push only complete, independently qualified improvements to the authorized feature branch; do not force-push, merge or release. Preserve unrelated changes and frozen baselines or version references with documented reasons.

## Required first deliverable before large code churn

Produce a concise source-grounded audit of all agent instructions/skills, actual rendering and camera pipelines, and Pavilion failure mechanisms. Show a proposed integrated architecture, external reference comparison, first vertical slice and independent visual reference plan. Then continue implementation through the authorized workstreams; do not stop at a speculative design memo. Report major blockers and explicit user product choices, not repeated requests to approve each routine implementation phase.
