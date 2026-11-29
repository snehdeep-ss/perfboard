"""The router's public name (BACKLOG B687, the user's decision of 2026-11-19).

In every text a user or their AI reads, perfboard's own router is called "perfboard's in-house router".
"Loom" is the internal name: it stays in code, plans, traces, count sheets and the engine's own identifiers
(the `router` value "loom" of a route job, the journal).

Two things live here:
  - the `router` argument of `route_board`: the public value "in-house" and the old value "loom" (still
    accepted, so scripts and saved runs keep working) both mean the same router, and `engine_router` turns
    either into the engine's name;
  - `public_words`: the engine's own sentences that name the router, said in the public name. It is an
    exact-phrase map, one entry for each sentence the engine writes. It is never a search-and-replace over
    the word, because a board may have a net or a part called LOOM.
"""

from __future__ import annotations

from typing import Final

PUBLIC_NAME = "perfboard's in-house router"
SHORT_NAME = "the in-house router"

# The `router` argument's public value; the engine's name for the same router stays accepted.
IN_HOUSE: Final = "in-house"
ENGINE_NAME: Final = "loom"
FREEROUTING: Final = "freerouting"


def engine_router(router: str) -> str:
    """The engine's name for the router a caller asked for: "in-house", "loom" and "" (leave it out) are the
    one router; "freerouting" is the other. Anything else is returned as it came: the engine refuses it."""
    return ENGINE_NAME if router in ("", IN_HOUSE, ENGINE_NAME) else router


def accept_old_spelling(value: object) -> object:
    """A pydantic "before" step for the `router` argument: the old value "loom" is read as "in-house", so the
    argument's schema (and so the AI) names only the public value."""
    return IN_HOUSE if value == ENGINE_NAME else value


# Each sentence the engine writes that holds the name, as it is written (src/perfboard/kernel/, api/,
# kicad/DetailRouter.cpp), and the same in the public name. Only the ones a tool answer, an error or a
# progress line can carry: the engine's own flags and trace text stay as they are.
_ENGINE_PHRASES: tuple[tuple[str, str], ...] = (
    # refusals (kernel/SessionLoom.cpp, SessionRouting.cpp, kicad/DetailRouter.cpp)
    ("Loom can't hold the board's own copper: ", f"{PUBLIC_NAME} can't hold the board's own copper: "),
    (
        "Loom keeps or clears the board's own tracks, but never rips them up",
        f"{PUBLIC_NAME} keeps or clears the board's own tracks, but never rips them up",
    ),
    (
        "Loom never rips up the board's own tracks",
        f"{PUBLIC_NAME} never rips up the board's own tracks",
    ),
    ("KiCad can't take Loom's tracks in: ", f"KiCad can't take {SHORT_NAME}'s tracks in: "),
    (
        "a Loom run must keep or clear the board's tracks",
        f"a run of {SHORT_NAME} must keep or clear the board's tracks",
    ),
    # why a track can't be kept (kernel/LoomTracks.cpp); the net's name in quotes is data: not touched
    (" can't be held by Loom's copper store", f" can't be held by {SHORT_NAME}'s copper store"),
    (" is on a net Loom doesn't know", f" is on a net {SHORT_NAME} doesn't know"),
    (" is on a layer Loom can't route", f" is on a layer {SHORT_NAME} can't route"),
    # stops (kernel/SessionLoom.cpp)
    ("cancelled while Loom was drawing", f"cancelled while {SHORT_NAME} was drawing"),
    ("Loom passed the job's time budget", f"{PUBLIC_NAME} passed the job's time budget"),
    # internal errors (kernel/Session.cpp, SessionLoom.cpp)
    ("a dry run or Loom's thermal check could not", f"a dry run or {SHORT_NAME}'s thermal check could not"),
    ("Loom's thermal check: the trial import", f"{SHORT_NAME}'s thermal check: the trial import"),
    # the job's own progress line and summary (api/EngineServiceJobs.cpp, RouteMapping.cpp)
    ("copy, Loom's drawing, import", f"copy, {SHORT_NAME}'s drawing, import"),
    (
        "the time budget cut Loom's rip-up passes short",
        f"the time budget cut {SHORT_NAME}'s rip-up passes short",
    ),
    # hints that name the `router` value (kernel/SessionRouting.cpp)
    (
        'router is "loom" (the default) or "freerouting"',
        'router is "in-house" (the default) or "freerouting"',
    ),
    ('router: "loom" keeps to the allowed layers', 'router: "in-house" keeps to the allowed layers'),
    ("loom_fallback: Freerouting has no fallback", "the fallback: Freerouting has no fallback"),
    (
        'leave loom_fallback out, or use router "loom"',
        'leave the fallback out, or use router "in-house"',
    ),
    ("(Loom's safety stop is time_budget_ms)", f"({SHORT_NAME}'s safety stop is time_budget_ms)"),
    ("in the order Loom should try them", f"in the order {SHORT_NAME} should try them"),
)


def public_words(text: str) -> str:
    """`text`, an engine sentence, with the router said in its public name: each phrase of the map."""
    for engine_words, public in _ENGINE_PHRASES:
        text = text.replace(engine_words, public)
    return text
