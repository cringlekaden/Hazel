---
name: hazel-renderer-architecture
description: Architect, redesign, and refactor Hazel's real-time graphics engine for AAA image fidelity and production maintainability. Use for SceneRenderer, Forward+ or deferred tradeoffs, TAA/SSR, image reconstruction, render pass scheduling, GPU resource ownership, quality tiers, substantial C++/Metal/OpenGL rendering changes, or repeated failed local shader experiments.
---

# Hazel renderer architecture

## Mandate

Use `AGENTS.md` and `docs/agents/AAA_RENDERING_POLICY.md` as governing policy. An architectural change is allowed at any size when it demonstrably improves the authorized objective and maintains a clean design. Do not prefer a minimal patch that preserves systemic flaws. Existing working code is a baseline, not a veto.

## Procedure

1. Inspect actual current source, prior qualification evidence, Git state and all relevant producers/consumers. Draw the current frame graph *as implemented*: attachments, formats, linear HDR, transforms, GPU synchronization, TAA, exposure, composite, disposal. Distinguish the shader math from scheduling/ownership.
2. Form causal hypotheses from the integrated Pavilion errors and independent math/spatial references. Separate genuine correctness bugs, unrepresentable high-frequency signals, insufficient data, asset/content flaws, and intrinsic screen-space limitations.
3. Compare at least two feasible architectures and one reference-engine implementation. State why a design is likely to address the *measured* error, not simply why it is modern. Include migration and effect on code complexity.
4. Write a concise architecture decision record: invariants, pass/attachment ownership, shader contract, platform paths, memory/lifecycle, asset/archive migration, backward compatibility policy, reference versioning, performance hypotheses and rollback.
5. Implement a **coherent end-to-end vertical slice**, with all interfaces integrated enough for representative motion quality. Do not isolate one shader change when its viability depends on coverage, velocity, history and presentation behavior.
6. Qualify with `hazel-visual-qualification`, existing `hazel-qualification`, `hazel-gpu-review`, `hazel-shader-parity` and `hazel-cpp-integrity` as needed. Optimize after reference correctness, then record production cost/quality tiers.

## Non-negotiable review questions

- Is pixel/temporal integration actually correct at the measured problematic geometry, or only point-sampled BRDF math?
- What data is permanently lost before the stage expected to reconstruct it?
- Are geometry coverage and current/previous depth, ID, normal, roughness, motion and exposure mutually consistent?
- Does the change preserve scene-linear radiometric and material energy semantics?
- Are queued GPU frames, resize and failed producers safe?
- Does native motion footage improve in Pavilion *and* independent geometry controls?
- Are the new responsibilities cleaner after removal of obsolete code/settings?

## Stop conditions

An individual candidate can fail; adapt the architecture while the authorized program continues. Pause for an explicit new user decision only if the solution changes product scope, requires destructive action, cannot satisfy a fundamental constraint, or exhausts useful evidence. Never claim production PASS before human visual acceptance.
