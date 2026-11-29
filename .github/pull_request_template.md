## What and why
<!-- one paragraph; link ADR if a decision was made -->

## Evidence
<!-- build + scripts/test.sh + scripts/lint.sh + scripts/smoke.sh output; before/after numbers
     (scripts/bench.sh) for perf changes -->

## Checklist (docs/CODING_STANDARD.md §10)
- [ ] Geometry in integer nm; units in names; no float in stored geometry
- [ ] Deterministic: seeded RNG, no unordered iteration affecting output
- [ ] Board changed only via commits; no GUI symbols in engine code
- [ ] Zone A code noexcept + allocation-free; Result/ErrorCode returns checked
- [ ] KiCad calls wrapped (Zone B); nothing crosses gRPC/main (Zone C)
- [ ] No direct edits under third_party/kicad (patches/ only, KiCad style, rationale header)
- [ ] m_/s_/k_ prefixes; Const/Ptr suffixes; every NOLINT justified
