#!/usr/bin/env python3
"""Lightweight dependency-free structure check for the Hazel AI guidance overlay.

Usage: python3 tools/check_ai_guidance.py [checkout-root]
"""
from pathlib import Path
import re
import sys

root = Path(sys.argv[1]) if len(sys.argv) == 2 else Path.cwd()
required_docs = [
    "AGENTS.md",
    "docs/agents/AAA_RENDERING_POLICY.md",
    "docs/agents/AGENT_MAINTENANCE.md",
    "docs/agents/ARCHITECTURE.md",
    "docs/agents/PROJECT.md",
    "docs/agents/PUBLIC_DOCS.md",
    "docs/agents/QUALITY.md",
    "docs/agents/ROADMAP.md",
    "docs/agents/STYLE.md",
    "docs/agents/USAGE.md",
    "docs/agents/RENDERING_PROGRAM.md",
    "docs/agents/VISUAL_ACCEPTANCE.md",
    "docs/agents/AI_AUDIT_NOTES.md",
    "prompts/CODEX_KICKOFF.md",
    "docs/design/rendering-production-recovery.md",
]
new_skills = (
    "hazel-renderer-architecture", "hazel-visual-qualification",
    "hazel-camera-optics", "hazel-gltf-materials",
)
existing_skills = (
    "hazel-implementation", "hazel-qualification", "hazel-gpu-review",
    "hazel-shader-parity", "hazel-cpp-integrity", "hazel-code-review", "hazel-public-docs",
)
errors = []
for doc in required_docs:
    if not (root / doc).is_file():
        errors.append(f"missing: {doc}")
for name in (*existing_skills, *new_skills):
    p = root / ".agents" / "skills" / name
    sk = p / "SKILL.md"
    meta = p / "agents" / "openai.yaml"
    if not sk.is_file() or (name in new_skills and not meta.is_file()):
        errors.append(f"missing skill entrypoint/metadata: {name}")
        continue
    s = sk.read_text(encoding="utf-8")
    match = re.match(r"\A---\nname:\s*([^\n]+)\ndescription:\s*([^\n]+)\n---\n", s)
    if not match or match.group(1).strip() != name:
        errors.append(f"invalid frontmatter or mismatched name: {name}")
    if "TODO" in s or "[TODO" in s:
        errors.append(f"placeholder remains in: {name}")
root_agents = root / "AGENTS.md"
if root_agents.is_file():
    t = root_agents.read_text(encoding="utf-8")
    for name in new_skills:
        if name not in t:
            errors.append(f"root AGENTS.md does not route: {name}")
if errors:
    print("AI guidance check FAILED:")
    for error in errors:
        print(" -", error)
    sys.exit(1)
print("AI guidance check PASS: 11 skills and supporting docs are discoverable")
