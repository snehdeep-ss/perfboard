# Safety and trust

## perfboard sends nothing
- perfboard has no telemetry (no usage reports) and needs no network. Every line in these pages that starts the
  image gives it `--network none`, so it can't reach the network even if it tried. (Only `docker pull` uses the
  network, to download the image.)
- KiCad's code inside it is built with its crash reporter and its update check switched off.
- The MCP adapter opens no network connection: it talks to Claude over a plain pipe and to the engine inside the
  container. One Python package in it, `opentelemetry-api`, comes in with the MCP library; it is the interface
  only, with no part that could send anything.
- A source build runs outside a container, so nothing switches its network off. It can route with Freerouting,
  which is not in the image; perfboard writes Freerouting's settings before it starts, with its usage reports,
  analytics and servers switched off.

**What Claude reads is another matter.** What Claude reads (the tool answers: part and net names, counts,
pictures) goes to Anthropic as part of your chat, as anything you paste into Claude does. Think about that before
you open a private design.

## What is written, and where
- **Your board file is never changed.** perfboard reads your project and never saves over it. KiCad writes a lock
  file beside the project while it loads; perfboard removes it at once.
- **Your schematic files are never changed either** (the schematic tools, experimental and off unless you switch
  them on: [Schematics](schematic.md)). A schematic project you open is read only, and its lock file is removed
  at once, as for a board. A new schematic is kept in a temporary folder inside the container, which goes when the
  session ends: save it to keep it.
- **New files go only into `perfboard-out/`** in the folder you mount. `save_board` writes a new folder there for
  each save, and never writes over a file. `save_schematic` writes a new folder there with the name you give; a
  name that is taken is refused, and a save that fails removes what it wrote. `bug_report` writes one zip there.
- `doctor` writes one small test file into `perfboard-out/` and removes it again, with anything else it made.
- perfboard's own settings stay inside the container, in its temporary folder, and go when the session ends
  (`--rm`).

The files perfboard saves belong to you, not to root: when Docker starts the image as root, it switches to the
owner of your folder, with no way back to root.
That was checked with Podman, with folders of other users too, and with Docker on one PC (Docker Engine inside
WSL2: the saved files belonged to the folder's owner).
Not tested yet: perfboard working on a project that your KiCad has open at the same time. Close the board in
KiCad first.

## Bug reports stay on your disk
Say "make a bug report" to Claude. The tool `bug_report` packs the session into one zip in
`perfboard-out/report-<n>.zip`: a README, the versions, the session's journal (the list of changes made, and the
reason Claude gave for each) and, unless you say no, your board, its project and its rules file. It works on a
board session only, and holds no schematic.

**It sends nothing.** You decide whether to share it. Claude is told, in the tool's own words, never to upload,
attach or send the file itself. If you share it, attach it to an issue at
<https://github.com/snehdeep-ss/perfboard/issues>.

**Your board is your design.** If you attach the zip to a public issue, everyone can read your design. Open the zip
and read every file first. The files are renamed `board.*`, but your project's name is still inside them (KiCad
writes it there). If you don't want the design shared, say "make a bug report without my board": then the zip holds
the README, the versions and the journal only. The journal still names the parts that were changed and where they
went.

## Before you order boards
A wrong board can cost you an order and weeks. Open the result in your own KiCad, refill the zones, run DRC, and
review it as you would a colleague's work. What is checked and what is not: [the limits page](limits.md).

## The licence and the source
- The engine, and everything not named below, is under GPL-3.0-or-later (the file `LICENSE`), because it is built
  on KiCad's code (KiCad is GPL-3.0-or-later). The API definition (`proto/`) and the MCP adapter (`adapters/mcp/`)
  are under the Apache License 2.0 (the `LICENSE` file in each). Some pictures and files in the docs and some test
  files are others' work and keep their own licences. `NOTICE` says which part has which licence, names those files,
  with the credits; `THIRD-PARTY.md` lists what the image carries that others made, each with its licence.
- The source, with our small patches to KiCad and the KiCad commit it is built on, is at
  <https://github.com/snehdeep-ss/perfboard>.
- The image carries the licence texts, the patches and where the source is, in `/opt/perfboard/licenses/`.
  `docker run --rm ghcr.io/snehdeep-ss/perfboard version` prints the version, the commits and where the source is.
- The ecc83 and multichannel demo boards by the KiCad project, CC BY-SA 4.0, unchanged: `doctor` routes ecc83,
  and `demo` copies multichannel into your folder.
- There is no warranty: see the licence.

## A free public beta
perfboard is free, with no accounts. It is for KiCad users with 2- and 4-layer boards. "Beta" means here:
- It works on the boards we measured, and not on every board: [the limits page](limits.md) shows what it gave.
- Answers, tool names and file layouts may change from one version to the next.
- Placing parts is experimental (see [the limits page](limits.md)).
- The schematic tools are experimental, and off unless you switch them on ([Schematics](schematic.md)).
- When something goes wrong, we want to know: <https://github.com/snehdeep-ss/perfboard/issues>.
