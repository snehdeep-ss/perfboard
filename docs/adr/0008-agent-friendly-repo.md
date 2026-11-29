# ADR-0008: Agent-friendly repo: small visible surface, fast build
- Status: accepted (sparse checkout pending Phase 2)
- Date: 2026-10-11
## Decision
- AI agents work in this repo with `CLAUDE.md` guidance.
- `.claude/settings.json` blocks edits to the submodule and blocks reading irrelevant KiCad areas.
- Phase 2: derive the exact source set from the build and sparse-check-out only that.
- Keep the build engine-only (ccache), plus one full-KiCad CI build as a safety net.
## Consequences
Less noise for agents, faster feedback loops. Patches still get checked against all of KiCad by CI.
