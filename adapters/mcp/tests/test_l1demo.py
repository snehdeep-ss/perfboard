"""L1-D1, the demo page: the sentences taken from the demo page, the kept copy of a transcript and what is
read from it (no engine, no Claude)."""

from __future__ import annotations

import base64
import json
import struct
from pathlib import Path
from typing import Any

import pytest

from d1demo import l1page, l1session, l1transcript
from perfboard_mcp import privacy
from perfboard_mcp.engine import repo_root


def test_sentences_are_the_demo_pages_step_3_word_for_word() -> None:
    sentences = l1session.demo_sentences(l1session.DEMO_PAGE.read_text())
    assert sentences[0] == "Open perfboard-demo/multichannel_mixer.kicad_pcb and tell me what you see."
    assert "Run the full DRC." in sentences
    assert len(sentences) == 5


def test_sentences_only_from_step_3() -> None:
    page = (
        '## 2. x\n**"not this"**\n## 3. Say\n**"one"**\ntext **"inline"** no\n**"two"**\n## 4. y\n**"no"**\n'
    )
    assert l1session.demo_sentences(page) == ["one", "two"]
    with pytest.raises(l1session.DemoPageError):
        l1session.demo_sentences("## 3. nothing here\n")


def test_user_message_is_one_stream_json_line() -> None:
    line = l1session.user_message('Say "hi"')
    assert "\n" not in line
    assert json.loads(line)["message"]["content"][0]["text"] == 'Say "hi"'


def test_session_has_only_perfboards_tools_and_no_inherited_ids(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("CLAUDE_CODE_SESSION", "x")
    monkeypatch.setenv("ANTHROPIC_API_KEY", "x")
    environment = l1session.session_environment()
    assert not any(key.startswith(("CLAUDE", "ANTHROPIC")) for key in environment)
    assert environment["MCP_TOOL_TIMEOUT"] == "1800000"
    command = l1session.claude_command(l1session.DEMO_PAGE)
    assert command[command.index("--tools") + 1] == ""
    assert command[command.index("--allowedTools") + 1] == "mcp__perfboard"
    assert "--strict-mcp-config" in command
    assert command[command.index("--setting-sources") + 1] == ""
    assert "--model" not in command  # the CLI's default model


# A PNG's first 33 bytes (signature and size: 30 x 20), enough for the page to read its size.
_PNG = base64.b64encode(
    b"\x89PNG\r\n\x1a\n" + b"\0\0\0\rIHDR" + struct.pack(">II", 30, 20) + bytes(9)
).decode()


def _transcript() -> list[str]:
    events = [
        {"type": "system", "subtype": "init", "session_id": "S1", "cwd": "/home/someone/x",
         "model": "claude-test", "claude_code_version": "9.9", "apiKeySource": "none", "tools": []},
        {"type": "rate_limit_event", "rate_limit_info": {"resetsAt": 1}},
        {"type": "assistant", "session_id": "S1", "uuid": "u1", "message": {"id": "msg_a", "content": [
            {"type": "text", "text": "Opening it."},
            {"type": "tool_use", "id": "toolu_1", "name": "mcp__perfboard__open_board",
             "input": {"name": "b.kicad_pcb"}}]}},
        {"type": "user", "session_id": "S1", "message": {"content": [
            {"type": "tool_result", "tool_use_id": "toolu_1",
             "content": [{"type": "text", "text": "opened b.kicad_pcb in /home/someone/proj"}]}]}},
        {"type": "assistant",
         "message": {"id": "msg_b", "content": [{"type": "text", "text": "It has 2 layers."}]}},
        {"type": "result", "subtype": "success", "session_id": "S1", "total_cost_usd": 0.5,
         "usage": {"input_tokens": 10, "output_tokens": 5}},
        {"type": "system", "subtype": "init", "session_id": "S1", "model": "claude-test"},
        {"type": "assistant", "message": {"id": "msg_c", "content": [
            {"type": "tool_use", "id": "toolu_2", "name": "mcp__perfboard__picture", "input": {}},
            {"type": "tool_use", "id": "toolu_3", "name": "Bash", "input": {"command": "ls"}}]}},
        {"type": "user", "message": {"content": [
            {"type": "tool_result", "tool_use_id": "toolu_2", "content": [
                {"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": _PNG}},
                {"type": "text", "text": "a picture"}]},
            {"type": "tool_result", "tool_use_id": "toolu_3", "is_error": True, "content": "no such tool"}]}},
        {"type": "result", "subtype": "success", "total_cost_usd": 0.75,
         "usage": {"input_tokens": 20, "output_tokens": 7}},
    ]  # fmt: skip
    return [json.dumps(event) for event in events]


_TURNS = [
    {"sentence": "Open it.", "sent_s": 0.0, "ended": "result", "ended_s": 5.0},
    {"sentence": "Show me.", "sent_s": 6.0, "ended": "result", "ended_s": 9.0},
]


def _kept() -> list[dict[str, object]]:
    lines = _transcript()
    kept, _ = l1transcript.keep(lines, [float(n) for n in range(len(lines))], words=["secret-project"])
    return kept


def test_kept_copy_has_no_session_ids_rate_limits_or_home_folders() -> None:
    lines = _transcript()
    kept, counts = l1transcript.keep(lines, [float(n) for n in range(len(lines))])
    text = json.dumps(kept)
    assert "S1" not in text and "u1" not in text and "msg_a" not in text and "toolu_1" not in text
    assert "rate_limit" not in text and "resetsAt" not in text
    assert "/home/someone" not in text and "apiKeySource" not in text
    assert kept[0] == {"type": "system", "subtype": "init", "model": "claude-test",
                       "claude_code_version": "9.9", "tools": [], "at_s": 0.0}  # fmt: skip
    assert kept[1]["at_s"] == 2.0  # the rate-limit line (1) is dropped; times stay each line's own
    assert counts["rate-limit lines dropped"] == 1 and counts["IDs given a stand-in"] >= 6


def _one(event: dict[str, Any], words: list[str] | None = None) -> dict[str, Any]:
    kept, _ = l1transcript.keep([json.dumps(event)], [1.0], words or [])
    return kept[0]


def test_kept_copy_gives_ids_stand_ins_as_keys_too_and_keeps_tool_arguments() -> None:
    event = {"type": "assistant",
             "message": {"id": "msg_01Ab", "content": [{"type": "tool_use", "id": "toolu_01Xy", "name": "t",
                         "input": {"id": "R5", "signature": "kept", "session_id": "an argument"}}]},
             "wire_tool_inputs": {"toolu_01Xy": {"id": "R5", "signature": "kept"}},
             "tool_use_meta": [{"id": "toolu_01Xy"}]}  # fmt: skip
    kept = _one(event)
    text = json.dumps(kept)
    assert "toolu_" not in text and "msg_" not in text
    block = kept["message"]["content"][0]
    assert block["input"] == {"id": "R5", "signature": "kept", "session_id": "an argument"}
    assert kept["wire_tool_inputs"] == {block["id"]: {"id": "R5", "signature": "kept"}}
    assert kept["tool_use_meta"] == [{"id": block["id"]}]


def test_kept_copy_drops_the_second_copy_of_a_picture_and_the_thinking_signature() -> None:
    picture = {"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": "AAAA"}}
    kept = _one({"type": "user",
                 "message": {"content": [
                     {"type": "tool_result", "tool_use_id": "toolu_9", "content": [picture]}]},
                 "tool_use_result": {"content": [picture]},
                 "thinking": {"type": "thinking", "thinking": "", "signature": "sealed"}})  # fmt: skip
    assert kept["message"]["content"][0]["content"][0]["source"]["data"] == "AAAA"
    assert "AAAA" not in json.dumps(kept["tool_use_result"]) and "sealed" not in json.dumps(kept)


def test_kept_copy_scrubs_extra_words_and_keeps_picture_bytes() -> None:
    kept = _one({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "t",
                 "content": [{"type": "text", "text": "on secret-project now"},
                             {"type": "image", "source": {"data": "secret-project"}}]}]}},
                ["secret-project"])  # fmt: skip
    blocks = kept["message"]["content"][0]["content"]
    assert blocks[0]["text"] == "on <private> now"
    assert blocks[1]["source"]["data"] == "secret-project"


def test_kept_copy_scrubs_this_machines_home(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(privacy, "home_folder", lambda: "/opt/me")
    assert _one({"type": "x", "path": "/opt/me/a"})["path"] == "~/a"


def test_read_pairs_calls_with_answers_by_turn() -> None:
    session = l1transcript.read(_kept(), _TURNS)
    assert session.model == "claude-test" and session.claude_code_version == "9.9"
    assert session.ready_s == 0.0
    first, second = session.turns
    assert [type(step).__name__ for step in first.steps] == ["Said", "ToolCall", "Said"]
    call = first.tool_calls[0]
    assert call.name == "open_board" and call.arguments == {"name": "b.kicad_pcb"}
    assert call.answer == "opened b.kicad_pcb in <home>/proj"
    assert call.asked_s == 2.0 and call.answered_s == 3.0 and call.seconds == 1.0
    picture, bash = second.tool_calls
    assert picture.pictures == [("image/png", _PNG)] and picture.answer == "a picture"
    assert bash.is_error and bash.answer == "no such tool"
    assert session.other_tools == ["Bash"]


def test_read_turn_costs_from_the_running_total_and_sums_tokens() -> None:
    session = l1transcript.read(_kept(), _TURNS)
    assert [turn.cost_usd for turn in session.turns] == [0.5, 0.25]
    assert session.cost_usd == 0.75
    assert session.tokens["input_tokens"] == 30 and session.tokens["output_tokens"] == 12


def test_read_a_turn_with_no_result() -> None:
    kept = _kept()[:2]  # the session stopped after the first call (the rate-limit line is not kept)
    turns = [dict(_TURNS[0], ended="time limit"), _TURNS[1]]
    session = l1transcript.read(kept, turns)
    first = session.turns[0]
    assert first.ended == "time limit" and first.cost_usd is None
    assert first.tool_calls[0].answered_s is None and first.tool_calls[0].seconds is None
    assert session.cost_usd is None


def test_private_hits_names_kinds_not_words() -> None:
    text = "x secret y /home/bob/z 123e4567-e89b-12d3-a456-426614174000 toolu_01AbCdEfGh"
    assert l1transcript.private_hits(text, ["secret", ""]) == {
        "word 1": 1, "a home folder": 1, "a UUID": 1, "an API ID": 1}  # fmt: skip
    assert l1transcript.private_hits("clean", ["secret"]) == {}


def test_markdown_renders_claudes_marks_and_escapes_the_rest() -> None:
    text = (
        "## Head\n- **one** `a<b`\n  - inner\n- two\n\n"
        "| x | y |\n|---|---|\n| 1 | <i>2</i> |\n\nplain <script>"
    )
    out = l1page.markdown(text)
    assert "<h4>Head</h4>" in out and "<b>one</b>" in out and "<code>a&lt;b</code>" in out
    assert "<ul><li><b>one</b> <code>a&lt;b</code></li><ul><li>inner</li></ul><li>two</li></ul>" in out
    assert "<td>&lt;i&gt;2&lt;/i&gt;</td>" in out and "<th>x</th>" in out and "---" not in out
    assert "<script>" not in out and "&lt;script&gt;" in out


def _violation(kind: str, severity: str, text: str, x: float = 1.0) -> dict[str, object]:
    return {"type": kind, "severity": severity, "description": text,
            "items": [{"description": "Zone [GND]", "pos": {"x": x, "y": 2.0}}]}  # fmt: skip


_REPORT = {"kicad_version": "9.0.9", "unconnected_items": [],
           "violations": [_violation("connection_width", "warning", "too narrow"),
                          _violation("connection_width", "warning", "too narrow"),
                          _violation("lib_footprint_issues", "warning", "no library"),
                          _violation("clearance", "error", "too close", 5.0)]}  # fmt: skip
_OPENED = {
    "opens": True,
    "footprints": 3,
    "tracks": 7,
    "arcs": 0,
    "vias": 2,
    "zones": 1,
    "filled_polygons": 1,
}


def test_kicad_check_reads_kicads_own_output() -> None:
    kicad = l1page.kicad_check(_REPORT, _OPENED)
    assert kicad["version"] == "9.0.9" and kicad["opens"] and kicad["counts"]["tracks"] == 7
    assert kicad["by_type"] == {"clearance (error)": 1, "connection_width (warning)": 2,
                                "lib_footprint_issues (warning)": 1}  # fmt: skip
    assert kicad["errors"] == 1 and kicad["unconnected"] == 0 and kicad["library_message"] == "no library"
    assert kicad["connection_width_spots"] == ["too narrow at (1.0, 2.0) mm, item: Zone [GND]"]


def test_drc_counts_reads_perfboards_answer() -> None:
    answer = "DRC: 0 errors, 3 warnings\n- silk_over_copper: 2 (warning)\n- connection_width: 1 (warning)"
    assert l1page.drc_counts(answer) == {"silk_over_copper (warning)": 2, "connection_width (warning)": 1}


def _session_folder(folder: Path) -> Path:
    folder.mkdir()
    (folder / "transcript.jsonl").write_text("".join(json.dumps(e) + "\n" for e in _kept()))
    (folder / "turns.json").write_text(json.dumps(_TURNS))
    facts = {
        "ran_utc": "2026-11-19T18:20:36Z", "commit": "abcdef0123", "image": "img:1", "image_bytes": 1,
        "image_pull_gzip_bytes": 1, "image_check": "ok", "asked": "a", "came_out": "b",
        "notes": [{"turn": 2, "kind": "wrong", "text": "it said <x>"}], "not_shown": ["n"],
        "folder_steps": [{"line": "IMAGE demo", "output": "out", "exit": 0, "seconds": 1.0}],
    }  # fmt: skip
    (folder / "facts.json").write_text(json.dumps(facts))
    (folder / "kicad-drc.json").write_text(json.dumps(_REPORT))
    (folder / "kicad-open.json").write_text(json.dumps(_OPENED))
    (folder / "claude-err.txt").write_text("")
    (folder / "exit.json").write_text('{"claude_exit_code": 0}')
    return folder


def test_page_shows_every_turn_call_and_picture_once(tmp_path: Path) -> None:
    out = l1page.page(_session_folder(tmp_path / "session"))
    assert out.count('class="you"') == 2 and out.count('class="tool') == 3
    assert "Open it." in out and "open_board" in out
    assert out.count(f"base64,{_PNG}") == 1 and "aspect-ratio: 30 / 20" in out
    assert out.count('class="pic pic-1"') == 2  # in turn 2 and in "before"
    assert '<a href="#turn-2">turn 2</a>' in out and "it said &lt;x&gt;" in out
    assert "1 thing Claude or perfboard said were wrong" in out and "Turn 1: 1 tool call;" in out
    assert "KiCad 9.0.9 opened it: 3 parts, 7 tracks and 2 vias" in out
    assert "<title>perfboard demo session</title>" in out and "<script" not in out and "http" not in out
    assert "claude-test" in out and "$0.75" in out and "claude_exit_code" in out
    assert l1transcript.private_hits(out, ["S1", "msg_a"]) == {}


def test_after_picture_is_the_last_picture_turns_first(tmp_path: Path) -> None:
    """L1-D3: a last turn with two pictures (the whole board, then one layer) shows the first as "after"."""
    other = base64.b64encode(base64.b64decode(_PNG) + b"x").decode()
    session = l1transcript.Session("m", "v", [l1transcript.Turn("a", 0.0), l1transcript.Turn("b", 1.0)], [])
    session.turns[0].steps.append(l1transcript.ToolCall("picture", {}, 0.1, pictures=[("image/png", _PNG)]))
    for data in (other, _PNG):
        session.turns[1].steps.append(
            l1transcript.ToolCall("picture", {}, 1.1, pictures=[("image/png", data)])
        )
    pictures = l1page.Pictures()
    out = l1page._before_after(session, pictures)
    assert 'class="pic pic-1"' in out and 'class="pic pic-2"' in out
    assert pictures.numbers[other] == 2 and "(turn 2)" in out


def test_page_header_states_the_image_id_time_and_cost(tmp_path: Path) -> None:
    """L1-D3: the header says the image's ID, the session's time and Claude Code's cost estimate; a run whose
    counts differ from the demo page's says so in its own words, not the default line."""
    folder = _session_folder(tmp_path / "session")
    plain = l1page.page(folder)
    assert "image ID" not in plain
    assert "It took 9.0 s from the first sentence to the last answer and cost $0.75 by Claude Code" in plain
    assert "Every count the demo page expects came out as expected." in plain
    facts = json.loads((folder / "facts.json").read_text())
    facts["image_id"] = "0123456789abcdef0123"
    facts["as_expected"] = "The open's DRC gave 22 errors, not the page's 24."
    (folder / "facts.json").write_text(json.dumps(facts))
    out = l1page.page(folder)
    assert "<code>img:1</code> (image ID <code>0123456789ab</code>)," in out
    assert "The open&#x27;s DRC gave 22 errors, not the page&#x27;s 24." in out
    assert "came out as expected" not in out


def test_page_folds_the_run_before_with_what_changed(tmp_path: Path) -> None:
    """L1-D2: the run before is folded after the notes: what changed (by hand), its result lines and its
    notes, whose turns are not links (its turns are not on the page); no second copy of a picture."""
    newest = _session_folder(tmp_path / "session")
    facts = json.loads((newest / "facts.json").read_text())
    facts["since_earlier"] = ["warnings now come with their places"]
    facts["library_note"] = "from the demo's own library"
    (newest / "facts.json").write_text(json.dumps(facts))
    first = _session_folder(tmp_path / "session-1")
    second = _session_folder(tmp_path / "session-2")
    older_facts = json.loads((second / "facts.json").read_text())
    older_facts["since_earlier"] = ["the save answer names its folder"]
    (second / "facts.json").write_text(json.dumps(older_facts))
    _session_folder(tmp_path / "session-x")  # not a run's number: never folded
    assert l1page.earlier_runs(tmp_path) == [second, first]  # the newest first
    alone = l1page.page(newest)
    out = l1page.page(newest, [second, first])
    assert 'id="earlier"' not in alone and 'href="#earlier"' not in alone
    assert "library warnings (from the demo&#x27;s own library)." in alone  # the run's own note on them
    assert 'The demo ran twice before; those runs are <a href="#earlier">folded further down</a>' in out
    assert "The demo ran once before; that run is" in l1page.page(newest, [first])
    assert "<li>warnings now come with their places</li>" in out
    assert out.index("<code>docs/demo/l1/session-2/</code>") < out.index(
        "<code>docs/demo/l1/session-1/</code>"
    )
    second_fold = out.split("<h3>", 2)[1]  # the newest earlier run first
    assert "What changed since the run before it: open" in second_fold
    assert "<li>the save answer names its folder</li>" in second_fold
    means = "In that run's notes, <code>session/</code> means <code>docs/demo/l1/session-2/</code>"
    assert means in second_fold
    assert "see the list below" not in second_fold
    first_fold = out.split("<h3>", 2)[2]
    assert "What changed since the run before it" not in first_fold  # the first run has none
    ten = _session_folder(tmp_path / "session-10")
    assert l1page.earlier_runs(tmp_path) == [ten, second, first]  # by number, not by name
    fold = out.split('id="earlier"', 1)[1].split("<h2", 1)[0]
    assert "That run's result in five lines: open" in fold and "listed in the next fold" in fold
    assert "(turn 2) it said &lt;x&gt;" in fold and 'href="#turn-2"' not in fold
    assert out.count(f"base64,{_PNG}") == 1


@pytest.mark.skipif(
    not (repo_root() / "docs" / "demo").is_dir(),  # keyed on the folder: a renamed page here still fails
    reason="docs/demo/ is not in this tree (the public tree leaves it out)",
)
def test_main_rebuilds_the_committed_page_byte_for_byte(tmp_path: Path) -> None:
    out = tmp_path / "index.html"
    assert l1page.main(["--out", str(out)]) == 0
    assert out.read_bytes() == (l1page.PAGE_DIR / "index.html").read_bytes()
