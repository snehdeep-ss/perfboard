#!/bin/bash
# The image's entry point (L1-T5), installed as /opt/perfboard/bin/perfboard:
#   perfboard [mcp [ADAPTER OPTIONS]]   the MCP adapter over stdio, on the project folder mounted at /boards
#                                       (the default: what Claude Code and Claude Desktop start)
#   perfboard mcp --schematic           the same, with the schematic tools too (off without it, as in 0.1.0)
#   perfboard engine ARGS...            perfboard-engine itself, for example: engine hello /boards/x.kicad_pcb
#   perfboard version                   the image's version, its commits and where its source is (VERSION, then the
#                                       engine's own lines), and whether the schematic part is here
#   perfboard --version                 the adapter's version, the engine's own lines (B823), the schematic part
#   perfboard doctor                    checks that perfboard works here (L1-T6); needs no network; exit 0 if all is ok
#   perfboard demo                      copies KiCad's multichannel demo board into perfboard-demo/ in /boards (B686)
# It runs as the owner of /boards, so the files save_board writes there belong to the user (BACKLOG B485).
# In mcp mode stdout carries the MCP messages, so this script's own lines go to stderr.
set -euo pipefail

readonly BOARDS=/boards
readonly OPT=/opt/perfboard
# A home of its own in /tmp, which any user id may write: the engine keeps its KiCad settings and job folders
# there (~/.local/share/perfboard/engine), never in the user's folder.
readonly ENGINE_HOME=/tmp/perfboard-home

say() {
  echo "perfboard: $*" >&2
}

usage() {
  sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//' >&2
}

# Whether the schematic worker the engine starts (beside it in bin/) is here: started with no words, a working one
# prints its usage and ends with exit 2, before KiCad starts (the adapter's schematicpart.py asks the same way).
schematic_part() {
  local worker=$OPT/bin/perfboard-schematic code=0 said=""
  if [[ ! -x $worker ]]; then
    echo "schematic part: not in this image"
    return 0
  fi
  said="$(timeout 30 "$worker" 2>&1)" || code=$?
  if [[ $code -eq 2 && $said == *usage:* ]]; then
    echo "schematic part: here (perfboard-schematic); its tools are off unless the image starts as: mcp --schematic"
  else
    echo "schematic part: broken (perfboard-schematic did not start, exit $code); pull the image again"
  fi
}

# Docker on Linux starts a container as root unless told otherwise, and files root makes in the user's folder
# can't be removed without sudo. So as root, switch to the user id that owns /boards. Under rootless Podman the
# folder shows as root's, and root there writes as the user: nothing to switch. Docker Desktop's file sharing shows
# either root (nothing switched) or the user's id (switched to it).
# The switch leaves no way back to root: no new privileges (setuid programs don't raise it), and no capabilities,
# inherited or in the bounding set. A test run first, so a container that may not switch gets a plain line.
run_as_folder_owner() {
  if [[ $(id -u) -ne 0 || ! -d $BOARDS ]]; then
    return 0
  fi
  local uid gid
  uid=$(stat -c %u "$BOARDS")
  gid=$(stat -c %g "$BOARDS")
  if [[ $uid -eq 0 ]]; then
    return 0
  fi
  local switch=(setpriv --reuid "$uid" --regid "$gid" --clear-groups --no-new-privs --inh-caps=-all
    --bounding-set=-all)
  if ! "${switch[@]}" true 2> /dev/null; then
    say "can't switch to user $uid, the owner of $BOARDS (the container may not change its user id)."
    say "Start it with --user $uid:$gid instead."
    exit 1
  fi
  exec "${switch[@]}" -- "$0" "$@"
}

need_boards() {
  if [[ ! -d $BOARDS ]]; then
    say "no project folder at $BOARDS. Mount yours there: -v <your project folder>:$BOARDS"
    exit 2
  fi
}

main() {
  run_as_folder_owner "$@"
  export HOME=$ENGINE_HOME
  if ! mkdir -p -m 700 "$HOME" 2> /dev/null; then
    say "can't make $HOME: /tmp must be writable (with --read-only, add --tmpfs /tmp)"
    exit 1
  fi
  local command=${1:-mcp}
  if [[ $# -gt 0 ]]; then
    shift
  fi
  case $command in
    mcp)
      need_boards
      # No Freerouting in the image: route_board offers perfboard's in-house router only (BACKLOG B494).
      exec "$OPT/venv/bin/python" -m perfboard_mcp --board-root "$BOARDS" --no-freerouting "$@"
      ;;
    doctor)
      # Not need_boards: doctor says a missing folder itself, as one of its checks, with the fix.
      exec "$OPT/venv/bin/python" -m perfboard_mcp doctor --container --board-root "$BOARDS" "$@"
      ;;
    demo)
      # Not need_boards either: demo says a missing folder itself, with the fix. It runs as the folder's owner
      # (run_as_folder_owner above), so the files it writes are the user's.
      # No words are passed on: demo writes only into the mounted folder, so nothing may point it elsewhere.
      if [[ $# -gt 0 ]]; then
        say "demo takes no options: it always copies into the folder mounted at $BOARDS."
        exit 2
      fi
      exec "$OPT/venv/bin/python" -m perfboard_mcp demo --container --board-root "$BOARDS"
      ;;
    engine)
      exec "$OPT/bin/perfboard-engine" "$@"
      ;;
    version)
      cat "$OPT/VERSION"
      "$OPT/bin/perfboard-engine" --version
      schematic_part
      ;;
    --version)
      # The adapter's own check, with the fixes in the image's words ("pull the image again").
      exec "$OPT/venv/bin/python" -m perfboard_mcp --version --container "$@"
      ;;
    help | -h | --help)
      usage
      ;;
    *)
      say "unknown command '$command'"
      usage
      exit 2
      ;;
  esac
}

main "$@"
