# Hazel - engineering guidance for AI coding agents

## North star and decision authority

Build a clean, maintainable, high-performance C++ game engine with convincing AAA-quality real-time rendering, image formation, authoring, and asset fidelity. Treat physically credible materials, stable imagery in motion, polished presentation, and excellent developer ergonomics as product requirements. Google Filament and other production engines are references for techniques and quality, not claims of current parity or licenses to copy code.

**Architectural improvement is explicitly authorized at any size within the user's approved objective.** Existing abstractions, render-pass ordering, shaders, attachment layouts, camera controls, material representation, importer structure, and backend internals are not protected simply because they exist. Replace, consolidate, or redesign them when evidence supports a better, cleaner, more correct, more visually convincing implementation. Do not prefer the smallest patch when it perpetuates a defective architecture. A large refactor can be preferable to a chain of compatibility shims.

That authority is not permission for unrelated features, avoidable framework proliferation, destructive changes, hidden regressions, or unmeasured complexity. Before large changes, document the old/new dataflow, invariants, alternatives, migration and retirement plan, expected visual benefit, GPU and memory impact, and regression strategy. Then implement coherently and verify in the integrated product. Within an authorized multi-phase program, advance through its phases without repeated permission requests unless a genuine scope or product decision changes. Ask for separate approval for scope changes and destructive operations. Merge and release require separate authorization.

## Source of truth and startup

Use the existing checkout and Premake-based build/scripts. Do not introduce a second checkout, replace Premake, or treat generated IDE files as source. Inspect `git status`, HEAD, branch, relevant source, and authoritative current design/qualification evidence before modifying code. Preserve unrelated edits, references, experiments and checkpoint refs. If local and remote histories diverge, reconcile deliberately; never force-push or silently reset. Do not infer runtime capability from plans, third-party importer libraries, or asset JSON alone.

For routine tasks, read only the task-relevant `docs/agents/` files and skills, rather than preloading all guidance. Current source, executable tests, measurements and owner-reviewed footage outrank stale roadmaps, agent summaries, and speculative promises. Update misleading documentation as part of a qualified milestone.

## Engineering principles

- Keep the existing Hazel/Hazelnut/Nutella shared scene semantics and scene ownership coherent. Forward+ is an implementation choice, not an untouchable constraint. Choose a different architecture only when its benefits are demonstrated or strongly justified.
- Prefer explicit responsibilities, clean layering, a few strong abstractions with actual consumers, RAII, and deterministic CPU/GPU lifetimes. Refactor obsolete interfaces and remove duplicated settings or alternate code paths when safe to migrate.
- Preserve correct platform behavior. Metal 4 on Apple Silicon is the primary high-fidelity target; OpenGL 4.1 is a supported correctness-compatible fallback. Do not assume identical algorithms or performance; document intentional tier differences. Respect Windows/Linux contracts and report untested hardware honestly.
- Treat PBR math, scene-linear HDR, color-space semantics, BRDF energy, motion/coverage data, image processing order, source/asset fidelity, and GPU completion-safe ownership as cross-cutting correctness contracts.
- Build for production: edge cases, failure handling, useful diagnostics, native Debug/Release, source-free packaging, resize/cuts/scene transitions, in-flight frames and resource retirement. Fix new first-party compiler warnings at the cause.
- Optimize measured bottlenecks after establishing an accurate, visually convincing implementation. Do not impose arbitrary legacy per-pass budgets that preclude redesign. But do not ship massive GPU costs without evidence, optimization, and an appropriate quality tier.

## Visual and numerical quality are independent gates

A renderer can pass an FP64 math oracle and still look poor in motion. For rendering changes, compare identical camera paths, exposure, resolution, scene and timing with independent reference data. Inspect native Nutella/Hazelnut footage at playback speed, not just stills, debug buffers or simulated runs. Include thin geometry, grazing highlights, temporal coverage, reflective transitions, lens effects, autofocus, HDR and representative materials. Verify that the change helps the actual Pavilion problem locations and does not trade shimmer for ghosting, energy loss, dullness or blur.

Record PASS, FAIL, INCOMPLETE, BLOCKED and NOT RUN accurately. Automated qualification is not owner visual acceptance. Never turn a known historical failure into PASS without fixing and rerunning it. Preserve old frozen controls; version new references when a justified model change alters their meaning. Record accepted and rejected experiments with their evidence, but do not ship rejected runtime modifications.

## Work planning and delivery

For routine tasks: inspect narrowly, implement, run targeted tests, report briefly. For systemic quality or architectural tasks: audit the entire relevant signal/dataflow, identify independent ground truth, compare mature published implementations, design the coherent replacement, implement vertical slices, qualify integration, and optimize. A failed local experiment is evidence to revise the system hypothesis, not an automatic instruction to abandon the authorized program. If evidence shows a technique cannot meet product requirements, stop that technique and choose a different approach.

For approved milestones, capture changed files, old/new dataflow, screenshots and moving evidence, independent correctness, relevant native tests, performance/memory, regressions, known limitations and exact commands. Do not fabricate runs. Push/commit only when expressly authorized by the task; never merge, release, force-push or change user-facing defaults without applicable authorization. Preserve unrelated working-tree changes.

## Relevant guidance - load selectively

Existing: `docs/agents/PROJECT.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `QUALITY.md`, `STYLE.md`, `USAGE.md`, `PUBLIC_DOCS.md`, `AGENT_MAINTENANCE.md`.

Additional: `docs/agents/AAA_RENDERING_POLICY.md`, `docs/agents/RENDERING_PROGRAM.md`, `docs/agents/VISUAL_ACCEPTANCE.md`.

Existing skills (preserve and use selectively): `.agents/skills/hazel-implementation`, `hazel-qualification`, `hazel-gpu-review`, `hazel-shader-parity`, `hazel-cpp-integrity`, `hazel-code-review`, `hazel-public-docs`.

New skills: `.agents/skills/hazel-renderer-architecture` for rendering redesign, `hazel-visual-qualification` for perceptual/integrated motion quality, `hazel-camera-optics` for camera/lens/bloom, and `hazel-gltf-materials` for import fidelity and advanced PBR.

Use the [roadmap](docs/agents/ROADMAP.md) for current priorities and the [recovery record](docs/design/rendering-production-recovery.md) to resume rendering architecture work.
