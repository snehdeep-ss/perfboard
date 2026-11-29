# ADR-0017: The MCP adapter: a small Python program in adapters/mcp/, outside the engine
- Status: accepted (2026-11-02, D1-T19, D1's close-out); proposed 2026-10-26 (D1-T16)
- Date: 2026-10-26

## Context
D1 ends with an AI driving perfboard (exit checks 18–20): an agent such as Claude Code must open a board, place it,
route it, check it and see it. Agents speak MCP (the Model Context Protocol); the engine speaks gRPC
(`proto/perfboard/engine/v2/perfboard_engine.proto`). The real harness (M8a, BACKLOG B31) is still to come and its
home is open; the proto's license is open too (B30). Something small must bridge the two now (B82), without
pulling the AI side into the GPL engine (ADR-0002).

## Decision
1. **A separate Python program, `adapters/mcp/`.** It talks to `perfboard-engine serve` only over gRPC (a Unix
   socket), with code generated from `proto/` (never written by hand, CODING_STANDARD §5); it links and imports
   nothing of the engine. A new top-level `adapters/` folder, not `harness/`: the harness's home is open, and this
   adapter is small enough to move there unchanged. **License pending** until B30 is decided; its files say so.
2. **Python 3.12, `uv`, no sudo.** `scripts/mcp-setup.sh` makes the venv from `uv.lock` (the official `mcp` SDK,
   `grpcio`, `protobuf`; dev: `grpcio-tools`, `mypy-protobuf`, `pytest`, `ruff`, `mypy`) and generates the code into
   `adapters/mcp/build/gen/`. `ruff` and `mypy --strict` run in `scripts/lint.sh`, the unit tests in
   `scripts/test.sh`, the scripted MCP session in `scripts/smoke.sh`, each once the venv exists.
3. **Stdio, its own engine.** An MCP client starts `run.sh`; the adapter starts its own `serve` on a socket in a
   private temporary folder, with `setpriv --pdeathsig TERM` so the engine stops with it, and stops it on exit
   (`--engine <address>` uses a running one). Boards come only from one folder (`--board-root`). (The user's
   answers to D1-T16 Q1, Q2.)
4. **13 tools, small answers.** Names, millimetres and degrees as the AI views (`docs/design/ai-views.md`); every
   text answer at most 4 KB; pictures as MCP images, 1,200 px by default (Q3); refusals as tool errors carrying
   the engine's code and hint. `--tools plain` keeps 10 (no search, router or pictures) for the head-to-head.
   The list: `docs/design/mcp-tools.md`.
5. **Two rules the engine doesn't have.** `undo` counts the changes made through the adapter (the engine's undo
   goes to a revision and is itself one). `route_board`'s `auto` starts from an empty board if any part moved
   since the board's tracks were made, else it keeps them (Q4; the engine's own fix is B155). "Made" means when
   the board was opened, or by the last route: a second route keeps the first one's tracks. The adapter keeps
   that placement for each change, so an undo past a route brings the older one back.

## Consequences
- Any MCP agent can use perfboard today; the engine stays the only place that changes a board.
- The adapter is a second language in the repo, with its own lint and tests; the proto is its contract.
- Until B30 is decided, the adapter can't be published apart from the repo under another license.
- Placement and routing run for seconds to minutes: the adapter sends MCP progress, and a client's tool time-out
  may need raising (`MCP_TOOL_TIMEOUT` in Claude Code).
- **At acceptance (2026-11-02):** the user drove it live from Claude Code (D1-T16b, its fixes in `6692b93`); the same
  folder now also holds the head-to-head runner (`src/headtohead/`, D1-T17) and D1's demo (`src/d1demo/`, D1-T18),
  which reach the engine the same way, over gRPC. Still the user's: the Claude Desktop check on Windows (B166).
