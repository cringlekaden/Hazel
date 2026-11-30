# AAA rendering policy: fidelity, correctness, architecture

## Product definition

Hazel aims for a convincing, cohesive real-time image in motion and a trustworthy authoring workflow. Feature checkboxes and isolated arithmetic oracles are necessary but insufficient. Stable thin geometry, high-dynamic-range lights, physically credible materials, specular reflections, exposure, optics, shadows, and motion are part of the actual product.

## Architectural freedom

Within an authorized renderer quality program, agents may replace any existing architectural subsystem when the result is demonstrably more correct, maintainable, scalable, or visually effective. Changes may span SceneRenderer, shading, camera controls, render-target formats, GPU queue ownership, asset import, material data, shaders, examples and editor controls. No architectural element gains immunity because earlier tests passed. Legacy tests are regression signals, not a ban on modernization.

Prefer the simplest *complete* architecture meeting the product requirement. Minimal patches that perpetuate defects are not simpler overall. Conversely, avoid generic render graphs, compatibility layers, duplicated feature pathways, plugin systems, or extensive frameworks without concrete benefits and owners. If a cross-cutting overhaul is justified, write a short architecture decision record describing the rejected old design, the chosen topology, dataflow, pass ordering, migration, correctness invariants, memory and rollback plan.

## Fidelity contracts

1. Preserve physical scene scale, source asset semantics, color-space rules, light intensity units and explicit relative calibration where appropriate.
2. Preserve or explicitly evolve physically based BRDF/IBL energy semantics, including existing split-sum and multiscattering contracts. Validate direct light, probes, SSR and new lobes in one accounting model.
3. Represent and reconstruct high-frequency image signals at finite pixel footprints; independent spatial and temporal/shutter references must be distinguished.
4. Treat coverage, velocity, depth/identity, normals, roughness, history confidence, exposure and disocclusion as linked image-generation data. A nominally enabled TAA pass is not proof of stable reconstruction.
5. Keep opaque, masked, blended, transmissive and volumetric material coverage models distinct. Do not fake glass with opacity changes or discard glTF extensions silently.
6. Handle camera history across cuts, resize, projection changes, moving objects, editor/player transitions and failed GPU producers.
7. Optics need coherent source/occlusion behavior, exposure and HDR interaction, filmic artistic controls, and evidence from motion. Lens dirt must respond to glare, not behave as a fixed dirty overlay.

## Cost policy

Quality and correctness first, then profile on target hardware and optimize the coherent implementation. Use explicit High/Ultra/Diagnostic tiers if necessary. Different backends may use different internal algorithms but should share published feature semantics wherever supported. Never claim Metal vs GL performance parity from incomparable timing scopes. No silent fallback from Ultra to a low-quality result.

## Source/reference policy

Read the latest relevant official Khronos, Filament, AMD, Unreal, Godot and platform documentation as appropriate. Study algorithms, licenses and data contracts, not just marketing claims. Prefer independent math or reference renderers to self-consistency checks. License any third-party reference or asset appropriately. Do not directly copy incompatible or proprietary renderer code.

## Quality evidence

Every major feature should have a minimal independent fixture, a representative Pavilion camera path, a reference or baseline, native backend tests, moving footage, and GPU/memory accounting. Owner visual approval is mandatory for flagship scene acceptance. Clearly separate numerical correctness from perceptual quality. Preserve failed experiments and their explanations without contaminating production.
