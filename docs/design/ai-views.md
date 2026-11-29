# AI views: the format

The AI never reads KiCad's files (ADR-0006). It asks the engine for **views**: short JSON made for a
language model to read. `Query` returns one in `QueryResponse.items_json`, with a one-line `summary`.
This page is the format. The code that writes it is `src/perfboard/api/AiViews.cpp`. Change the two together,
and update the golden files in `tests/integration/api/golden/` (ecc83 footprints, the GND net on ecc83
and on multichannel, multichannel's unrouted connections, multichannel's regions, One-Air-Max's decoupling).

## Rules for every view
- **Names, not IDs.** Parts by refdes (`"R12"`), nets by name. Every part has a **name no other part has**
  (M4-T11): its refdes when no other part uses it; else the refdes, `@` and 8 hex digits of its ID
  (`"STITCH1@1a2b3c4d"`; `"@1a2b3c4d"` for an empty refdes; for KiCad's old IDs,
  `00000000-…-000054a581e5`, the digits after the zeros: `"J1@54a581e5"`; more digits if 8 still clash).
  A UUID (KiCad's item ID) appears only where a refdes is not enough: when the same refdes is used twice.
- **Units:** millimetres, rounded to 1 µm (at most 3 decimals). Degrees, at most 1 decimal. A whole
  number is written without a decimal point (`90`, not `90.0`). Board axes: x to the right, y **down**
  (KiCad's).
- **Short keys; defaults left out.** A key that is missing has its default (below).
- **Sorted.** Parts in natural refdes order: `C1, C2, R2, R10, U1`. Exactly:
  - a run of digits compares as a number (`R2` before `R10`, any length);
  - any other character compares by its byte value, so capitals come first (`C2` before `c1`);
  - a name that is the start of a longer one comes first (`U1` before `U1A`);
  - the same number written with different leading zeros compares as text (`R01` before `R1`);
  - two parts with the same refdes: by UUID.
- **Capped.** At most `max_items` entries (0 means 200). If more matched, `"more": N` says how many were
  left out. The summary says so too.
- **Same bytes, every time.** The same board state gives the same bytes, in any engine process.

## Footprint view (M3-T8; nets, groups and regions M4-T10)
Asked with `QueryRequest.items` or `QueryRequest.region` (a box in nm; every footprint whose box touches it).
An `items` query names footprints by refdes or uuid, and since M4-T10 also by:
- `net`: every part with a pad on that net;
- `group`: every part in that group, also inside groups within it (names as the regions view lists them,
  `group-1` for a group KiCad left unnamed);
- `region`: a placement area's parts (as KiCad assigns them: by sheet, component class or group); for any
  other rule area, the parts on its side (`F.Cu` top, `B.Cu` bottom) whose courtyard box touches the area's
  outline (exactly, not its box).

A group or region can also be named by its `id` (the regions view gives it when two share a name); by name,
all of them are joined. Several names in one query are joined; a part named twice is listed once.

```json
{"footprints":[{"ref":"C1","val":"10uF","fp":"Footprints:CP_Radial_D10.0mm_P5.00mm","at":[141.605,99.695],
"rot":90,"box":[136.33,91.92,146.88,102.735],"pads":2}],"more":3,"unknown":["R99"]}
```

| Key | Meaning | Default when missing |
|---|---|---|
| `ref` | reference designator | (always there) |
| `name` | the part's unique name (as the net and unrouted views call it); only when it differs from `ref` (the refdes is used twice, or is empty) | its `ref` |
| `id` | KiCad UUID; only when the refdes is used twice on the board, or `name` is there | none |
| `val` | value, e.g. `"10k"` | (always there) |
| `fp` | library ID, `library:footprint` | (always there) |
| `at` | anchor `[x, y]` in mm (KiCad's footprint position) | (always there) |
| `rot` | rotation in degrees, -180 to 180, counter-clockwise as KiCad shows it | `0` |
| `bot` | `true` if on the bottom side | top side |
| `lock` | `true` if the part is locked; `"group"` if it is locked because its group is (unlock the group: unlocking the part alone is refused with `LOCKED_BY_GROUP`) | not locked |
| `box` | `[x1, y1, x2, y2]` in mm: pads, body and drawings, **without texts** | (always there) |
| `pads` | number of pads | (always there) |
| `pins` | each pad's `[number, net]` in the part's pad order (`[["1","GND"],["2","Net-(IC4B-OUT)"]]`): pads with no net and repeats of a pair already listed (a thermal pad split into pads of one number) left out, at most 64; only when an `items` query finds at most 5 parts (D1-T16b) | not listed |
| `pins_more` | how many more pins past the first 64 | `0` |

Top level: `footprints` (always there, maybe empty); `more` (only when capped); `unknown` (only for an
`items` query: the names asked for that matched nothing, in the same natural order, each once. Refdes and
UUIDs as given; a net, group or region with its kind in front: `"net:VCC"`, `"group:pwr"`, `"region:ch1"`.
Not an error.)

Summary examples: `15 footprints in the region`, `3 footprints; 1 not found`,
`210 footprints in the region, first 200 shown (by refdes)`.

**Size and speed (M3-T8, 2026-10-14):** 141–166 bytes per footprint on the core boards, 151.5 on average
(target ≤ 160, set by the user on 2026-10-14 to keep the full library ID). A 20-footprint query on cm5 takes 0.46 ms (p50) / 0.69 ms (p99) over gRPC.

## Connection ends (net and unrouted views)
An unrouted connection is one ratsnest line: a straight line KiCad draws between two things that should be
joined by copper. Each end is named:
- a pad: `"U3.4"` (the part's unique name, a dot, the pad number; a pad with no number is `"U3."`). When a
  refdes is used twice on the board, the part's name has its ID digits: `"STITCH1@1a2b3c4d.1"`, so two
  different pads never share a name (M4-T11);
- anything else: its kind and where the line ends, `"via@12.5,30.1"`. Kinds: `via`, `track`, `arc`, `zone`
  (a copper fill), `item` (also for an end whose item KiCad has not caught up with yet).

The two ends of a line are written in natural order (`"a"` before `"b"`), whichever KiCad calls the
start. Lengths are straight-line distances, as KiCad counts them. A **total** is the exact sum, rounded
once: it can differ in the last digit from adding up the rounded lengths in the list. The totals equal
the metrics (`DesignMetrics.unrouted_connections` and `ratsnest_length_nm`).

## Net view (M3-T9)
Asked with `QueryRequest.net` (the exact net name, as KiCad shows it: `"GND"`, `"/VCC"`,
`"Net-(C22-Pad1)"`).

```json
{"net":"GND","pads":["C1.2","C2.2","IC3.4"],"more_pads":25,"unrouted_count":4,"unrouted_mm":98.422,
"unrouted":[{"a":"IC3.4","b":"zone@89.961,84.15","len_mm":48.752}],"more_unrouted":3}
```

| Key | Meaning | When missing |
|---|---|---|
| `net` | the net's name | (always there) |
| `pads` | every pad on the net, natural order | (always there, maybe empty) |
| `more_pads` | pads left out by the cap | none left out |
| `unrouted_count`, `unrouted_mm` | how many of the net's connections are unrouted, and their total length | (always there) |
| `unrouted` | those connections, longest first (`a`, `b`, `len_mm`) | all routed |
| `more_unrouted` | connections left out by the cap | none left out |

The cap (`max_items`) applies to each list on its own. Summary: `net GND: 28 pads, 4 unrouted connections
(98.422 mm)` or `net GND: 7 pads, all routed`.

## Unrouted view (M3-T9)
Asked with `QueryRequest.unrouted = true`: every unrouted connection on the board.

```json
{"unrouted":[{"a":"C22.1","b":"R25.2","len_mm":111.785,"net":"Net-(C22-Pad1)"}],"more":147,"count":148,
"total_mm":2656.238}
```

`unrouted` is sorted longest first, then by net name, then by `a` and `b` (natural order). `count` and
`total_mm` always cover **every** connection, also those the cap left out (`more`). Summary:
`148 unrouted connections, 2656.238 mm in all` (`, longest 200 shown` when capped), or
`0 unrouted connections: all routed`.

**Size and speed (M3-T9, 2026-10-14):** about 63 bytes per connection (multichannel: 148 connections,
9.3 KB). Over gRPC on the core boards, the unrouted view with the default cap takes 0.18–0.62 ms (p50) and
0.39–1.15 ms (p99).

## Regions view (M4-T10)
Asked with `QueryRequest.regions = true`: the board's floorplan as KiCad keeps it. Three lists:

```json
{"regions":[{"name":"auto-placement-area-/CH1/","layers":["F.Cu","B.Cu"],"box":[134.66,45.31,155.14,152.725],
"place":{"sheet":"/CH1/"},"parts":26,"outside":4},{"name":"area-1","auto":true,"layers":["F.Cu"],
"box":[109.65,74.75,124.1,80.6],"no":["pads","tracks","vias","zones"]}],
"groups":[{"name":"group-1","auto":true,"parts":26,"lock":true}],
"sheets":[{"name":"/","parts":10},{"name":"/CH1/","parts":26}]}
```

**`regions`**: every rule area (KiCad's keepouts and placement areas), by name in natural order.

| Key | Meaning | When missing |
|---|---|---|
| `name` | KiCad's name for the area; the engine's (`area-1`, `area-2`, ... in ID order) if it has none | (always there) |
| `auto` | `true`: the name is the engine's, not the board's | named on the board |
| `id` | KiCad UUID; only when two areas share a name | none |
| `layers` | the copper layers it covers, KiCad's names, top to bottom | (always there) |
| `box` | `[x1, y1, x2, y2]` in mm around its outline | (always there) |
| `no` | what it forbids: `footprints`, `pads`, `tracks`, `vias`, `zones` (copper fills) | forbids nothing |
| `place` | a placement area: where its parts come from, one of `{"sheet": path}`, `{"class": component class}`, `{"group": name}`, `{"block": ""}` (a design block) | not a placement area |
| `parts` | how many parts belong to the placement area | not a placement area, or `parts_known` |
| `parts_known` | `false`: the engine can't tell which parts belong (a design block: KiCad knows them only while its tool runs; or a rule KiCad couldn't compile) | the parts are known |
| `outside` | how many of them are not wholly inside it now: their courtyard box sticks out of the outline (exactly: a notch of the outline reaching into the box counts too; an estimated courtyard is the body on the fab layer and the pads, + 0.25 mm) | all inside |

**`groups`**: every KiCad group, by name. `name` and `auto` as above (`group-1`, ...); `id` only when two
groups share a name; `parts` (always there): its parts, also those in groups within it; `lock`: `true` if
the group is locked.

**`sheets`**: every schematic sheet that has parts, by name (KiCad's sheet path, `"/"` for the root sheet),
with `parts`. A part KiCad doesn't link to a sheet (placed on the board only) counts under `""`.

Each list is capped at `max_items` on its own; `more_regions`, `more_groups` and `more_sheets` say how many
were left out. Summary: `4 rule areas (4 placement), 4 groups, 5 sheets` (`; lists capped at N` when
capped). The board's net classes are in the model but in no view yet (the `constraints` query, B49).

**Size (M4-T10, 2026-10-14):** 66 bytes (ecc83: no areas, no groups) to 925 bytes (multichannel) on the core
boards; 99–163 bytes per rule area.

## Decoupling view (D1-T9)
Asked with `QueryRequest.decoupling`. Which nets are power and ground, and which capacitor decouples which IC
power pin, each with its reason (`src/perfboard/analysis/`: heuristics, so the reasons are there for the AI
to check). The pairs are fixed for the session: from the netlist and the board **as it was opened**, never where
parts stand now (the search must not change them); only `loop_mm` shows the current state.

```json
{"rails":[{"net":"+3V3","role":"power","why":"its name, +3V3, is a power name"},
 {"net":"GND","role":"ground","why":"its name, GND, is a ground name"}],
"pairs":[{"cap":"C7","val":"0.1uF","ic":"U1","net":"+3V3","gnd":"GND","power":["C7.2","U1.2"],
 "ground":["C7.1","U1.1"],"pin_name":"3V3","loop_mm":3.804,"why":"C7 (0.1uF) on +3V3 and GND: ..."}],
"unpaired":[{"cap":"C3","val":"22uF/16V","bulk":true,"why":"bulk (22uF/16V, at least 10 uF) on +3V3 and GND: listed, not pulled to a pin"}]}
```

**`rails`**: every net that is not a plain signal, by name in natural order:

| Key | Meaning |
|---|---|
| `net` | the net's name |
| `role` | `power`, `ground` or `unknown` (a copper zone is on it, but nothing names its role) |
| `why` | how the role was found: its name (`GND`, `+3V3`, `VCC_3V3`, ...), its typed power pins, its net class, or a zone; when the name and the typed pins disagree, the name wins and the reason says so (`(but 5 typed power pins say power)`) |

**`pairs`**: one per decoupling capacitor (refdes `C` and a number, 2 pads, one on a power net and one on a
ground net, below 10 µF), in natural refdes order:

| Key | Meaning | Default when missing |
|---|---|---|
| `cap` | the capacitor's unique name | (always there) |
| `val` | its value | (always there) |
| `ic` | the IC it decouples (refdes `U` or `IC` and a number, at least 3 pads, with pins on both nets) | (always there) |
| `net`, `gnd` | the power and the ground net | (always there) |
| `power` | `[capacitor pad, IC power pin]` | (always there) |
| `ground` | `[capacitor pad, IC ground pin]`: the IC's ground pin (typed power or named GND / VSS, not a strap tied to GND) nearest its power pin in the IC's own frame | (always there) |
| `pin_name` | the IC power pin's schematic name | the pin has none |
| `loop_mm` | the loop's length now: capacitor to IC power pin plus capacitor to IC ground pin, straight lines | (always there) |
| `guess` | `true`: nothing chose it well: it sat more than 10 mm from the pin on the board as opened, or (not on the board as opened) the spread had more than one pin to choose from | chosen |
| `why` | how it was paired: the ICs on its own sheet if any have pins on both nets, then their supply pin (typed power or named VDD / VIN, not an EN pin) nearest it on the board as opened, or the spread over those pins in refdes and pin order; "value not read" when its value text gave no capacitance | (always there) |

**`unpaired`**: decoupling-looking capacitors that get no pin: `bulk: true` for 10 µF and more (read from the
value text: `22uF`, `4u7`, `10µF 25V`), or no IC with pins on both nets. `why` says which.

Each list is capped at `max_items` on its own (`more_rails`, `more_pairs`, `more_unpaired`). Summary:
`14 decoupling pairs, 13 capacitors unpaired (12 bulk); 7 power nets, 2 ground nets and 16 unknown nets`.
Golden file: `tests/integration/api/golden/one-air-max-decoupling.json` (9,046 bytes).

**What placement does with it (D1-T10):** `OptimizePlacement` pulls every pair that is no `guess` (the `power` and
the `ground` pads, the score's `decap_distance` term). To correct the pairs, the AI passes its own in
`PlacementJob.decoupling_pairs`, pads named as here (`"cap_power": "C7.1", "ic_power": "U1.4", ...`); they
replace the detected ones for that job. `PlacementReport.decoupling_pairs` says how many the search pulled, and
`decoupling_pairs_given` whether they came with the job.

## Refused (call-level errors)
- A net query with an empty name: `INVALID_ARGUMENT` + `EMPTY_QUERY`. A net the board doesn't have:
  `NOT_FOUND` + `UNKNOWN_NET`.
- `constraints` and `sheet`: `UNIMPLEMENTED` + `UNSUPPORTED_QUERY` (constraints with `AddConstraint`,
  M5/M6, BACKLOG B49; sheets with the schematic, B52).
- No query kind, or an `items` query with no items: `INVALID_ARGUMENT` + `EMPTY_QUERY`. An item with no
  reference: `EMPTY_REF`. A region with min above max: `BAD_REGION`. A negative `max_items`: `BAD_MAX_ITEMS`.
- A view over the message limit: `RESOURCE_EXHAUSTED` + `VIEW_TOO_BIG` (lower `max_items`).
