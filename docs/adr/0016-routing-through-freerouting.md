# ADR-0016: Routing through Freerouting, as one exactly undoable step
- Status: accepted (2026-11-02, D1-T19, D1's close-out); proposed 2026-10-21 (the D1-T2 spike). **Since 2026-11-17 (M7b-T16) Freerouting is no longer the default router: Loom is (ADR-0020). Freerouting still works by name (`"router": "freerouting"`) and is the outside benchmark; what this ADR says about how it is run stays true.**
- Date: 2026-10-21

## Context
D1 must place **and route** a real board in about a minute (user, 2026-10-21, Q2 a of the D1 outline). Our own router is M7. Until
then the engine hands the board to **Freerouting**, a free autorouter (GPL-3, a separate program we never link or
ship), through the Specctra files KiCad already reads and writes: KiCad writes the board as a design file (DSN),
Freerouting writes its copper back as a session file (SES), KiCad reads that into a commit.

The D1-T2 spike (`perfboard-route-spike` and `bench/route-spike.sh`, deleted in D1-T13; numbers in the D1 plan,
"Routing spike results") ran this on 5 boards: ecc83, KiCad's multichannel demo as shipped and its finished twin,
One-Air-Max, cm5. It also found several things that would quietly break a naive bridge.

## Decision
1. **Which Freerouting.** Version 2.5.0, the Linux app bundle (`freerouting-2.5.0-linux-x64.zip`, its own Java 25
   inside), pinned by its sha256 (`e8ffca14…c03196e`) and fetched by `scripts/get-freerouting.sh` into `build/tools/`
   (D1-Q3 a). Not the plain jar (needs Java 25; we have 21) and not the native `freerouting-cli` (it crashes on KiCad
   boards and then hangs: BACKLOG B99). **Amended (D1c-T2b, 2026-11-02):** the bundle's launcher and Java runtime
   stay the release's, but the jar inside is built by us: the release's commit (`b647a2f`, tag v2.5.0), our patches
   in `patches/freerouting/`, the pinned Temurin 25.0.4.1 (the release's own runtime) and the source's own Gradle,
   in an environment of its own. FR-1 writes the release's build date and builder name, so the built jar is the
   release's byte for byte (sha256 `8d1519cf…0679`; two builds from an empty folder gave it), and brings Gradle's
   list of the sha256 of every library and plugin the build downloads, so a changed one stops the build before it
   runs. This lets later patches change Freerouting (FR-2,
   D1c-T2c: its routes the same on any machine) while the journal still names the exact build (`binarySha256`).
2. **How it runs: boxed in.** In an empty network namespace (`unshare -rn`: no network at all, no sudo needed; it replaces the `strace` check of exit check 15, since strace isn't installed), with
   analytics off (`-da`), no GUI, its settings and log in the job's own folder (`--user_data_path`,
   `--logging.file.location`; it writes only `freerouting.json` and `freerouting.log` there), under a time budget.
   The settings file it writes still says `allow_telemetry: true` (`-da` holds for the run only), so the engine also
   writes that file itself first, with telemetry and analytics off: two locks, not one. **D1-T13:** Freerouting
   stops without a profile ID in that file (a null UUID), so the engine writes the nil UUID: the same in every run,
   naming no one.
   Optimizer off (its clean-up pass after routing: `--router.optimizer.enabled=false`; `-mt 0` does not turn it
   off), neckdown off (neckdown makes a track thinner near a pin: `--router.automatic_neckdown=false`). The Java
   runtime inside also writes `/tmp/hsperfdata_<user>/<pid>`: D1-T13 turns that off (`-XX:-UsePerfData`) and points
   Java's temp folder (`-Djava.io.tmpdir`, `TMPDIR`), home and preferences at the job folder, so nothing lands
   outside it (smoke checks `/tmp/hsperfdata_*`, `~/.java` and `~/.config/freerouting`). The job folder is a fresh
   `EngineDataFolder()/route-jobs/<process>/<n>`, deleted after every run, also a failed one; a later run removes
   the folders of engine processes that were killed. **D1-T13 also:** the box is `unshare -rn setpriv --pdeathsig
   KILL <launcher>`, so Freerouting dies with the engine (checked: the engine killed mid-route, Freerouting gone);
   Freerouting gets an environment of its own (PATH, `LANG=C.UTF-8`, `TZ=UTC`, HOME and TMPDIR in the job folder,
   `JAVA_TOOL_OPTIONS`), so nothing in the engine's environment (a `_JAVA_OPTIONS`, a locale) reaches it; and
   `scripts/get-freerouting.sh` checks one sha256 over all 128 files of the bundle, not just the jar.
   **Effort (D1-T13 Q3 a, user 2026-10-24):** a pass budget (`max_passes`, Freerouting's `-mp`; 0 leaves its own
   100), so the same board gives the same session (on any machine, D1c-T2c: point 9); the time budget is only a safety
   stop (`ROUTER_TIMEOUT`, nothing changed). Stopping on time and keeping the best isn't possible: Freerouting writes its session only at the end.
3. **The DSN carries the rules DRC checks.** KiCad's export writes the net class values, which can be below the
   board's own minimums (multichannel: 0.2 mm tracks and 0.6 mm vias against minimums of 0.3 mm and 1.5 mm, so the
   routed copper failed DRC 538 times). The engine raises them: track width to the minimum ÷ 0.75 (Freerouting
   narrows a track to 75 % where the full width doesn't fit, even with neckdown off), vias to the minimum diameter,
   drill and ring (KiCad's import reads the drill back from the via's name). **Every clearance** becomes the larger
   of its rule and the board's minimum, plus 2 µm (Freerouting allows 1 µm less) plus the board's arc error (KiCad's
   export draws a rounded pad's corners as lines up to that far inside the real pad). Until D1-T16b the margin only
   came with the minimum (a floor at minimum + 2 µm), so on boards whose minimum is 0 (One-Air-Max, cm5, the
   unrouted mixer) the rules went over without it, and in the user's live MCP session a track ended 0.1994 mm from
   a rounded pad under a 0.2 mm rule. D1-T14 (B105) hands over
   three rules Freerouting can't be told directly: the **hole clearance**, as a ring on each via wide enough that the
   default clearance from its copper keeps the hole clearance from its hole (One-Air-Max's minimum drill made its
   small vias' drills as wide as their copper: 18 hole clearance errors); the **board edge clearance**, by writing the
   DSN's boundary again from the board's outline shrunk by the edge clearance less the default clearance (Freerouting
   keeps its own clearance from the boundary on top; shrinking by the whole edge clearance cost multichannel 3 to 6
   connections near its edges) and growing the board's cut-outs by the same; and **copper drawn as shapes**, inside
   footprints (One-Air-Max's fuse F2 has a copper line with no net, which KiCad's export writes only as an outline:
   2 shorts) or on the board itself (its copper rectangles beside the USB socket, on the shield's net: 3 shorts), as
   keepouts on their layers grown by the largest clearance (net ties left alone). The code is in `DsnBoard.cpp`. Still open (B105): the rules
   per net class from KiCad's DRC engine (custom rules, and the larger clearance of two classes winning: cm5's 14
   clearance errors are all on its `100ohm` class).
4. **Zones stay out of the DSN; the engine refills after.** KiCad writes each zone as fixed copper over its outline
   with windows where its fill is missing. With the fills as saved, one run didn't finish within 600 s; with them
   refilled first, Freerouting needed 181 s; with them emptied, it
   treated the big pour as a plane, connected to it with vias, and after the real refill 6–7 connections and 8 vias
   were left hanging. With the zone copper left out, every connection is routed with tracks and the refill adds the
   pour: multichannel 100 % routed, **0 DRC errors**, 24 s. **Plane layers (D1-T14, the user's answer to B106):** the
   layers the engineer typed "power" in KiCad stay closed to tracks. KiCad's export already writes them as `power`
   layers, but with their zone copper left out Freerouting routed on them anyway (One-Air-Max: 73 wires on PWR, 53 on
   GND), so the DSN switches each one off for routing: `(autoroute_settings (layer_rule PWR (active off)))`. Vias
   still pass through, and the refill puts the planes back. A `wire_keepout` over the whole board was tried first and
   dropped: Freerouting then also refused every via (One-Air-Max: 0 vias, 81 % routed).
5. **A KiCad fix, patch 0002.** KiCad's export turned every rule area into a full keepout, even one that forbids
   neither tracks nor vias (placement areas, "no copper pour" areas): multichannel came back 160 of 173 nets unrouted.
   The patch skips such areas (D1-Q6 a; to be sent upstream, B98).
6. **The import goes into our commit, and nothing else changes.** The engine strips the session's placement section
   first (KiCad would otherwise move and turn every footprint). KiCad's import removes every unlocked track and via
   and adds the session's; both land in our commit. The export flips bottom parts and back outside any commit: the
   fingerprint and the model digest after the export equal those before, on all 5 boards. **D1-T14 (the user's
   answer to B153): the board's own tracks are kept by default.** KiCad already treats a locked track as fixed: its
   export writes it as `fix` wiring, which Freerouting leaves out of its session, and its import keeps it. So the
   engine locks the unlocked tracks for the export and again for the import (and unlocks exactly those after each,
   outside any commit, as the export's flips; the fingerprint after the export equals the one before): only what is
   missing gets routed, and the kept tracks keep their IDs (multichannel as shipped: 0 of its 159 tracks removed,
   148 connections unrouted before, 1 after). `clear_existing` leaves the unlocked tracks out of the DSN (Freerouting starts
   from nothing; the import replaces them); `allow_rip_up` hands them over as `route` instead of KiCad's `protect`
   (Freerouting may move them). The ROUTE entry records which (`router.existing`), so replay imports the same way.
7. **What the journal keeps, and exact undo.** Each removed item as KiCad's own text, each created item as text with
   its ID, and the zone fills and pad/via zone-layer overrides from before. Undo removes the created items, makes the
   removed ones again from their texts, and puts the fills and overrides back: **the fingerprint and model digest
   came back exactly on all 5 boards**, including 159 removed tracks and vias (140 + 19) rebuilt from text. Every item
   text written,
   read back and written again was identical. Replay applies the record, so it needs no Freerouting.
   **D1-T12, the saved fills:** the fill polygons (2–4 MB per refill, M2-T3) are no plain data, so the record
   (`kicad::RoutingRecord`) carries them as an **opaque shared handle**, `std::shared_ptr<const SavedZoneFills>`: a
   type only the kicad library defines, so the kernel can hold the record but never look inside. This is the shared
   ownership the coding standard asks an ADR for (§2.3): copies of a record share one snapshot (the journal entry,
   the result handed back, an undo of an undo), it is never changed after it is made (`const`), and it goes when
   the last record holding it goes. The journal never writes it out (only the fill digests, which are plain data);
   after a restart the handle is empty and the undo refills instead (D1-T2 proved the refill repeatable).
   `RoutingRecord::operator==` compares the handle by pointer.
   **D1-T13, the journal (Q1 a, user 2026-10-24):** the journal FILE keeps, per route entry, the router's run
   (version, the jar's sha256, its arguments, the DSN edits, the DSN's and the session's sha256) and the session
   text Freerouting wrote, and per routing step only a summary (`RoutingSummary`: created and removed IDs, a SHA-256
   over their texts, the fill hashes after), not every item's text. **Replay takes the session text in again with
   KiCad's import, never Freerouting,** and must give the same summary (and fingerprint), so the import's own
   exactness (D1-T12) does the work and the file stays small (multichannel: one route, undo and redo in 226 KB).
   The in-memory journal keeps the whole record, so a session that replayed a journal can undo it like the
   original. An entry's undo is a list of steps (a placement record or a routing step); an undo across route
   entries applies them in order (one commit each), merging neighbouring placement steps as before. A journal
   without route entries is byte for byte as before.
8. **IDs of created items (decided in D1-T12).** KiCad would give them IDs from its ID generator, which the engine
   seeds at load: two processes gave the same IDs on 4 boards, with no clash. But other things draw from the same
   generator: a second route in one session, a DRC in between (B10), and even parsing item texts (each parsed item
   and each temporary board draws a fresh ID before the text's ID replaces it, `common/kiid.cpp`), so an undo from
   texts would change the IDs the next route gets. So the engine sets each new item's ID itself as it enters the
   commit (`RecordingCommit::ArmEngineIds`): created item k of a revision gets `kicad::EngineItemId(load
   fingerprint, revision, k)`, KiCad's name-based UUID (SHA-1 under a fixed namespace, `KIID::FromName`) of
   "perfboard-route:<fingerprint>:<revision>:<k>". A pure function: the same in every process (checked in two),
   whatever ran before. A number whose ID the board already has is skipped (`BOARD::IsItemIndexedById`), so a
   created ID never clashes; a board saved and opened again has a new load fingerprint, so new IDs never repeat
   saved ones (ADR-0012 point 2).
9. **Repeatable.** The same DSN gave the same session file byte for byte in every run: 3 runs on multichannel (as
   shipped and its twin) and One-Air-Max with the optimizer off, and on the twin with it on with 1 or 7 threads
   (threads only matter to the optimizer). The DSN's first line holds its own path and the session is named after
   the DSN's file name, so D1-T13 uses a fixed file name (`board.dsn`) and leaves line 1 out of any DSN hash; then
   two processes give the same route journal (D1-T13: smoke, multichannel, byte for byte), and a DSN exported again
   after an undo is the same (ecc83, B148).
   **At acceptance (2026-11-02, B195): only on a quiet machine.** Freerouting stops some steps by the clock, not by
   an amount of work (most likely the 1 s limit on the tidy-up after each connection; no setting turns it off). On
   One-Air-Max the same DSN gave the same session byte for byte in 3 quiet runs, and 3 different routes (96.5 to
   99.0 % routed) in 3 runs on a busy machine. The journal doesn't care: a replay applies the stored session and
   never runs Freerouting. But two `run`s of the same route can differ on a busy machine, so route numbers are
   measured on a quiet one.
   **Amended (D1c-T2c, 2026-11-02): the same route on any machine.** Freerouting patch FR-2 makes its `TimeLimit`
   count checks instead of reading the clock (every limit that steers its batch routing goes through that class:
   the pull-tights, the search for one connection, fan-out per pin); each place's checks per millisecond were
   measured with the clock first. On both demo boards every DSN gave one session, quiet and next to 8 busy threads
   (peak load 14.4–20.6): the engineer's placement in 3 quiet and 3 busy runs, each of our 3 placements in 3 quiet
   runs and 1 busy run (D1c decision 8).
   Even a quiet machine had not been enough before: the 1 s pull-tight was cut 1–3 times per run after our
   One-Air-Max placement, and one DSN gave three sessions in three quiet runs. Times still depend on the machine,
   so timings are measured one at a time on a quiet machine; routes no longer are. The engine's route budget is
   the stop for a step that never ends (`ROUTER_TIMEOUT`, nothing changed).

## Consequences
- The route step costs Freerouting's time plus 1–2 s of ours (export, import, refill, DRC): multichannel
  about 25 s, One-Air-Max about 132 s (7 connections left), cm5 about 172 s. One-Air-Max does not fit "a minute":
  the user set the targets of exit checks 13 and 14 (2026-10-21): the whole cycle ≤ 60 s on multichannel and
  ≤ 180 s on One-Air-Max, One-Air-Max's routing goal kept (≥ 98 %, no copper error type worse than the engineer's),
  the optimizer off by default.
- Freerouting does not know everything KiCad checks: solder mask bridges, a pad's own clearance on mounting holes, the
  board edge clearance (not yet passed), and copper drawn inside a footprint (One-Air-Max's F2 has a copper line with
  no net, which KiCad's export writes only as an outline: tracks crossed it, 2 shorts and 2 clearance-0 errors). The
  final DRC is the only number we report, and D1-T14 passes what it can (footprint copper as keepouts, B105).
- Freerouting stays a separate program behind a narrow file interface, so M7's own router can replace it (B84).
- **At acceptance (2026-11-02, D1's close-out):** Freerouting now takes about 510 to 630 s on One-Air-Max after
  our placement on a quiet machine (B195's runs), far over 180 s; the engineer's placement took 283 s in the demo.
  The user kept only multichannel's time in exit check 14 (D1-T18, "1c": 14.9 s, target 60 s); a faster router is M7's (B159). One-Air-Max's routing goal was not met: 97.8 %
  against 98 %, and 2 connections behind the engineer's placement under the same Freerouting (98.2 %). The user
  logged it as a shortcoming, fixed next in D1c (B196).
