# ADR-0006: The AI never reads raw design files
- Status: accepted
- Date: 2026-10-11
## Context
KiCad S-expressions (and Horizon's JSON) are huge, ID-heavy and token-expensive.
## Decision
Files are stored in native KiCad format. The engine produces compact, name-based "AI views": ref
designators, mm units, the relevant region only, and problems summarized with hints.
## Consequences
+ Far fewer tokens and fewer reference mistakes. − We have to design and maintain the view schema.
