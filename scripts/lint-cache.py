#!/usr/bin/env python3
"""Picks the .cpp files clang-tidy must check, for scripts/lint.sh (M4-T2, BACKLOG B45).

  lint-cache.py select <build dir> <cache dir> <pending file> <header filter> [--changed] [--no-cache] <file> ...
      Prints the .cpp files to check, one per line, and writes what a clean result may store into <pending
      file> (one per lint run). <file> ... are every C++ file lint knows (repo-relative). With --changed, only
      the files changed since the last commit (git diff HEAD, plus untracked files) are taken, and a changed
      header brings in every .cpp that includes it. Without --no-cache, a .cpp is skipped when its key equals
      the key of its last clean check. Exits non-zero if it can't do its job (lint must then fail).
  lint-cache.py store <cache dir> <pending file>
      Called after a clean clang-tidy run: saves the pending keys whose files, compile commands, rules and tools
      did not change during the run.

A key is the sha256 of everything that can change clang-tidy's answer for a .cpp: its contents, its compile
command(s), .clang-tidy, the clang-tidy program (version, path, size, time), the header filter, and the path
and contents of every header it includes. The header list comes from Clang itself on every run
(`clang-scan-deps`, the same compile commands clang-tidy reads; about 1.5 s for all our files), not from the
last build, so it is right even if nothing was built. A file Clang can't scan is always checked and never
stored. Only clean runs are stored, and only if no file changed while clang-tidy ran, so the cache can't hide
a warning. Known limit: `--changed` doesn't notice a change to .clang-tidy or to compile flags alone (the full
run does).
"""

import fcntl
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

KEYS_FILE = "clean.json"
LOCK_FILE = "clean.lock"


def sha256(data):
    return hashlib.sha256(data).hexdigest()


class Contents:
    """sha256 of each file's contents, read at most once per call."""

    def __init__(self):
        self._known = {}

    def of(self, path):
        if path not in self._known:
            try:
                with open(path, "rb") as f:
                    self._known[path] = sha256(f.read())
            except OSError:
                self._known[path] = "missing"
        return self._known[path]


def compile_entries(build, sources):
    """The compile database's entries for `sources` (real paths), by source."""
    wanted = {os.path.realpath(s): s for s in sources}
    entries = {}
    with open(os.path.join(build, "compile_commands.json")) as f:
        for entry in json.load(f):
            source = wanted.get(os.path.realpath(entry["file"]))
            if source is not None:
                entries.setdefault(source, []).append(entry)
    return entries


def parse_make_deps(text, build):
    """Make-style rules ("target: dep dep \\") → {target: [real path, ...]}."""
    rules, target = {}, None
    for line in text.replace("\\\n", " ").splitlines():
        if not line.strip():
            continue
        head, sep, rest = line.partition(": ")
        if not sep:
            continue
        target = head.strip()
        parts = rest.replace("\\ ", "\0").split()
        rules[target] = [os.path.realpath(os.path.join(build, p.replace("\0", " "))) for p in parts]
    return rules


def scan_headers(build, entries):
    """Every file each entry includes, by its output, as Clang sees it. Entries Clang fails on are left out."""
    flat = [e for es in entries.values() for e in es]
    if not flat:
        return {}
    scanner = shutil.which("clang-scan-deps-18") or shutil.which("clang-scan-deps")
    if scanner is None:
        sys.exit("lint: clang-scan-deps (LLVM 18) not found: install clang-tools-18")
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as db:
        json.dump(flat, db)
    try:
        result = subprocess.run([scanner, "-compilation-database", db.name, "-format", "make",
                                 "-j", str(os.cpu_count() or 1)], capture_output=True, text=True, check=False)
    finally:
        os.remove(db.name)
    # A non-zero exit means some entries failed; those are simply missing from the output.
    return parse_make_deps(result.stdout, build)


def changed_files(root):
    """Repo-relative files changed since the last commit, and untracked ones."""
    def git(*args):
        out = subprocess.run(["git", "-C", root, *args], capture_output=True, text=True, check=True).stdout
        return [line for line in out.splitlines() if line]
    return set(git("diff", "--name-only", "HEAD")) | set(git("ls-files", "--others", "--exclude-standard"))


def tool_identity(root, header_filter):
    """Everything about the tools and rules that is the same for every file."""
    parts = [header_filter]
    for program in ("clang-tidy", "run-clang-tidy"):
        path = shutil.which(program)
        if path is None:
            sys.exit(f"lint: {program} not found")
        info = os.stat(os.path.realpath(path))
        parts.append(f"{os.path.realpath(path)} {info.st_size} {info.st_mtime_ns}")
    parts.append(subprocess.run(["clang-tidy", "--version"], capture_output=True, text=True, check=True).stdout)
    with open(os.path.join(root, ".clang-tidy"), "rb") as f:
        parts.append(sha256(f.read()))
    return "\0".join(parts)


def file_key(identity, commands, files, contents):
    """The cache key of one .cpp: the tools, its compile commands and every file it reads (sorted)."""
    parts = [identity] + commands + [f"{path}\0{contents.of(path)}" for path in files]
    return sha256("\0".join(parts).encode())


def load_clean(cache):
    try:
        with open(os.path.join(cache, KEYS_FILE)) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def select(args):
    build, cache, pending_path, header_filter = args[:4]
    rest = args[4:]
    only_changed = "--changed" in rest
    use_cache = "--no-cache" not in rest
    files = [f for f in rest if not f.startswith("--")]
    root = os.getcwd()
    sources = [f for f in files if f.endswith(".cpp")]
    entries = compile_entries(build, sources)
    scanned = scan_headers(build, entries)
    # Every file a .cpp reads (itself included), over all its entries; None if Clang couldn't scan one.
    reads = {}
    for source in sources:
        outputs = [e["output"] for e in entries.get(source, [])]
        if not outputs or any(o not in scanned for o in outputs):
            reads[source] = None
        else:
            reads[source] = sorted({p for o in outputs for p in scanned[o]})

    if only_changed:
        changed = {os.path.realpath(f) for f in changed_files(root)}
        wanted = [s for s in sources
                  if os.path.realpath(s) in changed or reads[s] is None or any(p in changed for p in reads[s])]
    else:
        wanted = sources

    contents = Contents()
    identity = tool_identity(root, header_filter)
    clean = load_clean(cache) if use_cache else {}
    pending, to_check = {}, []
    for source in wanted:
        if reads[source] is None:
            to_check.append(source)  # Clang can't list its headers: always checked, never stored
            continue
        commands = sorted(json.dumps(e, sort_keys=True) for e in entries[source])
        key = file_key(identity, commands, reads[source], contents)
        if clean.get(source) == key:
            continue
        pending[source] = {"key": key, "commands": commands, "files": {p: contents.of(p) for p in reads[source]}}
        to_check.append(source)
    with open(pending_path, "w") as f:
        json.dump({"sources": sources, "build": build, "root": root, "header_filter": header_filter,
                   "identity": identity, "pending": pending}, f)
    for source in to_check:
        print(source)


def store(args):
    cache, pending_path = args
    try:
        with open(pending_path) as f:
            run = json.load(f)
    except (OSError, ValueError):
        return
    os.makedirs(cache, exist_ok=True)
    contents = Contents()
    # The rules, the tools or a compile command may also have changed while clang-tidy ran: then the files it
    # checked after that were judged by other rules than the key says. Store nothing (rules, tools) or skip
    # the file (its commands).
    if tool_identity(run["root"], run["header_filter"]) != run["identity"]:
        return
    entries = compile_entries(run["build"], list(run["pending"]))
    with open(os.path.join(cache, LOCK_FILE), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)  # one writer at a time; each run has its own pending file
        clean = load_clean(cache)
        known = set(run["sources"])
        clean = {s: k for s, k in clean.items() if s in known}  # drop deleted or renamed files
        for source, item in run["pending"].items():
            # Store only if no file it reads changed while clang-tidy ran (it may have seen other contents).
            commands = sorted(json.dumps(e, sort_keys=True) for e in entries.get(source, []))
            if commands == item["commands"] and all(
                    contents.of(path) == digest for path, digest in item["files"].items()):
                clean[source] = item["key"]
        with tempfile.NamedTemporaryFile("w", dir=cache, delete=False) as out:
            json.dump(clean, out, indent=0, sort_keys=True)
        os.replace(out.name, os.path.join(cache, KEYS_FILE))


def main():
    if len(sys.argv) >= 6 and sys.argv[1] == "select":
        select(sys.argv[2:])
    elif len(sys.argv) == 4 and sys.argv[1] == "store":
        store(sys.argv[2:])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
