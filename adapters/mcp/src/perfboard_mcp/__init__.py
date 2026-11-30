"""perfboard's MCP adapter (D1-T16): lets an AI agent (Claude Code, Claude Desktop, ...) drive the engine.

A separate program outside the GPL engine (ADR-0002, ADR-0017): it only talks to `perfboard-engine serve` over
gRPC. License pending: it follows the proto's, which is not decided yet (BACKLOG B30).
"""

# perfboard's version label (L1-T10): the same as pyproject.toml's and the engine's (the root CMakeLists.txt,
# PERFBOARD_VERSION); tests/test_version.py fails if they differ.
__version__ = "0.2.0"
