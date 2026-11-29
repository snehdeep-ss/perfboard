# ADR-0002: The AI harness is a separate process behind a protobuf API
- Status: accepted; amended 2026-11-29 (the launch: the engine is now handed out, see the amendment)
- Date: 2026-10-11
## Context
The engine links GPL-3 KiCad. Prompts, models and agent logic change weekly and are our private IP.
## Decision
The harness (planning, LLM calls, tools) runs as a separate program and talks to the engine only
through `proto/perfboard/engine/v2/perfboard_engine.proto`. Harness-side tools are described in `proto/perfboard/tools/v1/perfboard_tools.proto`.
## Consequences
+ The harness stays proprietary. Models can be swapped. The engine stays deterministic and testable.
+ ~~Engine-side services run on our servers (SaaS), so the GPL source obligation is not triggered (get legal review before any desktop or on-prem distribution).~~
  No longer true since the launch: see the amendment.
− Every capability needs an API surface. Calls must be coarse-grained and batched.

## Amendment (L1-T11, B467, 2026-11-29): the launch hands the engine out
The launch gives the engine to users as a container image that runs on their own computers. That is a distribution
of the engine, not a service on our servers, so the GPL's source rules apply in full. What the launch does about it:
1. **The engine stays GPL-3.0-or-later**, as before (it is built on KiCad, GPL-3.0-or-later as a combined work).
   Its complete source goes out with each release: a public repository with our code, our patches to KiCad, the
   build scripts and the KiCad commit we build on (a git submodule). The image carries the licence texts, the
   patches and a note of where the source is (`/opt/perfboard/licenses/`).
2. **The API definition (`proto/`) and the MCP adapter (`adapters/mcp/`) are under the Apache License 2.0**, so a
   separate program, the private harness among them, may use the code made from the API. Each folder holds the
   Apache-2.0 text (`LICENSE`); the root `NOTICE` says which part has which licence; there are no licence headers
   in the files. The adapter talks to the engine only over gRPC and uses no KiCad code.
3. **The harness stays a separate, private program**, as this ADR decided: it is not in the image and not in the
   public repository.
4. **The legal review comes right after the first release, not before.** This was the project owner's choice, made
   knowing that this ADR asked for a review before any distribution. The project owner holds it.
