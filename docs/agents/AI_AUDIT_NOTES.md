# AI guidance audit and integration notes (2026-11-29)

## Verified from public feature branch

The root AGENTS.md was directly inspected. It emphasized lean scope, small APIs, explicit approval for stage advancement, warnings/tests, public docs, evidence and loading skills on demand. The existing docs/agents/ROADMAP.md and USAGE.md were also inspected. ROADMAP.md still described Metal M1-M6 and future Forward+/SSR/bloom candidates; this is stale relative to the owner-reported 3D/camera/showcase milestones. USAGE.md defaults to a bounded-task Medium model with short debugging loops. Those policies remain useful for routine changes but need a separate architecture-level mode.

## Audit limitation

The contents of docs/agents/PROJECT.md, ARCHITECTURE.md, QUALITY.md, STYLE.md, PUBLIC_DOCS.md, AGENT_MAINTENANCE.md and existing .agents/skills/* were not retrievable from the public viewer in this session. Do not claim this package fully audits those unseen texts. This archive deliberately preserves them. At installation, read and reconcile any conflicting language about architectural scope or stage advancement; do not delete their concrete shader parity, backend, GPU lifetime, C++ or packaging rules.

## Files changed by this package

Replaces the root AGENTS.md using its verified source guidance as the base. Adds AAA_RENDERING_POLICY, RENDERING_PROGRAM, VISUAL_ACCEPTANCE and this audit note under docs/agents. Adds four new repo-local skills without overwriting the seven known skills. Adds a Codex kickoff prompt and an instruction-check script.

## Integration review for Codex

1. Read every existing docs/agents file and existing skill SKILL.md on the actual local checkout.
2. Identify contradictory instructions: narrow-slice vs authorized program, automatic stage advancement, OpenGL parity vs high-fidelity Metal tier, old GPU caps, old model choice, stale milestone status.
3. Preserve correct constraints about evidence, native validation, source ownership, shader parity, warnings, platform reach, editor/player packaging, unrelated edits and honest PASS/FAIL.
4. Update *only* genuinely conflicting source-of-truth files with a concise diff. Do not blindly replace existing skill bodies or create duplicate pathways.
5. Record the reconciliation and any unresolved conflicts in docs/agents/AGENT_MAINTENANCE.md or an equivalent repository record.

This package is a proposed policy update and tooling aid. It is not evidence of a successful renderer build or visual acceptance.

## Local integration

Read the installed root, all twelve agent documents and all eleven skill
entrypoints in the working checkout. The local branch started at `9174125`,
with `ecf7ad7` and `9174125` ahead of remote `9843626`. Existing local
renderer, test, scene and evidence edits were excluded from the guidance work.

- Replaced the Metal-only priority list and outdated M1/default claims with
  the current feature inventory. Preserved the dated M6/Automatic Windows
  disposition and exact evidence.
- Reconciled scoped implementation and milestone authorization with the
  authorized program. Access, source ownership, portability, packaging and
  GPU completion rules still apply.
- Removed the fixed model recommendation and the escalation rule for failed
  local hypotheses. Keep the narrow loop for routine work and use an
  evidence-led architecture loop for systemic work.
- Tied performance targets to the actual tier and workload. Historical
  thresholds and failures remain with their original experiments.
- Distinguished numerical, runtime, candidate footage and owner visual
  outcomes. The overall production verdict still requires owner review.
- Retained all eleven skills, shared shader semantics, frozen references and
  platform-specific evidence requirements.
