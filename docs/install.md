# Install and connect

perfboard comes as one container image (a container is a sealed box that holds a program and all it needs; the
image is the file you download). It holds the engine (built on KiCad's code), the small part of KiCad it needs,
and the MCP adapter (MCP: the way Claude talks to a tool on your computer). Claude starts the image itself, for
each session, and talks to it over a plain pipe: no ports, no network.

## What you need
- A computer with an x86-64 processor (most Intel and AMD machines).
- Linux with Docker or Podman (free programs that run containers), or Windows with WSL2 (Windows' built-in Linux)
  or Docker Desktop. macOS may work; it is not tested.
- Claude Code (Anthropic's command-line Claude) or the Claude Desktop app. Claude in a web browser can't reach a
  tool on your computer.
- Your KiCad project folder: the folder that holds your `.kicad_pcb` and `.kicad_pro` files (and your
  `.kicad_sch` files, for the schematic tools).

The image is about 290 MB to download and about 790 MB on disk. (0.1.0 was about 185 MB and 500 MB: the schematic
part brings KiCad's schematic code and the system libraries it needs, switched on or not.)

## 1. Get the image
Pull it first, before you connect Claude. Otherwise the first session downloads it while Claude waits, and Claude
may give up first.
```bash
docker pull ghcr.io/snehdeep-ss/perfboard
```
With Podman: `podman pull ghcr.io/snehdeep-ss/perfboard`.

## 2. Check that it works: `doctor`
Run it once, from your project folder:
```bash
# Docker
docker run --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard doctor
# Podman (rootless)
podman run --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard doctor
```
It needs no network and no Claude, and it sends nothing. It starts the engine, routes a small demo board that the
image carries, says which KiCad versions it reads and writes, and checks that your folder can be read and that
`perfboard-out/` in it can be written. Each line says `[ok]`, or what is wrong and `Fix:` what to do. The exit
code is 0 only when every check is ok. What it prints: [The first five minutes](first-five-minutes.md).

## 3. Connect Claude

### Claude Code on Linux, or in WSL2 on Windows
From your project folder:
```bash
# Docker: the image switches to the folder's owner, so the files it saves are yours, not root's
claude mcp add perfboard -- docker run -i --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard
# Podman (rootless): the container's root is you, so saved files are yours
claude mcp add perfboard -- podman run -i --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard
```
`claude mcp add` stores the folder as it is now: Claude works on that one folder. Start `claude` from this
folder; for another project, run the add line there.

A route on a 4-layer board can take minutes. Start Claude Code with a longer tool time-out (in milliseconds):
```bash
MCP_TOOL_TIMEOUT=1800000 claude
```
If the first start is still too slow, Claude Code also takes a longer start time-out: `MCP_TIMEOUT=60000 claude`.

Tested: the Podman line on Linux (Ubuntu 24.04, rootless Podman 4.9.3). With Docker (Docker Engine 29.3.0 inside
WSL2, Ubuntu 24.04), we ran the pull, `doctor`, and the same `docker run -i` line started by Claude Desktop. We
have not run the `claude mcp add` line with Docker yet.

### Windows: where the project lives
Tested on Windows: a project in WSL's own file system, worked on from Claude Desktop, and its saved board opened
in KiCad 10 on Windows through the `\\wsl.localhost` path. The copy from `C:` is not tested yet.

With Claude Code in WSL2, keep the project in WSL's own file system (`/home/...`), not on `C:` (which WSL shows
under `/mnt/c`): the engine reads the board many times, and `/mnt/c` is slow. Windows shows WSL's files in File
Explorer under `\\wsl$\<distro>\home\...` (for example `\\wsl$\Ubuntu\home\you\my-board`; Windows 11 also takes
`\\wsl.localhost` in place of `\\wsl$`). So:
- copy your project folder from `C:` into your WSL home folder with File Explorer, through `\\wsl$`;
- run the lines above from that folder in WSL;
- open the result, `perfboard-out\...` inside that folder, with your Windows KiCad through the same `\\wsl$` path.

Claude Code run directly on Windows (in PowerShell, not in WSL) is not covered by these pages.

### Claude Desktop on Windows, with Docker Desktop
In Claude Desktop: Settings, Developer, Edit Config. Add this to `claude_desktop_config.json`, with your own
project folder in place of `C:/Users/you/kicad/my-board`:
```json
{
  "mcpServers": {
    "perfboard": {
      "command": "docker",
      "args": ["run", "-i", "--rm", "--init", "--network", "none",
               "-v", "C:/Users/you/kicad/my-board:/boards", "ghcr.io/snehdeep-ss/perfboard"]
    }
  }
}
```
Claude Desktop starts the program itself, with no shell, so the folder is written out in full. Forward slashes
work in Docker Desktop and need no escaping in JSON. Restart Claude Desktop; perfboard's tools then appear in a
chat's tools menu.

### Claude Desktop on Windows, with Docker or Podman inside WSL2
No Docker Desktop needed:
```json
{
  "mcpServers": {
    "perfboard": {
      "command": "wsl.exe",
      "args": ["-e", "podman", "run", "-i", "--rm", "--init", "--network", "none",
               "-v", "/home/you/kicad/my-board:/boards", "ghcr.io/snehdeep-ss/perfboard"]
    }
  }
}
```
Use `docker` in place of `podman` if that is what WSL has. Add `"-d", "<distro>"` before `"-e"` if it is not your
default WSL distro.

Tested: Claude Desktop on Windows with Docker inside WSL2 (the block above, with `docker` and `-d <distro>`). On
the demo board it opened, routed (200 connections), checked, made a picture and saved, and the route met no
time-out. Not tested: Claude Desktop with Podman inside WSL2, with Docker Desktop (the first block), and on
macOS. Claude Desktop's own time-out for a long tool is still not known: a route that takes minutes may be cut
off.

### macOS
The Docker line above, with a `/Users/...` folder. It may work; it is not tested. Apple Silicon Macs run this
x86-64 image by emulation, so it is slower, by an amount nobody has measured.

### Optional settings
Safe to add to any line: `--read-only --tmpfs /tmp --cap-drop ALL --security-opt no-new-privileges`. With
`--cap-drop ALL` under Docker the image can't switch to the folder's owner, so add `--user "$(id -u):$(id -g)"`
there.

On Fedora or RHEL (SELinux), add `--security-opt label=disable`, so the container may read the folder. Don't use
`:Z` on the mount: it relabels the folder and everything in it on your computer for good.

### The schematic tools (experimental)
They are off unless you add one switch to the line that starts perfboard. The line, and what was tested and what
was not: [Schematics (experimental)](schematic.md).

## Which version you have
```bash
docker run --rm ghcr.io/snehdeep-ss/perfboard version
```
It prints the image's version, its commits and where its source is.

## Build it from source instead
For Linux developers. It is long: KiCad's core is built too.

Get the source from <https://github.com/snehdeep-ss/perfboard> with `git clone`. KiCad's source is not copied into
it: it is a git submodule (a pointer to one commit of KiCad's own repository), and `scripts/bootstrap.sh` below
fetches that commit and applies our patches to it. Then, on **Ubuntu 24.04** (the only system the steps are
written for), from the source folder:
```bash
scripts/install-deps.sh   # once (sudo)
scripts/bootstrap.sh      # submodule + patches (safe to run again)
scripts/build.sh          # perfboard-engine + perfboard-client; first build is long (KiCad core, about 1 h 20 min); ccache makes rebuilds fast
scripts/test.sh           # unit + integration tests except the long ones
scripts/mcp-setup.sh      # once: the adapter's Python venv (needs uv, no sudo)
```
The first build took about 1 hour 20 minutes on a laptop, and the build folder takes about 8.8 GB. From a fresh
clone in a clean Ubuntu 24.04 container on a 16-core machine, the release check took 27 minutes in all: bootstrap
49 s, the build 15 minutes, the tests 11 minutes (Freerouting built in them, 1,832 tests passed); the folder then
held about 7 GB. The first `scripts/test.sh` also fetches
and builds Freerouting (a second router, used by the tests): about 6 minutes and 600 MB of downloads, its own Java
runtime included; about 620 MB stays on disk. `scripts/mcp-setup.sh` needs [uv](https://docs.astral.sh/uv/).

Then connect Claude Code to the adapter in your source folder, with your project folder:
```bash
claude mcp add perfboard -- /home/<you>/perfboard/adapters/mcp/run.sh --board-root <folder>
```
`--board-root` is the only folder Claude may open boards from, and where `save_board` writes `perfboard-out/`.
Add `--schematic` to that line for the schematic tools (opened projects come from that folder too, and
`save_schematic` writes into the same `perfboard-out/`).
Check it with `adapters/mcp/run.sh doctor --board-root /path/to/your/project`. The source build does not run in a
container, so nothing there switches its network off. All the options, and the Claude Desktop lines for a source
build: `adapters/mcp/README.md`. Every build step and test: `docs/build.md`.

A source build can also route with Freerouting, by name; `scripts/get-freerouting.sh` fetches it (the tests do it
for you). The image does not carry Freerouting.
