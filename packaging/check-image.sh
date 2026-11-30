#!/usr/bin/env bash
# Proves one perfboard image (L1-T5; L1-T12 runs it again on a clean machine). Every run of the image has
# --network none. Checks, in order:
#   1. the image's size, unpacked and as a pull would carry it (gzip), and its labels
#   2. no network inside: the only interface is lo
#   3. `engine hello` on the board, with the folder mounted read-only
#   4. one MCP session the way Claude starts it (packaging/mcp_check.py): open, place, route, DRC, physics,
#      picture, save_board, and a route that names Freerouting (it must fail with the plain "not in this build" answer
#      and change nothing); its tools and instructions name no schematic (0.2.0: they come only with the switch);
#      4b, with BASELINE_IMAGE: the tool list (names, descriptions, arguments) and the instructions are those of the
#      baseline image (0.1.0's), byte for byte
#   5. the version: the image's label, its VERSION file and the saved journal name the same engine commit
#   6. the owner of the saved files is the owner of the folder: as the tool runs it by default, and as other user ids
#   7. the mounted folder is otherwise unchanged (sha256 of every file), and no KiCad lock file is left; also
#      with KiCad's two lock files held through a whole session, as KiCad holds them (7b: they stay as they were)
#   8. the licences found in the image, and a copyright file for every installed package; 8b: KiCad's licence files
#      and those of every library in KiCad's thirdparty/ at the image's pin, byte for byte (kicad-licences.sh check)
#   9. starting and stopping: no mount (a plain line, exit 2), stdin closed, `stop` on a running session, and the
#      switched user's process (no way back to root: NoNewPrivs 1, no capabilities in its bounding set)
#  10. `doctor` (L1-T6), the command a user types: all ok with the project mounted (exit 0, every file's sha256 and
#      every folder's name as before); no mount (exit 1, one clear FAIL line with its fix); a read-only mount (exit 1, a clear FAIL line, the
#      folder as it was); a folder of another user id (all ok); and no output names this machine's user, host
#      or folders, a home folder, the build checkout or the container's host name (DOCTOR_WORDS runs the step
#      against a doctor made to misbehave)
#  11. `demo` (B686), the command a user types: in an empty mounted folder it writes `perfboard-demo/` (exit 0), exactly
#      the pinned demo's files (names and bytes) and all of them as the folder's owner (also for a folder of another
#      user id; the mounted folder then holds nothing else); a second run is refused (exit 1) and changes nothing; so
#      are a folder with a link of that name, no mount and a read-only mount; extra words for `demo` are refused (exit
#      2, nothing written); the image's demo files are exactly the expected list; the MCP session (open, route, save)
#      then works on the copied board and leaves it byte for byte as it was; the licence notes name the demo; no output names this machine
#      The engine's own words (B823): `engine --version`, `IMAGE version` and the adapter's `IMAGE --version` each print
#      the label's version, the engine's commit, KiCad's pin and the source address of the VERSION file; and the
#      adapter's fix words in the image are "pull the image again".
#  13. the schematic part (0.2.0), run before 12: both programs' libraries all found in the image (ldd), and one MCP
#      session with the switch (`IMAGE mcp --schematic`): KiCad's demo project of the folder opened read only, its
#      ERC and a picture; then a new schematic, two changes by meaning, its ERC, a layout, a sheet, a picture and
#      save_schematic; the saved project (its .kicad_sch and .kicad_pro) is there and every saved path is the folder
#      owner's (also for a folder of another user id), the folder is otherwise unchanged and no lock file is left;
#      doctor, `version` and `--version` say the schematic part is here
#  12. no name of the build machine (B495, L1-F4): packaging/scan-image.sh (fails closed): `grep -a` over every file's
#      contents, every file name and link target, the labels and the history finds 0 hits for the build machine's
#      home folder and its user name (the strings come from FORBID or the build's own record
#      build/image/<commit>/build-machine.txt; never from this file)
# Usage: packaging/check-image.sh IMAGE [OUT_DIR]   (OUT_DIR default: build/image-check/<image tag>)
#   CONTAINER_TOOL   podman (the default) or docker
#   CHECK_PYTHON     a Python with the `mcp` package (default: the adapter's venv, adapters/mcp/.venv)
#   BOARD_DIR        the project folder to copy and mount (default: KiCad's multichannel demo)
#   BOARD            the board's file in it (default: multichannel_mixer.kicad_pcb)
#   DEMO_DIR         the pinned demo that step 11's copy must equal (default: KiCad's multichannel demo)
#   FORBID           step 12's strings to look for, one per line (default: the lines of the build's own record,
#                    build/image/<the image's commit>/build-machine.txt, which make-image.sh writes)
#   BASELINE_IMAGE   step 4b's image to compare the tool list with (the last release's, for example 0.1.0's)
#   BASELINE_TOOLS   instead: that image's tool list as `mcp_check.py --steps tools` wrote it (a .jsonl file), for a
#                    machine that no longer holds the image; with neither, step 4b is skipped and the report says so
# Out: OUT_DIR/report.md and each step's raw output. Exit 1 if any check failed. OUT_DIR is emptied first, so it
# must be under the repo's build/ or hold an earlier report.md.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
IMAGE="${1:?usage: packaging/check-image.sh IMAGE [OUT_DIR]}"
OUT="$(realpath -m "${2:-$ROOT/build/image-check/${IMAGE##*:}}")"
TOOL="${CONTAINER_TOOL:-podman}"
PY="${CHECK_PYTHON:-$ROOT/adapters/mcp/.venv/bin/python}"
BOARD_DIR="${BOARD_DIR:-$ROOT/third_party/kicad/demos/multichannel}"
BOARD="${BOARD:-multichannel_mixer.kicad_pcb}"
PROJECT="$(basename "$BOARD_DIR")"
DEMO_DIR="${DEMO_DIR:-$ROOT/third_party/kicad/demos/multichannel}"
# Another user id for check 6: no account on this machine has it.
OTHER_UID=12345

failed=0
report="$OUT/report.md"

note() {
  echo "$*" | tee -a "$report"
}
fail() {
  note "FAIL: $*"
  failed=1
}
# The router's public name (B687): no output a user reads holds its internal name ($1 its case, $2 its file).
no_internal_name() {
  local label="$1" file="$2"
  # The word alone, in any case ("Loom's", "loom_fallback"; not "Bloom" in a board's data).
  if grep -qiP -- '(?<![[:alnum:]])loom(?![[:alnum:]])' "$file"; then
    fail "$label: the output holds the router's internal name"
  fi
}
# A run of the image with no network.
image_run() {
  "$TOOL" run --rm --init --network none "$@"
}
# What the container saw as the file's owner. Rootless Podman maps user ids: its own view is `podman unshare`'s.
owner_of() {
  if [[ "$TOOL" == podman ]]; then
    podman unshare stat -c %u:%g "$1"
  else
    stat -c %u:%g "$1"
  fi
}
# Remove a folder that may hold files of a mapped user id.
remove_tree() {
  if [[ "$TOOL" == podman ]]; then
    podman unshare rm -rf "$1"
  else
    rm -rf "$1"
  fi
}
# sha256 of every file of a project copy, outside perfboard-out/.
fingerprint() {
  (cd "$1" && find . -name perfboard-out -prune -o -type f -print0 | sort -z | xargs -0 sha256sum)
}
# A fresh copy of the project, as the user's folder.
fresh_copy() {
  remove_tree "$1"
  mkdir -p "$1"
  cp -r "$BOARD_DIR" "$1/$PROJECT"
}
# One MCP session; $1 the folder, $2 the steps (full or save), $3 its log, the rest more words for `run`.
mcp_session() {
  local boards="$1" steps="$2" log="$3"
  shift 3
  local extra=()
  for word in "$@"; do extra+=(--run-arg="$word"); done
  "$PY" "$ROOT/packaging/mcp_check.py" --tool "$TOOL" --image "$IMAGE" --boards "$boards" \
    --board "$PROJECT/$BOARD" --steps "$steps" --out "$log" "${extra[@]}"
}
# The owners of what save_board wrote, beside the folder's own.
saved_owners() {
  local boards="$1" expected
  expected="$(owner_of "$boards")"
  local saved
  saved="$(find "$boards/perfboard-out" -mindepth 1 2> /dev/null)"
  if [[ -z "$saved" ]]; then
    echo "nothing saved"
    return 1
  fi
  local wrong=0 path
  while read -r path; do
    [[ "$(owner_of "$path")" == "$expected" ]] || wrong=$((wrong + 1))
  done <<< "$saved"
  echo "folder owner $expected; $(wc -l <<< "$saved") saved paths; $wrong with another owner"
  [[ $wrong -eq 0 ]]
}

if [[ -e "$OUT" && "$OUT/" != "$ROOT/build/"* && ! -f "$OUT/report.md" ]]; then
  echo "check-image: $OUT is not under $ROOT/build/ and holds no report.md: not emptying it" >&2
  exit 1
fi
[[ -d "$OUT" ]] && remove_tree "$OUT"
mkdir -p "$OUT"
note "# Image check: $IMAGE"
note ""
note "- tool: $("$TOOL" --version); started $(date -u +%Y-%m-%dT%H:%MZ)"
[[ -x "$PY" ]] || { fail "no Python with mcp at $PY (set CHECK_PYTHON)"; exit 1; }

# 1. Size and labels.
size="$("$TOOL" image inspect --format '{{.Size}}' "$IMAGE")" || { fail "no image $IMAGE"; exit 1; }
packed="$("$TOOL" save "$IMAGE" 2> /dev/null | gzip -6 | wc -c)"
note "- size: $size bytes unpacked ($((size / 1000000)) MB); $packed bytes as gzip -6 of \`$TOOL save\` ($((packed / 1000000)) MB, about what a pull downloads)"
revision="$("$TOOL" image inspect --format '{{index .Config.Labels "org.opencontainers.image.revision"}}' "$IMAGE")"
label_version="$("$TOOL" image inspect --format '{{index .Config.Labels "org.opencontainers.image.version"}}' "$IMAGE")"
note "- labels: version $label_version, revision $revision"

# 2. No network.
interfaces="$(image_run --entrypoint cat "$IMAGE" /proc/net/dev | awk -F: 'NR > 2 { gsub(/ /, "", $1); print $1 }' | tr '\n' ' ')"
note "- network interfaces inside: $interfaces"
[[ "$interfaces" == "lo " ]] || fail "an interface other than lo"

# 3. hello on a read-only mount.
fresh_copy "$OUT/hello"
image_run -v "$OUT/hello:/boards:ro" "$IMAGE" engine hello "/boards/$PROJECT/$BOARD" \
  > "$OUT/hello.json" 2> "$OUT/hello.err" || fail "hello: exit $? ($(tail -c 300 "$OUT/hello.err"))"
note "- hello: $(python3 -c 'import json, sys
d = json.load(open(sys.argv[1]))
print("counts", d["counts"], "| DRC by type", d["drc"]["by_type"])' "$OUT/hello.json" 2>&1)"
# KiCad's GUI-side libraries may warn when parts of them are missing (taken out to save space): show any such line.
warnings="$(grep -ciE 'gsettings|pixbuf|occt|icu|xml|gtk|warning' "$OUT/hello.err")"
note "- hello's stderr: $(wc -l < "$OUT/hello.err") lines, $warnings naming gsettings, pixbuf, occt, icu, xml, gtk or a warning"
grep -iE 'gsettings|pixbuf|occt|icu|xml|gtk|warning' "$OUT/hello.err" | head -5 | sed 's/^/    /' >> "$report"

# 4. The MCP session, as the tool runs the image by default (no user option).
boards="$OUT/session"
fresh_copy "$boards"
fingerprint "$boards" > "$OUT/before.sha"
if mcp_session "$boards" full "$OUT/session.jsonl"; then
  note "- MCP session: passed"
else
  fail "MCP session (see session.jsonl)"
fi
python3 - "$OUT/session.jsonl" << 'PY' | tee -a "$report"
import json, sys
for line in open(sys.argv[1]):
    step = json.loads(line)
    text = step.get("text", "").replace("\n", " ")
    pictures = "".join(f" [{p['mime']} {p['bytes']} bytes sha256 {p['sha256'][:12]}]" for p in step.get("pictures", []))
    tools = f" {step['tools']} tools" if "tools" in step else ""
    args = f" {json.dumps(step['arguments'])}" if step.get("arguments") else ""
    error = " ERROR" if step.get("error") else ""
    print(f"  - {step['step']}{args}:{error}{tools} {step['seconds']} s{pictures} {text[:400]}")
    if step["step"] == "end":
        within = "within" if step["seconds"] <= 60 else "OVER"
        print(f"  - the whole session {step['seconds']} s: {within} exit check 5's 60 s; "
              f"board unchanged by the refused route: {step['board_unchanged']}")
PY

# The tools' descriptions and every answer of the session (session.jsonl holds both): no internal name (B687).
no_internal_name "MCP session" "$OUT/session.jsonl"
# The schematic tools come only with the switch (0.2.0): without it no tool and no instruction names a schematic.
# $1 a session's log: prints its tool count, the names of its schematic tools ("-": none), and whether its
# instructions name schematics.
schematic_tools_of() {
  python3 - "$1" << 'PY'
import json, sys
first = json.loads(open(sys.argv[1]).readline())
names = sorted(n for n in first["described"] if "schematic" in n or n in ("run_erc", "render_sheet"))
said = "schematic" in first.get("instructions", "").lower()
print(first["tools"], ",".join(names) or "-", "instructions-name-schematics" if said else "instructions-silent")
PY
}
read -r default_tools default_schematic default_said <<< "$(schematic_tools_of "$OUT/session.jsonl")"
note "- the default session (no switch): $default_tools tools; schematic tools: $default_schematic; $default_said"
if [[ "$default_schematic" != "-" || "$default_said" != instructions-silent ]]; then
  fail "the default session offers a schematic tool or names schematics in its instructions"
fi

# 4b. The same tools and instructions as the baseline image (0.1.0's), when one is named.
# $1 the image, $2 the case's name: lists its tools into tools-$2.jsonl.
tools_only() {
  fresh_copy "$OUT/tools-$2"
  "$PY" "$ROOT/packaging/mcp_check.py" --tool "$TOOL" --image "$1" --boards "$OUT/tools-$2" \
    --board "$PROJECT/$BOARD" --steps tools --out "$OUT/tools-$2.jsonl"
}
baseline_listed() {
  if [[ -n "${BASELINE_TOOLS:-}" ]]; then
    cp "$BASELINE_TOOLS" "$OUT/tools-baseline.jsonl"
  else
    tools_only "$BASELINE_IMAGE" baseline
  fi
}
baseline_name="${BASELINE_IMAGE:-${BASELINE_TOOLS:-}}"
if [[ -z "$baseline_name" ]]; then
  note "- 4b: skipped (no BASELINE_IMAGE or BASELINE_TOOLS)"
elif baseline_listed && tools_only "$IMAGE" image; then
  compared="$(python3 - "$OUT/tools-baseline.jsonl" "$OUT/tools-image.jsonl" << 'PY'
import json, sys
base, ours = (json.loads(open(path).readline()) for path in sys.argv[1:3])
was, now = base["described"], ours["described"]
gone, new = sorted(set(was) - set(now)), sorted(set(now) - set(was))
changed = sorted(name for name in set(was) & set(now) if was[name] != now[name])
same_words = base["instructions"] == ours["instructions"]
same = not (gone or new or changed) and same_words
print("same" if same else "different", f"{len(was)} tools in the baseline, {len(now)} here;",
      f"gone: {gone or 'none'}; new: {new or 'none'}; changed: {changed or 'none'};",
      "instructions", "the same" if same_words else "different")
PY
)"
  note "- 4b, against $(basename "$baseline_name"): $compared"
  [[ "$compared" == same* ]] || fail "4b: the default tool list or instructions differ from the baseline's"
else
  fail "4b: listing the tools of the baseline or of $IMAGE failed (tools-*.jsonl)"
fi

# 5. The version, three ways.
journal="$(find "$boards/perfboard-out" -name '*.journal.jsonl' | head -1)"
journal_commit="$(grep -o '"engine_commit":"[0-9a-f]*"' "$journal" 2> /dev/null | head -1 | cut -d'"' -f4)"
version_file="$(image_run "$IMAGE" version)"
file_commit="$(awk '/^engine_commit:/ { print $2 }' <<< "$version_file")"
note "- version: label revision ${revision:0:12}, VERSION engine_commit $file_commit, saved journal engine_commit ${journal_commit:-none}"
if [[ -z "$journal_commit" || "$journal_commit" != "$file_commit" || "$revision" != "$file_commit"* ]]; then
  fail "the three commits differ"
fi

# 5b. The engine's own words (B823): the same four facts three ways. The VERSION file is the reference.
kicad_commit="$(awk '/^kicad_commit:/ { print $2 }' <<< "$version_file")"
source_line="$(grep -m1 '^source:' <<< "$version_file")"
# $1 the case's name, $2 the text it printed: the version, the engine's commit, KiCad's pin and the source address.
has_four_facts() {
  local label="$1" text="$2" missing=""
  grep -qF -- "perfboard-engine $label_version" <<< "$text" || missing+=" version"
  grep -qF -- "engine commit: $file_commit" <<< "$text" || missing+=" engine-commit"
  grep -qF -- "commit $kicad_commit" <<< "$text" || missing+=" kicad-pin"
  grep -qF -- "$source_line" <<< "$text" || missing+=" source-address"
  if [[ -n "$missing" ]]; then
    fail "$label does not print:$missing"
  fi
}
engine_said="$(image_run "$IMAGE" engine --version)" || fail "engine --version: exit $?"
printf '%s\n' "$engine_said" > "$OUT/engine-version.txt"
has_four_facts "engine --version" "$engine_said"
has_four_facts "IMAGE version" "$version_file"
adapter_said="$(image_run "$IMAGE" --version)" || fail "IMAGE --version: exit $?"
printf '%s\n' "$adapter_said" > "$OUT/adapter-version.txt"
has_four_facts "IMAGE --version" "$adapter_said"
grep -q '^perfboard-mcp ' <<< "$adapter_said" || fail "IMAGE --version does not print the adapter's own line"
# 0.2.0: both say the schematic part is here.
grep -qF "schematic part: here (perfboard-schematic)" <<< "$version_file" ||
  fail "IMAGE version does not say the schematic part is here"
grep -qF "the schematic part is here (perfboard-schematic)" <<< "$adapter_said" ||
  fail "IMAGE --version does not say the schematic part is here"
# An engine that is not there: the fix is in the image's words, not the repo's.
broken="$(image_run -e PERFBOARD_ENGINE=/nonexistent/perfboard-engine "$IMAGE" --version)"
broken_exit=$?
if [[ $broken_exit -ne 1 ]] || ! grep -qxF "Fix: pull the image again." <<< "$broken" || grep -q 'scripts/build.sh' <<< "$broken"; then
  fail "IMAGE --version with no engine: exit $broken_exit, and the fix is not 'pull the image again.'"
fi
note "- the four facts (version $label_version, engine $file_commit, KiCad $kicad_commit, $source_line) in engine --version, IMAGE version and IMAGE --version"

# 6. Owners: the default run, then other user ids.
owners="$(saved_owners "$boards")"
ok=$?
note "- saved files' owner, default run: $owners"
[[ $ok -eq 0 ]] || fail "saved files' owner (default run)"

# 7. The folder otherwise unchanged; no lock file.
fingerprint "$boards" > "$OUT/after.sha"
if diff -q "$OUT/before.sha" "$OUT/after.sha" > /dev/null; then
  note "- mounted folder: $(wc -l < "$OUT/before.sha") files byte-identical outside perfboard-out/"
else
  fail "the mounted folder changed outside perfboard-out/ (diff before.sha after.sha)"
fi
locks="$(find "$boards" -name '*.lck' | wc -l)"
note "- lock files left: $locks"
[[ $locks -eq 0 ]] || fail "a KiCad lock file was left"
note "- saved: $(cd "$boards" && find perfboard-out -type f | sort | tr '\n' ' ')"

# 7b. The same with KiCad holding the project open (exit check 6's last clause, B858). KiCad (at our pin, and
# KiCad 10) holds two lock files while a board is open: `~<name>.kicad_pro.lck` for the project and
# `~<name>.kicad_pcb.lck` for the board, each with a record of who holds it inside (user, host, a token) and an
# exclusive flock(2) on it for as long as KiCad runs. Here both are made that way and held through a whole
# session. What the engine does (src/perfboard/kicad/BoardLoader.hpp; KiCad's SETTINGS_MANAGER::LoadProject and
# LOCKFILE): it finds the project's lock busy, takes the project read-only (it never saves it anyway) and opens
# the board; a lock it does not hold it neither rewrites nor removes; it never locks the board file. It does
# not refuse and does not warn. So the session must pass, the folder (the two lock files too) must be
# byte-identical after it, both locks still held, and no other lock file left.
lock_held() { # $1 a lock file: whether another open of it holds its flock (this test takes none)
  # 75 only when the lock is taken; any other failure of flock (no file, no permission) is not "held".
  flock --exclusive --nonblock --conflict-exit-code 75 "$1" true
  [[ $? -eq 75 ]]
}
held="$OUT/lock-held"
fresh_copy "$held"
held_locks=("$held/$PROJECT/~${BOARD%.kicad_pcb}.kicad_pro.lck" "$held/$PROJECT/~${BOARD%.kicad_pcb}.kicad_pcb.lck")
holders=()
# The holders end with the script, also when it is stopped part way.
end_holders() {
  ((${#holders[@]})) && kill "${holders[@]}" 2> /dev/null
  return 0
}
trap end_holders EXIT
for lock in "${held_locks[@]}"; do
  printf '{"hostname":"their-laptop","token":"%s","username":"kicad-user"}' "$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')" > "$lock"
  # The subshell becomes `sleep` and keeps the locked descriptor; killing it lets the lock go.
  (exec 9< "$lock" && flock --exclusive 9 && exec sleep 900) &
  holders+=($!)
done
for _ in $(seq 50); do
  lock_held "${held_locks[0]}" && lock_held "${held_locks[1]}" && break
  sleep 0.1
done
if ! lock_held "${held_locks[0]}" || ! lock_held "${held_locks[1]}"; then
  fail "lock held: the test could not hold the two lock files"
fi
fingerprint "$held" > "$OUT/lock-held-before.sha"
if mcp_session "$held" full "$OUT/lock-held.jsonl"; then
  note "- MCP session with KiCad's two lock files held: passed"
else
  fail "MCP session with KiCad's lock files held (see lock-held.jsonl)"
fi
still_held=0
for lock in "${held_locks[@]}"; do
  lock_held "$lock" && still_held=$((still_held + 1))
done
end_holders
wait "${holders[@]}" 2> /dev/null
holders=()
trap - EXIT
fingerprint "$held" > "$OUT/lock-held-after.sha"
if diff -q "$OUT/lock-held-before.sha" "$OUT/lock-held-after.sha" > /dev/null; then
  note "- lock held: $(wc -l < "$OUT/lock-held-before.sha") files byte-identical outside perfboard-out/, the two lock files among them"
else
  fail "lock held: the mounted folder changed outside perfboard-out/ (diff lock-held-before.sha lock-held-after.sha)"
fi
locks="$(find "$held" -name '*.lck' | wc -l)"
note "- lock held: $still_held of 2 locks still held after the session; lock files in the folder: $locks (the two held)"
[[ $still_held -eq 2 ]] || fail "lock held: a lock was let go during the session"
[[ $locks -eq 2 ]] || fail "lock held: another lock file was left"
# What the open said: the engine does not warn today, so this is shown, not judged.
note "- lock held, the open's answer: $(python3 -c 'import json, sys
lines = [json.loads(line) for line in open(sys.argv[1])]
opened = [line for line in lines if line.get("step") == "open_board" and line.get("arguments")]
text = opened[0]["text"] if opened else "no open recorded"
said = "names a lock" if "lock" in text.lower() else "says nothing of a lock"
print(said + ": " + " ".join(text.split())[:300])' "$OUT/lock-held.jsonl" 2>&1)"
no_internal_name "MCP session, lock held" "$OUT/lock-held.jsonl"

if [[ "$TOOL" == podman ]]; then
  other_runs=("other-owner:" "keep-id:--userns=keep-id" "user-flag:--user=$OTHER_UID:$OTHER_UID"
    "hardened:--userns=keep-id --read-only --tmpfs=/tmp --cap-drop=ALL --security-opt=no-new-privileges")
else
  other_runs=("user-flag:--user=$(id -u):$(id -g)"
    "hardened:--user=$(id -u):$(id -g) --read-only --tmpfs=/tmp --cap-drop=ALL --security-opt=no-new-privileges")
fi
for run in "${other_runs[@]}"; do
  name="${run%%:*}"
  read -r -a words <<< "${run#*:}"
  folder="$OUT/owner-$name"
  fresh_copy "$folder"
  case "$name" in
    # The folder belongs to a user id other than the caller's (as another user's folder under a root daemon):
    # the entry point must switch to that id. Under rootless Podman this needs the mapped id, set by unshare.
    other-owner) podman unshare chown -R "$OTHER_UID:$OTHER_UID" "$folder" ;;
    user-flag) if [[ "$TOOL" == podman ]]; then podman unshare chown -R "$OTHER_UID:$OTHER_UID" "$folder"; fi ;;
  esac
  if mcp_session "$folder" save "$OUT/owner-$name.jsonl" "${words[@]}"; then
    owners="$(saved_owners "$folder")"
    ok=$?
    note "- saved files' owner, $name (${words[*]:-no option}): $owners"
    [[ $ok -eq 0 ]] || fail "saved files' owner ($name)"
    no_internal_name "MCP session $name" "$OUT/owner-$name.jsonl"
  else
    fail "MCP session $name (see owner-$name.jsonl)"
  fi
done

# 8. Licences.
image_run --entrypoint /bin/bash "$IMAGE" -c '
  echo "perfboard: $(cd /opt/perfboard/licenses && find . -type f | sort | tr "\n" " ")"
  missing=0
  for p in $(dpkg-query -W -f "\${Package}\n"); do
    [ -e "/usr/share/doc/$p/copyright" ] || { echo "missing copyright: $p"; missing=$((missing + 1)); }
  done
  echo "Ubuntu packages: $(dpkg-query -W | wc -l), without a readable copyright file: $missing"
  echo "licence names in those files (packages naming each):"
  for f in /usr/share/doc/*/copyright; do grep -h "^License:" "$f" | sed "s/^License: *//; s/ *$//" | sort -u; done |
    sort | uniq -c | sort -rn | head -40 | sed "s/^/    /"
  echo "Python packages in the adapter venv (name, licence):"
  for m in /opt/perfboard/venv/lib/python3*/site-packages/*.dist-info/METADATA; do
    name=$(grep -m1 "^Name:" "$m" | cut -d" " -f2-)
    lic=$(grep -m1 "^License-Expression:" "$m" | cut -d" " -f2-)
    [ -n "$lic" ] || lic=$(grep "^Classifier: License" "$m" | sed "s/.*:: //" | paste -sd, -)
    [ -n "$lic" ] || lic=$(grep -m1 "^License:" "$m" | cut -d" " -f2- | cut -c1-60)
    echo "    $name: ${lic:-not stated}"
  done
' > "$OUT/licences.txt" 2>&1
note "- licences (licences.txt):"
sed 's/^/  /' "$OUT/licences.txt" >> "$report"
grep -q "without a readable copyright file: 0$" "$OUT/licences.txt" || fail "a package without its copyright file"
# 8b. KiCad's licence files and those of every library it bundles, checked against KiCad's own folder list at the
# image's pin (the VERSION file's kicad_commit), so a KiCad upgrade that adds a library without its licence is seen.
mkdir -p "$OUT/licences-kicad"
if image_run --entrypoint tar "$IMAGE" -C /opt/perfboard/licenses -cf - kicad | tar -x -C "$OUT/licences-kicad" &&
  "$ROOT/packaging/kicad-licences.sh" check "$ROOT/third_party/kicad" "$kicad_commit" "$OUT/licences-kicad/kicad" \
    > "$OUT/licences-kicad.txt" 2>&1; then
  note "- $(grep -m1 "^KiCad's licence files" "$OUT/licences-kicad.txt") all there (licences-kicad.txt)"
else
  sed 's/^/  /' "$OUT/licences-kicad.txt" >> "$report"
  fail "KiCad's licence files in the image (licences-kicad.txt)"
fi

# 9. Starting and stopping.
image_run "$IMAGE" > /dev/null 2> "$OUT/no-mount.err"
code=$?
note "- no mount: exit $code, \"$(head -1 "$OUT/no-mount.err")\""
[[ $code -eq 2 ]] || fail "no mount: exit $code, not 2"
folder="$OUT/signals"
fresh_copy "$folder"
start="$(date +%s%N)"
"$TOOL" run -i --rm --init --network none -v "$folder:/boards" "$IMAGE" < /dev/null > /dev/null 2>&1
code=$?
note "- stdin closed at once: exit $code after $((($(date +%s%N) - start) / 1000000)) ms"
[[ $code -eq 0 ]] || fail "stdin closed: exit $code"
# A session that waits for Claude, in a folder of another user id (Podman: mapped by unshare; Docker: the caller's,
# which the entry point switches to, since Docker starts as root).
expected_uid="$(id -u)"
if [[ "$TOOL" == podman ]]; then
  podman unshare chown -R "$OTHER_UID:$OTHER_UID" "$folder"
  expected_uid=$OTHER_UID
fi
name="perfboard-check-$$"
mkfifo "$OUT/stdin"
"$TOOL" run -i --rm --init --network none --name "$name" -v "$folder:/boards" "$IMAGE" < "$OUT/stdin" \
  > /dev/null 2>&1 &
client=$!
exec 9> "$OUT/stdin" # holds the session's stdin open, as Claude does
status=""
for _ in $(seq 1 60); do
  # [_]: the pattern must not match this shell's own command line.
  status="$("$TOOL" exec "$name" sh -c 'for d in /proc/[0-9]*; do
    if grep -q "perfboard[_]mcp" "$d/cmdline" 2> /dev/null; then grep -E "^(Uid|NoNewPrivs|CapEff|CapBnd)" "$d/status"; fi
  done' 2> /dev/null)"
  [[ -n "$status" ]] && break
  sleep 0.5
done
note "- the adapter's process, switched to the folder's owner: $(tr '\t\n' '  ' <<< "$status")"
uid_line="$(awk '/^Uid:/ { print $2 }' <<< "$status")"
if [[ "$uid_line" != "$expected_uid" ]] || ! grep -q "^NoNewPrivs:[[:space:]]*1" <<< "$status" ||
  ! grep -q "^CapBnd:[[:space:]]*0000000000000000" <<< "$status"; then
  fail "the switched process: uid $uid_line (expected $expected_uid), or NoNewPrivs not 1, or a capability left"
fi
start="$(date +%s%N)"
"$TOOL" stop -t 10 "$name" > /dev/null 2>&1
note "- \`$TOOL stop\` on a running session: $((($(date +%s%N) - start) / 1000000)) ms"
exec 9>&-
wait "$client" 2> /dev/null
rm -f "$OUT/stdin"
if "$TOOL" ps -a --format '{{.Names}}' | grep -qx "$name"; then
  fail "the stopped session's container is still there"
fi

# 10. doctor: the command as a user types it (podman|docker run --rm --network none [-v FOLDER:/boards[:ro]] IMAGE doctor).
# Every line of the output is kept in the report. $1 the case's name, $2 the folder ("" for no mount), $3 the mount's
# suffix (":ro" or ""), $4 the exit code expected, $5 a text the output must hold (fixed string), $6 another.
# DOCTOR_WORDS (an environment variable): more words for doctor, to run this step against a doctor made to
# misbehave (for example `--demo /boards/multichannel/multichannel_mixer.kicad_pcb`, a demo the router does not
# finish: the step must then say the exit code and the line are wrong).
# The folder must be left exactly as it was: every file's sha256 and every folder's name, before and after.
folder_state() {
  (cd "$1" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 -r sha256sum && find . -type d | LC_ALL=C sort)
}
# The host name every doctor run gets, so the privacy test below looks for a name that is really there.
readonly DOCTOR_HOST=doctor-check-host
# Every doctor run, as a user types it, with the host name above.
doctor_run() {
  image_run --hostname "$DOCTOR_HOST" "$@"
}
# Nothing private in an output ($1 its case, $2 its file): no user name, host name, home folder or output folder of
# the machine that runs this check, no home folder of any user, no build checkout, and not the container's own host
# name. A name of fewer than 4 letters is looked for as a whole word, so plain words that hold it do not count.
no_private_names() {
  local label="$1" file="$2" private flag
  for private in "$(id -un)" "$(hostname)" "$HOME" "$OUT" "/home/" "/root/" "perfboard-image" "$DOCTOR_HOST"; do
    [[ -n "$private" ]] || continue
    flag=-F
    [[ ${#private} -ge 4 ]] || flag=-Fw
    if grep -q "$flag" -- "$private" "$file"; then
      fail "$label: the output names this machine: $private"
    fi
  done
}
doctor_case() {
  local name="$1" folder="$2" suffix="$3" expected="$4" must1="$5" must2="${6:-}"
  local out="$OUT/doctor-$name.txt" mount=() before="" start code words=()
  read -r -a words <<< "${DOCTOR_WORDS:-}"
  if [[ -n "$folder" ]]; then
    mount=(-v "$folder:/boards$suffix")
    before="$(folder_state "$folder")"
  fi
  start="$(date +%s%N)"
  doctor_run "${mount[@]}" "$IMAGE" doctor "${words[@]}" > "$out" 2>&1
  code=$?
  note "- doctor, $name: exit $code (expected $expected) after $((($(date +%s%N) - start) / 1000000)) ms; the output:"
  sed 's/^/    /' "$out" >> "$report"
  [[ $code -eq $expected ]] || fail "doctor, $name: exit $code, not $expected"
  grep -qF -- "$must1" "$out" || fail "doctor, $name: no line holding: $must1"
  [[ -z "$must2" ]] || grep -qF -- "$must2" "$out" || fail "doctor, $name: no line holding: $must2"
  if [[ -n "$folder" && "$before" != "$(folder_state "$folder")" ]]; then
    fail "doctor, $name: the folder changed (every file's sha256 and every folder's name must be as before)"
  fi
  no_private_names "doctor, $name" "$out"
  no_internal_name "doctor, $name" "$out"
}
fresh_copy "$OUT/doctor-ok"
doctor_case ok "$OUT/doctor-ok" "" 0 "RESULT: all 8 checks ok" "[info] the schematic part is here (perfboard-schematic)"
doctor_case no-mount "" "" 1 "[FAIL] project folder: no project folder: /boards is not there." "Fix: mount your project folder"
fresh_copy "$OUT/doctor-ro"
doctor_case read-only "$OUT/doctor-ro" ":ro" 1 "[FAIL] perfboard-out/" "read-only"
if [[ "$TOOL" == podman ]]; then
  fresh_copy "$OUT/doctor-other"
  podman unshare chown -R "$OTHER_UID:$OTHER_UID" "$OUT/doctor-other"
  doctor_case other-owner "$OUT/doctor-other" "" 0 "RESULT: all 8 checks ok"
fi
grep -q "^RESULT: 1 failed, 1 skipped, 6 ok" "$OUT/doctor-no-mount.txt" || fail "doctor, no-mount: not 1 failed, 1 skipped, 6 ok"
grep -q "^RESULT: 1 failed, 0 skipped, 7 ok" "$OUT/doctor-read-only.txt" || fail "doctor, read-only: not 1 failed, 7 ok"

# 11. demo: the command as a user types it (podman|docker run --rm --network none -v FOLDER:/boards[:ro] IMAGE demo).
# $1 the case's name, $2 the folder ("" for no mount), $3 the mount's suffix (":ro" or ""), $4 the exit code expected,
# $5 a text the output must hold (fixed string), $6 another, $7 more words for `demo` (a string). A refused run must
# leave the folder exactly as it was (every file's sha256 and every folder's name); demo_files_ok checks that a run
# that works changed nothing outside perfboard-demo/.
demo_case() {
  local name="$1" folder="$2" suffix="$3" expected="$4" must1="$5" must2="${6:-}"
  local out="$OUT/demo-$name.txt" mount=() before="" start code words=()
  read -r -a words <<< "${7:-}"
  if [[ -n "$folder" ]]; then
    mount=(-v "$folder:/boards$suffix")
    before="$(folder_state "$folder")"
  fi
  start="$(date +%s%N)"
  doctor_run "${mount[@]}" "$IMAGE" demo "${words[@]}" > "$out" 2>&1
  code=$?
  note "- demo, $name: exit $code (expected $expected) after $((($(date +%s%N) - start) / 1000000)) ms; the output:"
  sed 's/^/    /' "$out" >> "$report"
  [[ $code -eq $expected ]] || fail "demo, $name: exit $code, not $expected"
  grep -qF -- "$must1" "$out" || fail "demo, $name: no line holding: $must1"
  [[ -z "$must2" ]] || grep -qF -- "$must2" "$out" || fail "demo, $name: no line holding: $must2"
  if [[ $expected -ne 0 && -n "$folder" && "$before" != "$(folder_state "$folder")" ]]; then
    fail "demo, $name: the refused run changed the folder (every file's sha256 and every folder's name must be as before)"
  fi
  no_private_names "demo, $name" "$out"
  no_internal_name "demo, $name" "$out"
}
# What a good run wrote in $1 (the folder that was mounted): exactly the pinned demo's files, the same bytes, and every
# path (the new folders too) owned as the mounted folder is. The expected list is written here, not read from demo.py.
demo_expected_list() {
  (cd "$DEMO_DIR" && ls -1 multichannel_mixer.kicad_pcb multichannel_mixer.kicad_pro fp-lib-table \
    multichannel_mixer.pretty/* | LC_ALL=C sort)
}
# The mounted folder $1 (new and empty before the run) holds nothing but perfboard-demo/ after a run that worked.
demo_folder_only() {
  local held
  held="$(ls -A "$1" | LC_ALL=C sort | tr '\n' ' ')"
  note "- demo: the mounted folder holds: $held"
  [[ "$held" == "perfboard-demo " ]] || fail "demo: the mounted folder holds more than perfboard-demo/ after a run that worked: $held"
}
demo_files_ok() {
  local folder="$1" copy="$1/perfboard-demo" expected listed path wrong=0 owner
  demo_folder_only "$folder"
  expected="$(demo_expected_list)"
  listed="$(cd "$copy" 2> /dev/null && find . -type f | sed 's|^\./||' | LC_ALL=C sort)"
  if [[ "$listed" != "$expected" ]]; then
    fail "demo: the files written are not the pinned demo's list ($(wc -l <<< "$listed") written, $(wc -l <<< "$expected") expected)"
    return
  fi
  while read -r path; do
    cmp -s "$DEMO_DIR/$path" "$copy/$path" || { fail "demo: $path is not byte for byte the pinned demo's"; wrong=$((wrong + 1)); }
  done <<< "$expected"
  owner="$(owner_of "$folder")"
  local others=0
  while read -r path; do
    [[ "$(owner_of "$path")" == "$owner" ]] || others=$((others + 1))
  done < <(find "$copy" -mindepth 0)
  note "- demo: $(wc -l <<< "$expected") files, $wrong not byte for byte the pinned demo's; $(find "$copy" -mindepth 0 | wc -l) paths, $others not owned as the folder is ($owner)"
  [[ $others -eq 0 ]] || fail "demo: a written path is not owned as the folder is"
}
rm -rf "$OUT/demo-ok" 2> /dev/null
mkdir -p "$OUT/demo-ok"
demo_case ok "$OUT/demo-ok" "" 0 "is now in perfboard-demo/ in /boards (your folder)." "  Open perfboard-demo/multichannel_mixer.kicad_pcb and tell me what you see."
demo_files_ok "$OUT/demo-ok"
demo_case second-run "$OUT/demo-ok" "" 1 "perfboard demo: perfboard-demo already exists in /boards" "Nothing was changed."
demo_files_ok "$OUT/demo-ok"
if [[ "$TOOL" == podman ]]; then
  mkdir -p "$OUT/demo-other"
  podman unshare chown -R "$OTHER_UID:$OTHER_UID" "$OUT/demo-other"
  demo_case other-owner "$OUT/demo-other" "" 0 "is now in perfboard-demo/ in /boards (your folder)."
  demo_files_ok "$OUT/demo-other"
fi
mkdir -p "$OUT/demo-link/elsewhere"
ln -s elsewhere "$OUT/demo-link/perfboard-demo"
demo_case link "$OUT/demo-link" "" 1 "perfboard-demo already exists in /boards" "Nothing was changed."
[[ -z "$(ls -A "$OUT/demo-link/elsewhere")" ]] || fail "demo, link: something was written through the link"
mkdir -p "$OUT/demo-words"
demo_case extra-words "$OUT/demo-words" "" 2 "perfboard: demo takes no options" "" "--board-root /tmp"
[[ -z "$(ls -A "$OUT/demo-words")" ]] || fail "demo, extra-words: something was written"
demo_case no-mount "" "" 1 "perfboard demo: no project folder: /boards is not there." "Fix: mount your project folder"
mkdir -p "$OUT/demo-ro"
demo_case read-only "$OUT/demo-ro" ":ro" 1 "perfboard demo: perfboard-demo/ in /boards can't be made" "mount the folder without :ro"
[[ ! -e "$OUT/demo-ro/perfboard-demo" ]] || fail "demo, read-only: perfboard-demo/ was made"
# The copy works as a board: the scripted session (open, route, save) on it, and the copy is as it was afterwards.
fingerprint "$OUT/demo-ok" > "$OUT/demo-before.sha"
if "$PY" "$ROOT/packaging/mcp_check.py" --tool "$TOOL" --image "$IMAGE" --boards "$OUT/demo-ok" \
  --board perfboard-demo/multichannel_mixer.kicad_pcb --steps save --out "$OUT/demo-session.jsonl"; then
  note "- demo: the MCP session (open, route, save) on the copied board passed"
else
  fail "demo: the MCP session on the copied board (see demo-session.jsonl)"
fi
python3 - "$OUT/demo-session.jsonl" << 'PY' | tee -a "$report"
import json, sys
for line in open(sys.argv[1]):
    step = json.loads(line)
    text = step.get("text", "").replace("\n", " ")
    print(f"  - {step['step']}: {step['seconds']} s {text[:300]}")
PY
no_internal_name "demo: the MCP session on the copied board" "$OUT/demo-session.jsonl"
grep -q '"text": "opened [^"]*multichannel_mixer.kicad_pcb: 2 copper layers, 114 parts' "$OUT/demo-session.jsonl" ||
  fail "demo: the copied board did not open as 2 copper layers, 114 parts"
grep -q 'left: 0 connections' "$OUT/demo-session.jsonl" || fail "demo: the route on the copied board did not join every connection"
fingerprint "$OUT/demo-ok" > "$OUT/demo-after.sha"
diff -q "$OUT/demo-before.sha" "$OUT/demo-after.sha" > /dev/null || fail "demo: the session changed the copied files"
# The licence notes in the image name the demo, and the image holds exactly the demo's files: its list of files is the
# expected list (an extra file or a missing footprint fails).
image_demo_files_ok() {
  image_run --entrypoint /bin/bash "$IMAGE" -c 'cat /opt/perfboard/licenses/SOURCE.md; cd /opt/perfboard/third_party/kicad/demos/multichannel && find . -type f | LC_ALL=C sort' > "$OUT/demo-image.txt" 2>&1
  grep -q 'multichannel demo that `perfboard demo` copies' "$OUT/demo-image.txt" || fail "demo: licenses/SOURCE.md does not name the multichannel demo"
  local in_image expected
  in_image="$(sed -n 's|^\./||p' "$OUT/demo-image.txt" | LC_ALL=C sort)"
  expected="$(demo_expected_list)"
  note "- demo files in the image: $(tr '\n' ' ' <<< "$in_image")"
  if [[ "$in_image" != "$expected" ]]; then
    fail "demo: the image's demo files are not the expected list: $(diff <(echo "$expected") <(echo "$in_image") | grep '^[<>]' | tr '\n' ' ')"
  fi
}
image_demo_files_ok

# 13. The schematic part (0.2.0). First both programs' libraries: every one found, KiCad's from the image's lib/.
image_run --entrypoint /bin/bash "$IMAGE" -c 'for program in perfboard-engine perfboard-schematic; do
    echo "== $program"; ldd "/opt/perfboard/bin/$program"; done' > "$OUT/ldd.txt" 2>&1
# The libraries are found by $ORIGIN/../lib, which ldd prints as /opt/perfboard/bin/../lib/.
worker_kicad="$(sed -n '/^== perfboard-schematic/,$p' "$OUT/ldd.txt" | grep -cE '=> /opt/perfboard/(bin/\.\./)?lib/')"
note "- ldd in the image: $(grep -c '=>' "$OUT/ldd.txt") lines, $(grep -c 'not found' "$OUT/ldd.txt") not found; the worker's KiCad libraries from /opt/perfboard/lib: $worker_kicad (ldd.txt)"
grep -q '^== perfboard-schematic' "$OUT/ldd.txt" || fail "schematic: ldd could not be asked about the worker (ldd.txt)"
if grep -q 'not found' "$OUT/ldd.txt" || [[ $worker_kicad -eq 0 ]]; then
  fail "schematic: a program misses a library in the image, or the worker uses no KiCad library of lib/ (ldd.txt)"
fi
# Then a session with the switch, as a user turns it on: `IMAGE mcp --schematic`. $1 the case's name (default, or
# other-owner: the folder belongs to another user id, which the entry point must switch to).
schematic_project="$PROJECT/${BOARD%.kicad_pcb}.kicad_pro"
schematic_case() {
  local name="$1" folder="$OUT/schematic-$1" log="$OUT/schematic-$1.jsonl"
  fresh_copy "$folder"
  if [[ $name == other-owner ]]; then
    podman unshare chown -R "$OTHER_UID:$OTHER_UID" "$folder"
  fi
  fingerprint "$folder" > "$OUT/schematic-$name-before.sha"
  if "$PY" "$ROOT/packaging/mcp_check.py" --tool "$TOOL" --image "$IMAGE" --boards "$folder" \
    --board "$PROJECT/$BOARD" --steps schematic --project "$schematic_project" --out "$log" \
    --image-arg=mcp --image-arg=--schematic; then
    note "- schematic, $name: the MCP session passed"
  else
    fail "schematic, $name: the MCP session (see schematic-$name.jsonl)"
  fi
  python3 - "$log" << 'PY' | tee -a "$report"
import json, sys
for line in open(sys.argv[1]):
    step = json.loads(line)
    text = step.get("text", "").replace("\n", " ")
    pictures = "".join(f" [{p['mime']} {p['bytes']} bytes]" for p in step.get("pictures", []))
    tools = f" {step['tools']} tools" if "tools" in step else ""
    error = " ERROR" if step.get("error") else ""
    print(f"  - {step['step']}:{error}{tools} {step['seconds']} s{pictures} {text[:300]}")
PY
  local tools_here schematic_here
  read -r tools_here schematic_here _ <<< "$(schematic_tools_of "$log")"
  note "- schematic, $name: $tools_here tools with the switch ($default_tools without); schematic tools: $schematic_here"
  # The 8 schematic tools and the schematic playbook (adapters/mcp/src/perfboard_mcp/server.py).
  [[ $((tools_here - default_tools)) -eq 9 ]] || fail "schematic, $name: the switch did not add the 9 schematic tools"
  local saved="$folder/perfboard-out/schematic-check" files owners ok
  files="$(cd "$saved" 2> /dev/null && find . -type f | sed 's|^\./||' | LC_ALL=C sort | tr '\n' ' ')"
  note "- schematic, $name: saved: ${files:-nothing}"
  if [[ ! -f "$saved/check.kicad_sch" || ! -f "$saved/check.kicad_pro" ]]; then
    fail "schematic, $name: perfboard-out/schematic-check/ lacks check.kicad_sch or check.kicad_pro"
  fi
  owners="$(saved_owners "$folder")"
  ok=$?
  note "- schematic, $name: saved files' owner: $owners"
  [[ $ok -eq 0 ]] || fail "schematic, $name: saved files' owner"
  fingerprint "$folder" > "$OUT/schematic-$name-after.sha"
  if ! diff -q "$OUT/schematic-$name-before.sha" "$OUT/schematic-$name-after.sha" > /dev/null; then
    fail "schematic, $name: the mounted folder changed outside perfboard-out/ (the project opened read only too)"
  fi
  [[ $(find "$folder" -name '*.lck' | wc -l) -eq 0 ]] || fail "schematic, $name: a lock file was left"
  no_internal_name "schematic, $name" "$log"
}
schematic_case default
if [[ "$TOOL" == podman ]]; then
  schematic_case other-owner
fi

leftover="$("$TOOL" ps -a --filter "ancestor=$IMAGE" --format '{{.ID}}' | wc -l)"
note "- containers of this image left after the runs: $leftover"
[[ $leftover -eq 0 ]] || fail "containers left behind"
note "- ended $(date -u +%Y-%m-%dT%H:%MZ)"
# 12. No name of the build machine anywhere in the image (B495, L1-F4): packaging/scan-image.sh, which fails closed.
forbidden="${FORBID:-}"
record="$ROOT/build/image/${revision:0:8}/build-machine.txt"
if [[ -z "$forbidden" && -f "$record" ]]; then
  forbidden="$(cat "$record")"
fi
mapfile -t needles <<< "$forbidden"
scan_exit=0
"$ROOT/packaging/scan-image.sh" "$IMAGE" "${needles[@]}" > "$OUT/scan.txt" 2> "$OUT/scan.err" || scan_exit=$?
# The strings themselves are never written into the report (a person's name): the scan prints their lengths.
sed 's/^/- the build machine'"'"'s /' "$OUT/scan.txt" >> "$report"
case $scan_exit in
  0) note "- step 12: 0 hits, for every string, in contents, names, link targets, labels and history" ;;
  1) fail "step 12: the image holds the build machine's home folder or user name (see scan.txt)" ;;
  *) fail "step 12: the scan could not be made ($(head -c 300 "$OUT/scan.err")); set FORBID, or build the image with make-image.sh (it writes $record)" ;;
esac

if [[ $failed -eq 0 ]]; then note "RESULT: all checks passed"; else note "RESULT: some checks failed"; fi
exit "$failed"
