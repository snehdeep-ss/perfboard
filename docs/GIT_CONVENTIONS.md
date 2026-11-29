# Git and repo conventions

## Branching (trunk-based)
- `main` is always buildable, and `scripts/smoke.sh` passes on it.
- Work on short-lived branches (a few days at most), then merge to `main`:

| Prefix | Use |
|---|---|
| `feat/<scope>-<what>` | new capability, e.g. `feat/kernel-headless-commit` |
| `fix/<scope>-<what>` | bug fix |
| `perf/<scope>-<what>` | measured speed or memory work |
| `refactor/<scope>-<what>` | no behaviour change |
| `kicad/<what>` | creating or updating a patch in `patches/` |
| `docs/<what>`, `chore/<what>`, `ci/<what>` | as named |
| `spike/<what>` | throwaway experiment. **Never merged**; write the findings into an ADR or doc instead |

## Commit messages ([Conventional Commits](https://www.conventionalcommits.org))
```
<type>(<scope>): <imperative summary, ≤ 72 chars>

<why this change, not just what. Wrap at 72.>
<for perf: before/after numbers and which board, e.g.
 cm5_minima full DRC 412 ms -> 268 ms (Release, 7 threads)>

Refs: ADR-005
```
- **Types:** `feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `build`, `ci`, `chore`
- **Scopes:** the library or program: `core`, `kicad` (the `src/perfboard/kicad` library), `kernel`,
  `solvers`, `analysis`, `api`, `engine` (`apps/engine`), `bench`; or `proto`, `harness`, `lint`,
  `build`, `docs`. KiCad itself (submodule bumps, `patches/`) is always `build(kicad): ...` with
  "patch" or "submodule" in the summary, so it can't be confused with the library. Freerouting's patches
  (`patches/freerouting/`) are `build(freerouting): ...`.
- **One logical change per commit.** The build must pass at every commit.
- **No AI attribution lines.** No `Co-Authored-By: Claude`, no "Generated with…" footers. The author of record is the human who commits.
- Never commit build output, `*.kicad_prl`, `*-backups/`, `fp-info-cache` (already in `.gitignore`).

## Before a push (`.githooks/pre-push`)
There is no CI server (user, 2026-10-23: no GitHub Actions, it may cost money). The pre-push hook stands in
for it on this machine: the pushed commit must be the one checked out, with nothing uncommitted (a pushed tag
must name that commit, or a commit the remote already has); the proto
must not break what the remote already has (`buf breaking`, rules in `buf.yaml`); the programs must build,
the unit tests pass, the KiCad-free libraries still build without KiCad (`scripts/test-kicad-free.sh
--build-only`, B144) and `scripts/lint.sh` be clean. About 40 s after a task's own checks; the integration
tests and smoke stay each task's gate. A deliberate proto break needs the user's OK and an `ignore_only`
entry with its reason in `buf.yaml`. Never skip the hook (`--no-verify` is forbidden). Log:
`build/pre-push.log`.

## The KiCad submodule
- `third_party/kicad` is pinned to one commit. **Never commit inside the submodule. Never push to upstream KiCad.**
- **Bumping KiCad** is its own commit:
  `build(kicad): bump submodule to <sha> (<date>)`. Follow the upgrade routine (the project's
  roadmap, "Keep KiCad up to date"): bootstrap (every patch still applies), rebuild,
  then test, smoke, DRC cross-check and bench before and after; put the differences in the commit body.

## Patch workflow (`patches/`)
1. Change the file inside `third_party/kicad/`, in **KiCad's code style**, as small as possible.
2. Save it: `git -C third_party/kicad diff -- <files> > patches/NNNN-short-name.patch`
3. Add a header to the patch file: what it does, why we need it, and whether it's upstreamable.
4. Commit the patch file: `build(kicad): add patch NNNN <short name>`.
5. Patches apply in numeric order (`scripts/bootstrap.sh`, idempotent).
6. If a patch gets merged upstream, delete it when bumping past that commit.

**Freerouting's patches** (`patches/freerouting/FR-N-short-name.patch`, D1c-T2b): the same steps on a checkout of the
pinned commit (`SOURCE_COMMIT` in `scripts/get-freerouting.sh`), in Freerouting's code style, saved with `git diff`.
Named "FR-N" so they never mix with KiCad's numbers. `scripts/get-freerouting.sh` applies them in order on a fresh
checkout and builds the jar; a new patch changes the jar, so its pinned sha256 (`JAR_SHA256`, `BUNDLE_SHA256`, and
`SpecctraRouterTest.cpp`'s) changes in the same commit: the script refuses the new jar and prints both new values. A
`patches/freerouting/measure/` holds a measuring patch that the script never applies (D1c-T2c; BACKLOG B85). A
patch that changes Freerouting's libraries or Gradle plugins also needs FR-1's list written again
(`./gradlew --write-verification-metadata sha256 executableJar`, then copied to
`patches/freerouting/FR-1-gradle-verification-metadata.xml`).

## Tags and milestones
- Milestone tags: `m<N>-<milestone-name>` from the project's roadmap: `m0-hello-board`,
  `m1-clean-base`, `m2-safe-edits`, …
- Versioned releases (`v0.1.0`, semver) start once there's an external user.

## Files in the repo
- Small test boards go in `tests/boards/` (created when the first one is added; aim for < 5 MB
  each). Large boards are referenced from `third_party/kicad/demos/`, or later from git LFS or
  object storage.
- Design decisions go in `docs/adr/NNNN-title.md` (template below).

## ADR template
```markdown
# ADR-NNNN: <title>
- Status: proposed | accepted | superseded by ADR-XXXX
- Date: YYYY-MM-DD
## Context
## Decision
## Consequences
```

## Remote
No remote yet. When one is added (a private GitHub repo is suggested), protect `main`: PRs only,
and CI must pass.
