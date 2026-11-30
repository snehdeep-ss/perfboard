# packaging: perfboard's container image (L1-T5)

One image holds everything a user needs to let Claude work on their KiCad board: `perfboard-engine`, the schematic
worker `perfboard-schematic` it starts (since 0.2.0; ADR-0030), the KiCad libraries and the three data files they
read, and the MCP adapter with its locked Python packages. Claude Code or Claude Desktop starts it over stdio
(MCP's plain pipe: no ports), with the user's project folder mounted at `/boards`. Not in it, by the launch plan's decisions: Freerouting, KiCad's footprint libraries, any telemetry. The
entry point starts the adapter with `--no-freerouting`: `route_board` offers perfboard's in-house router only (no
`rip_up`), and a route that names Freerouting gets a plain answer ("Freerouting is not in this build of
perfboard ...: build perfboard from source") and changes nothing (BACKLOG B494). The schematic tools are off unless
the image is started as `IMAGE mcp --schematic` (below, "The schematic tools"): without it the image offers 0.1.0's
tools and instructions, unchanged.

| File | What |
|---|---|
| `make-image.sh` | builds the image in one go from the checked-out commit (build machine only: it starts a full build) |
| `Dockerfile` | the image; only `make-image.sh` stages its context |
| `Dockerfile.build`, `container-build.sh` | the build container (the compilers and libraries, from the same Ubuntu day as the image) and the script that runs inside it: builds the engine and the schematic worker at `/srv/perfboard` and stages both (L1-F4, B495) |
| `perfboard-entry.sh` | the entry point, `/opt/perfboard/bin/perfboard` in the image: `mcp` (the default; `mcp --schematic` adds the schematic tools), `doctor`, `demo`, `engine ...`, `version`, `--version` |
| `scan-image.sh` | looks for strings in every file's contents, file names, link targets, labels and history of an image; fails closed (`check-image.sh` step 12 uses it) |
| `check-image.sh` | proves an image: size, no network, `hello`, one MCP session, the version, file owners, the folder unchanged (also with KiCad's two lock files held through a session, as KiCad holds them: step 7b, exit check 6), licences (8b: KiCad's and its bundled libraries', against KiCad's folder list at the pin), `doctor`, `demo`, the schematic part (13: `ldd` of both programs, one session with `mcp --schematic`); with `BASELINE_IMAGE` (or `BASELINE_TOOLS`, that image's saved tool list), the default tool list against the last release's (4b) |
| `kicad-licences.sh`, `kicad-thirdparty-licences.txt` | KiCad's licence files and those of each library in KiCad's `thirdparty/` (the engine has many built in): `copy` puts them in the image at their own paths with an index, `check` proves a copy against KiCad's folder list at the pin; the list names the texts for the few libraries with no licence file of their own, and the notices of others' code inside KiCad's own folders |
| `mcp_check.py` | the scripted MCP session `check-image.sh` runs, started the way Claude starts the image: open, place, route, full DRC, the physics checks (`check_physics`, exit check 4), picture, save; `--steps schematic` the schematic session, `--steps tools` the tool list only |
| `spike/s1`, `spike/s1b` | L1-S1 and S1b's throwaway scripts (KiCad 9 and 10 opening our files); kept for later checks |

## Build it (on the build machine)
```bash
packaging/make-image.sh                       # localhost/perfboard:<short commit>, the engine's version
packaging/check-image.sh localhost/perfboard:<short commit>
```
`make-image.sh` refuses a tree with changed tracked files: the image is made from a commit. It builds the build
container (once; Podman keeps it), runs `scripts/build.sh` in it (below), runs `scripts/mcp-setup.sh` on the host,
then stages `build/image/ctx/`: the engine and the schematic worker, the KiCad libraries `ldd` finds in that build
for either (each under the name the program asks for), `schemas/*.json`, the adapter in the repo's layout,
`uv.lock`'s packages as a hashed requirements file, the licence files and a `VERSION` file. Out: `build/image/<short commit>/` with the build logs, the size,
`build-machine.txt` (this machine's home folder and user name, for `check-image.sh` step 12; never in the repo or
the image), `perfboard-engine.system-libraries.txt` and `perfboard-schematic.system-libraries.txt` (the system
libraries each links, as `ldd` found them in the build container; the log names those only the worker needs) and
(Podman) `manifest.txt`: every file in the image with its mode, owner, size and sha256.
`CONTAINER_TOOL=docker` builds with Docker instead (not tried here; no manifest then).

## The build container (L1-F4, B495)
The engine is built in a container, not on the machine: `packaging/Dockerfile.build` (the pinned `ubuntu:24.04` and
the same day of Ubuntu's archive as the image; the package list is `scripts/install-deps.sh`, which is the one list),
and `make-image.sh` runs it with the checkout mounted at `/srv/perfboard`. So every path the compiler writes into the
engine and KiCad's libraries (`__FILE__`, KiCad's configure-time `-D` paths) is `/srv/perfboard/...`, whoever
builds and wherever the checkout is. The container's root is the machine's user (rootless Podman), so the files it
makes belong to that user. The build folder is `build/image-release` and the compiler cache `build/image-ccache`,
both in the checkout's ignored `build/`.
- **Network:** two steps have it: `podman build` of the build container (apt, from the snapshot) and of the image (apt,
  pip by hashes). The compile (`podman run ... --network none`) has none. Nothing is pushed, nothing logged in to.
- **`__DATE__` and `__TIME__`:** KiCad's `libkicommon` holds them. The container runs with `SOURCE_DATE_EPOCH` set to the
  commit's time, which GCC uses in their place, so two builds of one commit give the same bytes.
- **The build container's image** is `localhost/perfboard-toolchain:<hash of Dockerfile.build and install-deps.sh>`.
  Before L1-T11 it had another name; on a build machine that still holds tags of the old name, remove them by hand
  (`podman images` lists them, `podman rmi <name:tag>` removes one): `make-image.sh` never uses them again.
- **`--no-cache`** builds the build container's and the image's steps again, removes the build folder and the cache and turns the compiler cache off: a build from nothing.
- **`--source TEXT`** is passed as `PERFBOARD_SOURCE_ADDRESS` (`scripts/build.sh` reads it); **`--version`** must equal
  `PERFBOARD_VERSION` in `CMakeLists.txt`, and after the build `make-image.sh` runs the image's `engine --version` and
  checks the version, the commit, KiCad's pin and the source line.

### Exit check 10: building from source in a container
The same build container is the "fresh `ubuntu:24.04`" of exit check 10 (its packages are `scripts/install-deps.sh`'s).
In a fresh checkout (not one that holds a host build: the build folder remembers its paths):
```bash
podman build -f packaging/Dockerfile.build -t perfboard-toolchain <a folder holding a copy of scripts/install-deps.sh>
podman run --rm -v "$PWD":/srv/perfboard -w /srv/perfboard perfboard-toolchain \
  bash -c 'scripts/bootstrap.sh && scripts/build.sh && scripts/test.sh'
```
(`bootstrap.sh` and the tests fetch KiCad and Freerouting, so this run has the network; the time is what the exit check
records.) Run from a fresh clone on the build machine (L1-T12b, 2026-11-23): bootstrap 49 s, build 900 s, `test.sh`
682 s (Freerouting built from source in it), 1,631 s in all, 1,832 tests passed; the clone takes about 7 GB.

## The commit the engine names (B825)
The engine's commit (the journal header, `--version`) is 8 characters of `HEAD`, and `-dirty` after them when tracked
files have changes, as `git describe --dirty` judges it (`cmake/WriteBuildStamp.cmake`). Files git does not track do
not count; nor does KiCad's own working tree (our patches, the files the engine writes into KiCad's demos), but KiCad
at another commit than the pin does. `scripts/build-commit.sh` says the same for the scripts that compare (smoke's
journal check). `make-image.sh` still refuses a changed tree, so an image never carries `-dirty`.

Options: `--version LABEL` (default: the engine's own; a label that differs is refused), `--source TEXT` (where the
source is published; it goes into the engine's build and the label `org.opencontainers.image.source`; the default
"not published yet" is for a build of a commit that is not public; the release image is built from a checkout of
the public repo with its https address), `--tag NAME`, `--no-cache`.

## Run it: the lines for Claude
`IMAGE` below is the image's name (`localhost/perfboard:<commit>` here; the published name comes with L1-T14).
Every line has `-i` (MCP talks over stdin and stdout), `--rm` (nothing kept after the session), `--init` (a small
init passes Claude's stop signal on, so `docker stop` doesn't wait 10 s and kill), `--network none` (the engine
needs no network: the check runs every session that way) and no port.

**Pull the image first** (`podman pull IMAGE` or `docker pull IMAGE`, about 290 MB). Otherwise the first session
pulls it while Claude waits for the server to start, and Claude may give up first. If a start is still too slow,
Claude Code takes a longer start timeout in milliseconds: `MCP_TIMEOUT=60000 claude`.

**Claude Code on Linux, or in WSL2 on Windows**, from the project folder:
```bash
# Podman (rootless): the container's root is you, so saved files are yours
claude mcp add perfboard -- podman run -i --rm --init --network none -v "$PWD":/boards IMAGE
# Docker: the entry point switches to the folder's owner, so saved files are yours, not root's
claude mcp add perfboard -- docker run -i --rm --init --network none -v "$PWD":/boards IMAGE
```
`claude mcp add` stores the folder as it is now (`$PWD` is expanded once). A 4-layer route can take minutes:
start Claude Code with `MCP_TOOL_TIMEOUT=1800000 claude` (milliseconds). In WSL2, keep the project in WSL's own
file system (`/home/...`), not under `/mnt/c`: the engine reads it many times.

**Claude Desktop on Windows with Docker Desktop** (not run: L1-T12, L1-T13), in `claude_desktop_config.json`
(Settings, Developer, Edit Config):
```json
{
  "mcpServers": {
    "perfboard": {
      "command": "docker",
      "args": ["run", "-i", "--rm", "--init", "--network", "none",
               "-v", "C:/Users/you/kicad/my-board:/boards", "IMAGE"]
    }
  }
}
```
Claude Desktop starts the program itself, with no shell, so the folder is written out in full; forward slashes
work in Docker Desktop and need no escaping in JSON.

**Claude Desktop on Windows with Docker or Podman inside WSL2** (no Docker Desktop; not run: L1-T13):
```json
{
  "mcpServers": {
    "perfboard": {
      "command": "wsl.exe",
      "args": ["-e", "podman", "run", "-i", "--rm", "--init", "--network", "none",
               "-v", "/home/you/kicad/my-board:/boards", "IMAGE"]
    }
  }
}
```
Use `docker` in place of `podman` if that is what WSL has; add `"-d", "<distro>"` before `"-e"` if it is not the
default distro.

**macOS**: the Docker line above, with a `/Users/...` folder. It may work; it is not tested (Q50 a). Apple Silicon
runs this x86-64 image by emulation.

Which lines ran: the Podman line on Linux (Ubuntu 24.04, rootless Podman 4.9.3) through `check-image.sh`. The
Docker and Docker Desktop lines are written from Docker's documented behaviour and **not run here**; L1-T12 runs
them (`CONTAINER_TOOL=docker packaging/check-image.sh IMAGE`), L1-T13 the user on Windows.

Optional, safe to add to any line: `--read-only --tmpfs /tmp --cap-drop ALL --security-opt no-new-privileges`. With
`--cap-drop ALL` under Docker the entry point can't switch users, so add `--user "$(id -u):$(id -g)"` there.
On Fedora or RHEL (SELinux), add `--security-opt label=disable`, so the container may read the folder. **Don't use
`:Z` on the mount**: it relabels the folder and everything in it on the host for good, which harms a folder that
other programs use (a home folder, for one).

### The schematic tools (0.2.0): `mcp --schematic`
**Keep `--network none` with the switch.** The worker's ERC loads the project's symbol libraries as `kicad-cli`
does (`src/perfboard/kicad_sch/SchematicErc.cpp`). A project whose `sym-lib-table` names a KiCad HTTP library could
make KiCad's code call that address if the container had a network (not checked or blocked yet: BACKLOG B974).
The image carries the schematic worker, and the engine finds it beside itself in `/opt/perfboard/bin/` with no
setting. Its tools (open, change by meaning, lay out, ERC, sheets, pictures, save; the adapter's README) are **off
by default**: add the two words `mcp --schematic` after the image's name in any line above, for example
```bash
claude mcp add perfboard -- podman run -i --rm --init --network none -v "$PWD":/boards IMAGE mcp --schematic
```
(in `claude_desktop_config.json`: `..., "IMAGE", "mcp", "--schematic"]`). Without it the image gives exactly 0.1.0's
24 tools and instructions (`check-image.sh` step 4b compares them with a baseline image). `save_schematic` writes into
`perfboard-out/<folder>/` like `save_board`, as the folder's owner. `IMAGE version`, `IMAGE --version` and `doctor`
(an `[info]` line after its checks) say whether the schematic part is here; a worker that is there but does not start
fails doctor's versions check ("pull the image again"). Nothing new ships for it: no schematic demo, no symbol
library (the AI gives each symbol's KiCad text); `check-image.sh` step 13 opens the mounted multichannel demo's own
schematic read only and draws a new one from our test transactions, both from the host.

### Check that it works: `doctor` (L1-T6)
After the pull, and before connecting Claude, run it once from the project folder:
```bash
# Podman (rootless)
podman run --rm --init --network none -v "$PWD":/boards IMAGE doctor
# Docker
docker run --rm --init --network none -v "$PWD":/boards IMAGE doctor
```
It needs no network (the line above gives it none), no Claude and no `-i`. It prints one line per check: `[ok]`, or
what is wrong and `Fix:` what to do (`[skip]` when an earlier check failed), then `RESULT: ...`. The exit code is 0
only when every check is ok. The checks: the engine starts; the demo board (KiCad's small `ecc83` demo, carried in
the image at `/opt/perfboard/third_party/kicad/demos/ecc83/`) opens; the versions (the engine's own: perfboard's version,
its commit, its KiCad by name and commit, the newest board file it reads); the demo board routes completely; the board
file versions it writes (the newest, and one for each older KiCad the engine names: each file must hold the version
the engine said); `/boards` is readable and holds a `.kicad_pcb`; `perfboard-out/` in it can be written; the
engine stops. Then one `[info]` line says whether the schematic part is here (0.2.0). With no `-v`, or with `:ro` on it, it fails with a clear line, and the fix in the same line:
```bash
podman run --rm --init --network none IMAGE doctor                       # no folder mounted: exit 1
podman run --rm --init --network none -v "$PWD":/boards:ro IMAGE doctor  # read-only: exit 1
```
It writes a copy of the demo into the container's `/tmp`, and, in your folder, `perfboard-out/` (only if it is not
there) with one folder and one small file, and removes only what that run made. A normal end and Ctrl-C leave nothing
behind; a kill (`docker kill`, a power cut) can leave `perfboard-out/.doctor-<hex>/probe`, which the next run removes.
Your own files and any earlier saves are not touched. A from-source install runs `adapters/mcp/run.sh doctor
--board-root FOLDER` (the adapter's README). `check-image.sh` runs all of this on every image (its step 10: every
file's sha256 and every folder's name the same before and after; no private name in the output).

### Get the demo board: `demo` (B686)
The 10-minute demo (the public page `demo.md`) routes KiCad's multichannel board, and the image carries it. From a
new, empty folder, one command copies it into `perfboard-demo/` inside that folder:
```bash
# Podman (rootless)
podman run --rm --init --network none -v "$PWD":/boards IMAGE demo
# Docker
docker run --rm --init --network none -v "$PWD":/boards IMAGE demo
```
From a source install: `adapters/mcp/run.sh demo --board-root FOLDER` (the folder is optional: default the current
one). It needs no network, no engine and no Claude. It prints what it wrote (each file and its size) and the line to
say to Claude next: `Open perfboard-demo/multichannel_mixer.kicad_pcb and tell me what you see.` Its first line says
`... is now in perfboard-demo/ in /boards (your folder).` and the second holds the licence address.
- **What is copied, byte for byte** (sha256 checked as each file is written, and by `check-image.sh` against the
  pinned demo): `multichannel_mixer.kicad_pcb` (2,000,139 bytes), `multichannel_mixer.kicad_pro` (15,273),
  `fp-lib-table` (147) and `multichannel_mixer.pretty/` (7 footprint files, 82,185 bytes). The image carries exactly
  these, from KiCad's pinned commit, at `/opt/perfboard/third_party/kicad/demos/multichannel/`, the repo's own
  layout. **Left out:** the schematics (`multichannel_mixer.kicad_sch`, `channel_strip.kicad_sch`), their symbol
  library and table, and `multichannel_mixer-unrouted.kicad_pcb`: the engine reads none of them (a route, the DRC and a
  save use the board, its project and the footprint library), and the demo uses the routed board, whose own tracks the
  route clears. About 2.4 MB stays out of the image.
- **It never writes over anything.** `perfboard-demo/` is made by one `mkdir`: if a folder, a file or a link (even a
  broken one) has that name, it prints one line, exits 1 and changes nothing. Each file is made "create only".
- **It writes only inside the mounted folder**, only in that one new folder, and never under perfboard's own
  `third_party/`. A copy that fails (a full disk, say), or is stopped with Ctrl-C, removes what it made. A kill or a
  power loss can leave a half copy: the next run then says `perfboard-demo` already exists, and its line says to remove
  it and run again. A full disk gets its own fix (`free some disk space, then run it again.`); `doctor` says the same.
- **`demo` takes no options in the image**: the entry point always uses the mounted `/boards`, so `IMAGE demo
  --board-root /tmp` is refused (exit 2, `perfboard: demo takes no options ...`) and writes nothing.
- **A missing or read-only mount** gets one line with its fix, as `doctor` words it, and exit 1: no `-v` gives `no
  project folder: /boards is not there. Fix: mount your project folder: -v "$PWD":/boards`; `:ro` gives `perfboard-demo/
  in /boards can't be made (Read-only file system) ... Fix: mount the folder without :ro`.
- **Whose files:** the entry point switches to the folder's owner as for every command (next section), so the files are
  the user's. It prints only the folder as typed (`/boards`), no path of the machine.
- **Licence:** KiCad's demo files are CC BY-SA 4.0, unchanged; `licenses/SOURCE.md` names this demo with the ecc83 one
  (the credit line is BACKLOG B668).

### Whose files: the user id
`save_board` writes only into `perfboard-out/` in the mounted folder, and those files must be the user's
(BACKLOG B485). The image solves it in the entry point, with no option to remember. When it starts as root and
`/boards` belongs to another user id, it runs everything as that user id and group (`setpriv`), with no way back to
root (no new privileges, no capabilities); when `/boards` shows as root's, or it doesn't start as root, it switches
nothing. So:
- **Docker on Linux** starts the container as root; the folder is the user's, so the entry point switches to the
  user, and the files are the user's. (Checked here by its twin: a folder of another user id under Podman.)
- **Rootless Podman** (the default on Fedora, and here) maps the container's root to the user. The folder shows as
  root's, nothing is switched, and root's files are the user's on the host.
- **Docker Desktop** (Windows, macOS) shares folders through its own layer, and what owner it shows depends on that
  layer (on macOS often the user's id, on Windows often root). Either way the entry point does the right thing:
  it switches to the shown owner, or, for root, it leaves root, whose files Docker Desktop writes as the user's on
  the host. Not run here (L1-T12, L1-T13).
- `--user UID:GID` and Podman's `--userns=keep-id` work too: the entry point is then not root and switches nothing.

Setuid programs left in the image (Ubuntu's base): `su`, `passwd`, `gpasswd`, `newgrp`, `chsh`, `chfn`, `mount`,
`umount`. After the switch they can't raise the process (no new privileges, empty bounding set): the check reads
`NoNewPrivs: 1`, `CapBnd: 0000000000000000` and `CapEff: 0000000000000000` on the adapter's process.

Any user id works: the engine's home is `/tmp/perfboard-home` (its KiCad settings and job folders), made by the
entry point for whoever runs. In `mcp` mode the adapter's own rule keeps the mounted folder read-only apart from
`perfboard-out/`. The mount itself is writable, so `engine ARGS` (a developer's command) can write anywhere in
it; mount with `:ro` for that.

## What is in the image
**Since 0.2.0 the image is bigger, for every user, with the switch or not:** 784,929,877 bytes unpacked and about
277 MB as `gzip -6` of `podman save` (the check image `96545594`, 2026-11-30), with 334 packages. The worker links
wxWidgets' web view, so WebKitGTK, GStreamer, ICU and libxml2 come in (BACKLOG B973 wins that back). The table
below is 0.1.0's and has not been measured again.

Measured on the image of `d28c949` (2026-11-18): **479,878,186 bytes unpacked** (Podman's size), **173,391,368
bytes** as `gzip -6` of `podman save` (about what a pull downloads). L1-S2's spike was 867 MB and 316 MB.

| Part | Where | Size (`du`) |
|---|---|---|
| `ubuntu:24.04` and the runtime packages: 252 in all, from Ubuntu's archive of 2026-11-18 | `/usr`, `/var`, `/etc` | 292 MB |
| `perfboard-engine` (not stripped: its symbols make KiCad's stack traces readable) and the entry point | `/opt/perfboard/bin` | 74 MB |
| KiCad's five libraries: `libkicommon`, `libkigal`, `libkiapi`, `libkicad_3dsg`, `libkicad_3d_import` | `/opt/perfboard/lib` | 36 MB |
| KiCad's three `schemas/*.json`, the only data files the engine reads | `/opt/perfboard/schemas` | 20 KB |
| the adapter (`perfboard_mcp` and the code made from `proto/`) | `/opt/perfboard/adapters` | 1.2 MB |
| the demo board `doctor` routes: KiCad's `ecc83` demo, CC BY-SA 4.0 (L1-T6) | `/opt/perfboard/third_party/kicad/demos/ecc83` | 0.2 MB |
| its 30 Python packages from `uv.lock`, on Ubuntu's Python 3.12 | `/opt/perfboard/venv` | 65 MB |
| licences (KiCad's with those of its bundled libraries), `SOURCE.md`, `VERSION` | `/opt/perfboard/licenses`, `/opt/perfboard/VERSION` | 630 KB |

Not in it: `perfboard-client` (a developer's tool), Freerouting, KiCad's footprint libraries, pip.

`KICAD_RUN_FROM_BUILD_DIR` stays as the engine sets it: KiCad finds its "build root" by walking up from the
program's folder to one holding `schemas/*.json`, and `/opt/perfboard` is that folder (L1-S2). The engine and the
KiCad libraries find each other by a path relative to their own folder (`$ORIGIN`, set by `patchelf` while
building), not by the build machine's folders that the build wrote into them, so no `LD_LIBRARY_PATH` is needed.

## Size: what was taken out, and what it saved
KiCad's libraries link GTK, wxWidgets, OpenCASCADE and Poppler, and apt pulls in what those packages depend on.
Every library `ldd` lists must stay (the program doesn't start without it), but much of what apt pulls is not a
library the engine loads. Each group below was taken out of L1-S2's image, one after another, and the same checks
run each time: `hello` with the full DRC on multichannel and on tinytapeout (outline-font text), a route by
perfboard's in-house router over gRPC, and an MCP session (open, route, DRC, picture). **Every answer stayed the same** (the counts, the DRC by
type, 100 % of 200 connections and 42 vias, the picture's size). Sizes are the packages' installed sizes.

| Group | Packages | Saves |
|---|---|---|
| GL drivers and LLVM: the engine never makes a GL context | `libllvm20`, `mesa-libgallium`, `libgl1-mesa-dri`, `libglx-mesa0` and 18 small ones | 181 MB |
| OpenCASCADE's data files and its Draw tool (no STEP export in a session) | `occt-misc`, `libocct-draw-7.6t64`, `libtcl8.6`, `libtk8.6` | 72 MB |
| icon themes and GTK's data (no window is ever made) | `humanity-icon-theme`, `adwaita-icon-theme`, `ubuntu-mono`, `hicolor-icon-theme`, `libgtk-3-common`, ... | 49 MB |
| systemd and D-Bus | `systemd`, `dbus`, `dconf-service`, ... (14) | 21 MB |
| ICU and libxml2 (back in since 0.2.0: the schematic worker's WebKitGTK links them) | `libicu74`, `libxml2` | 37 MB |
| **all five** | 50 packages | **360 MB** |

Also gone after building: pip and `python3-venv` with its wheels. dpkg removes the five groups with
`--force-depends`, so `apt` calls their dependents broken: this image is not meant for adding packages to.

What stays and why: the system libraries the engine loads, 153 MB (`ldd`, file sizes): OpenCASCADE 47 MB,
wxGTK and GTK 22 MB, OpenSSL, gRPC, protobuf, Poppler, GLib and many small ones. Dropping the GUI side of them needs
KiCad's libraries linked without it, a build change (BACKLOG B473). Also Python's standard library and Ubuntu's
base. **Checked, not just measured:** a board load, the full DRC, a route by perfboard's in-house router, a
picture and a save for KiCad 9.0 all run in the final image (`check-image.sh`).

## The font
**DejaVu** (`fonts-dejavu-core`, with `fonts-dejavu-mono` that it pulls in: 8 files, 3.5 MB). Its licence is the
Bitstream Vera licence with DejaVu's changes in the public domain: free to use and pass on
(`/usr/share/doc/fonts-dejavu-core/copyright`). L1-S2's note (and BACKLOG B472) said the image had no fonts; in
fact apt had pulled DejaVu in through fontconfig. It is now named on purpose. KiCad's own stroke font is built into
its code and needs no file; DejaVu is what fontconfig gives for any outline font a board names and the image
lacks: tinytapeout names FreeMono and Liberation Mono, both get DejaVu Sans Mono, the same as on the cloud
machine, and its `hello` gives the same DRC by type in the image as from the build tree.

What that means for a user: text in an outline font the image doesn't have is drawn with DejaVu's shapes. So
pictures, and the DRC near that text (silk and text clearances, silk over copper), can differ from the designer's
own KiCad, which draws it with the real font. DejaVu has no Chinese, Japanese or Korean letters. Text with "embed
fonts" on carries its own font (KiCad 9 and newer); no test board of ours is a KiCad 9 board with embedded fonts
yet (BACKLOG B498).

## The version
The image carries its commit three ways, and the check compares them:
- the label `org.opencontainers.image.revision` (the full commit) and `org.opencontainers.image.version`
  (`--version`, default `0.0.0-dev`: L1-T10 sets `v0.1.0`);
- `/opt/perfboard/VERSION`, printed by `docker run --rm IMAGE version`;
- the engine's own commit, written into every journal it saves (`perfboard-out/<board>-<n>/<board>-<n>.journal.jsonl`,
  `engine_commit`).

The engine says its own version: `IMAGE engine --version` prints perfboard's version (the root `CMakeLists.txt`,
`PERFBOARD_VERSION`), the engine's commit, its KiCad (by name and commit), the board file versions it reads and
writes, and the source address (`--source`, or "not published yet"). Since L1-F4 the image's label and `VERSION` file
take that version (`make-image.sh` refuses a `--version` that differs), `--source` goes into the build, `IMAGE version`
prints the `VERSION` file and then the engine's lines, and `IMAGE --version` runs the adapter's `--version` (the
adapter's line, then the engine's lines; its fix words in the image are "pull the image again."). Since 0.2.0 both
end with one line on the schematic part (here, not in the image, or broken). `check-image.sh`
checks all three print the four facts.

## The licences and the source
`/opt/perfboard/licenses/` holds the repo's `LICENSE` (GPL-3.0-or-later), `NOTICE` (which part has which licence,
the credits) and `THIRD-PARTY.md` (what the image carries that others made), the Apache-2.0 texts of `proto/` and
`adapters/mcp/` at `licenses/proto/LICENSE` and `licenses/adapters/mcp/LICENSE`, KiCad's licence files (its root
`LICENSE*` texts, and in `licenses/kicad/thirdparty/<library>/` each bundled library's own licence files, with
`thirdparty/INDEX.md` naming which file or text covers which library, and in `licenses/kicad/notices/<name>/` the
notices of others' code inside KiCad's own folders), our patches to KiCad, and `SOURCE.md`: the
commits and where the source is published (`--source`; "not published yet" until the release build sets the public
repo's address). Ubuntu's packages keep their own in
`/usr/share/doc/<package>/copyright`; the adapter's Python packages in their `*.dist-info` folders in
`/opt/perfboard/venv`. L1-T11 audits them; `check-image.sh` lists them.

## Reproducible enough
Two builds of the same commit with `--no-cache` (2026-11-18, `d28c949`) gave **the same image**: the same image ID
(`ebd05982...`), the same nine layers, and `manifest.txt` equal line for line (8,159 files, each with its sha256).
The build log shows every package from the snapshot (253 downloads); the only live ones are `openssl` and
`ca-certificates` in the throwaway stage that supplies apt's certificates.
What makes that so:
- the base by digest and the packages from one day of Ubuntu's archive (`snapshot.ubuntu.com`); the Python
  packages by `uv.lock`'s hashes;
- `podman build --timestamp` with the commit's time, so every file's time and the image's date come from the commit;
- no logs, apt lists, debconf backups, `ldconfig` or fontconfig caches, or machine IDs left in a layer; Python's
  bytecode made once, by content hash.

What still differs, or could:
- **The certificate authorities apt uses** to reach the snapshot over https come from the live archive, in a
  throwaway stage, and are read through a build mount: no layer holds them. Every package in the image comes from
  the snapshot, ca-certificates and OpenSSL included. (Before the review the first stage installed ca-certificates
  from the live archive, which also brought a live `openssl`; that is gone.)
- **The programs** are built in the build container at `/srv/perfboard` (L1-F4), so a build of the same commit on any
  machine holds the same paths; `__DATE__` and `__TIME__` come from `SOURCE_DATE_EPOCH`. `check-image.sh` step 12
  looks for the build machine's home folder and user name in every file of the image.
- **Docker** builds have no `--timestamp` here: their file times and dates differ from build to build.
- A first build of a fresh base pulls `ubuntu:24.04` by digest; the tag itself moves, the digest does not.
