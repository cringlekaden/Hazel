# Lean Codex workflow (quality gates unchanged)

## Day-to-day loop

1. Read the task, current `git status` and narrow entry point. One `rg` search for symbols/callers, then directly relevant files and tests. Use `docs/agents/` or a specific skill only when the task needs them; don't load every document automatically.
2. State a short approach only if there is a real tradeoff. Solve one coherent slice; don't combine unrelated cleanup. Prefer existing helpers/ownership.
3. Run smallest compile/test that can disprove the change. If failing, form a concrete hypothesis before rerunning; avoid speculative loops.
4. Keep raw logs/evidence in ordinary repo test locations. Return a short summary, not pages of terminal output. Use exact paths to evidence.
5. At the specified acceptance boundary run full required tests; missing hardware/env → report INCOMPLETE and blocker, not PASS.
6. For public-facing changes, refresh affected README-linked docs at the next stable checkpoint. For experimental slices, record deferred docs drift; do not trigger full link audits or rebuilds after every edit (`docs/agents/PUBLIC_DOCS.md`).

Avoid needless web search for established repo decisions, duplicate architecture documents, repeatedly explaining project history, full-repo rescans, premature performance microbenchmarking, and compulsory long reports after trivial fixes.

## Systemic work

Trace the complete signal or ownership path, read the existing evidence and compare viable architectures. Declare independent reference and integration gates. Implement a coherent slice that exercises the affected boundaries. If a candidate fails, record its results and use them to choose the next discriminating test or architecture within the authorized program. Stop an evidence-free retry loop when independent progress is blocked. Escalate when the decision changes approved product scope or requires the owner's judgment.

## Reporting budget

Routine: **Change**, **Tests**, **Docs status if relevant**, **Risks/next** (short sections). Milestone: **SHA**, **files**, **measured gates**, **warnings**, **missing gates**, **verdict**. If implementation is uncommitted, report HEAD and uncommitted status, not a fabricated new SHA.

Prompt from the reviewer should usually name only task, scope, exact acceptance boundary, and relevant skill/doc. Avoid restating `AGENTS.md`. Extra instructions are for changed requirements only.
