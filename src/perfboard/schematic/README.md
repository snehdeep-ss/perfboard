# schematic

`perfboard::schematic`, target `perfboard_schematic`: **the intended schematic and the proof that a drawing matches
it** (M8b, ADR-0030). Plain C++: it links `perfboard_core` only (and KiCad's bundled header-only JSON library,
PRIVATE, for `ErcJson`, `TransactionJson` and the journal's lines), no KiCad code, no board, no files, no network, so
its unit tests (`tests/unit/schematic`) link nothing else and `scripts/test-kicad-free.sh` builds it alone. KiCad's
schematic code lives in `kicad_sch` (M8b-T3), which fills these types. The op planner (M8b-T5) and the readable drawing (M8b-2: the tidy layout, the step-by-step drawing with
rules 5 to 5e, the re-layout op and its journal entry) are here; part 1's plain drawing is gone (M8b2-T7). `kicad_sch`
puts the drawing into KiCad.

| File | What |
|---|---|
| `PinType.hpp` | A pin's electrical type, KiCad's twelve, with the exact words KiCad's netlist writes (`power_in`, `tri_state`, ...). |
| `Design.hpp` | The intended design: `PinRef` (`R1.2`), `Pin`, `Field`, `Part` (KiCad's own fields as members, the user's in `fields`), `Net`, `Sheet`, `Design` (parts, nets, sheets, no-connect pins); `SortDesign` puts every list in its canonical order. |
| `Validate.hpp` | The design's own consistency: duplicate refdes, a pin number used twice on a part, a net or no-connect pin of a part or pin that does not exist, a pin on two nets, a no-connect pin on a net, an empty net, an empty or duplicate net name, a part on an unknown sheet, a duplicate sheet name, a sheet with an unknown parent. Each problem has a stable code and a plain-English text. |
| `Netlist.hpp` | The canonical netlist (`MakeNetlist`): every pin of every part in exactly one net (`NetlistNet`), a pin on no net alone in a net with no name, nets that share a pin joined into one (it keeps their other names), and the no-connect pins; `ToCanonicalText` prints it one net a line; `MakeIntendedNetlist` (M8b2-T4): the same with engine names (`N$3`, Q99) made empty, the proof's intended side. |
| `NetlistCompare.hpp` | **The proof** (ADR-0030, point 6): `CompareNetlists(intended, drawn, localNames)` matches nets as groups of pins, not names, and names every missing pin, extra pin, split net, short, net drawn under another name, and no-connect mark on one side only. M8b2-T6b (T2.10 rule 3, Q97 a): `localNames` gives, for each named net drawn with local labels, the one name KiCad gives it (`/NAME`, `/sheet/NAME`); that exact name is accepted for that net and no other; no prefix is ever stripped. |
| `Digest.hpp` | One 64-bit FNV-1a number for a design, in its canonical order, every field length-prefixed: a replayed journal step is checked against it. |
| `SExpression.hpp` | A small reader of our own for KiCad's s-expression text (lists, quoted strings with `\" \\ \n \r \t`, atoms), with line numbers. |
| `KicadNetlist.hpp` | `ReadKicadNetlist`: the netlist KiCad writes (`kicad-cli sch export netlist --format kicadsexpr`) into a `Design`. |
| `SchematicTransaction.hpp` | A change by meaning (M8b-T5): plain mirrors of the proto's `SchematicTransaction` and `SchOp` kinds (`AddSheet`, `AddSymbol`, `SetFields`, `Connect`, `Disconnect`, `NameNet`, `MarkNoConnect`, `RemoveSymbol`; `AddBlock` and `AddSchTestPoint` only to be refused). `AddSymbol` carries the symbol's text (Q62 a) or a library name. |
| `SymbolText.hpp` | `ReadSymbolText`: one KiCad `(symbol ...)` into its name, pins (every unit; the first body style only), default fields, whether it is a power symbol, each pin's end (`PinEnd`: unit, connection end in nm on the page's axes, the way a wire leaves it, length), and (M8b2-T6a-1) each drawn shape's box. Since M8b2-T6a-1 it refuses a symbol whose drawn shapes do not read (`BAD_SYMBOL`). |
| `PowerNets.hpp` | `FindPowerNets`: the power nets of a design, and which need a `PWR_FLAG` and why (the lead's rules). |
| `PartRoles.hpp` | M8b2-T4: what each part of a sheet is to the drawing (`FindSheetRoles`): the nets by kind (signal, one-pin, ground, positive and negative rail), the anchors, each small part's group (the group rule's third form, a set of anchors), its home (one anchor), its role (`PartRole`), the pin it attaches at and its up pin; `NaturalRefLess`; `ToScoredGroups` for the score's R4. Code in `PartRoles.cpp` (nets, parts, groups) and `PartHomes.cpp` (homes, roles, pins); their shared facts in `PartRolesDetail.hpp` (not API). |
| `SchematicLayout.hpp` | The drawing's memory between transactions (`SchematicLayout`: each part's origin and turn, sheet symbols' boxes, drawn items, the `#PWR`/`#FLG` counters) and its text form for the journal (`ToLayoutText`, `ReadLayoutText`; version 2 since M8b2-T6a-1). |
| `SchematicPage.hpp` | M8b2-T6a-1b (Q103 a): the pages a sheet may be drawn on (A3, A2, A1, in the order tried) and each page's drawing area (H2's), one table by one rule; `AreaOf`, `PageSizeNamed`. |
| `SchematicGeometry.hpp` | Points, the four ways, the grid, `ParseMmAsNm`; M8b2-T6a-1: `SymbolTurn` (a mirror, then quarter turns) with `TurnPoint` and `TurnDirection`, KiCad's transform in whole nm (K9). |
| `SchematicDrawing.hpp` | `DrawTransaction(layoutBefore, plan, symbolTexts)`: since M8b2-T7 every transaction drawn by the readable drawing, step by step (part 1's plain method is replaced, not kept: T2.11 T7 rule 7), the layout after and the drawing edits for `kicad_sch`; the engine's power symbol texts in three shapes (`PowerShapeOf`, B526) and `PWR_FLAG`'s, `PowerSymbolLibId`; `KicadAngleDdeg`; the types both ways of drawing share (`DrawEdit`, `DrawResult`, `SheetLayoutNote`, `DrawingProblem`). Code in `SchematicDrawing.cpp` (the entry: the texts, the parts and nets that change, the pages, the checks) and `EngineSymbols.cpp`; the step's parts are `TidyStep.hpp`'s. |
| `TidyStep.hpp` | M8b2-T7 (T2.11 T7 rules 1 to 6): the step-by-step drawing's parts, not API. `FindNetChanges` (a net is changed when its name or pins differ; a power net that stays one is kept, pruned of the ends a removed part left, `PrunePowerNet`; a renamed one keeps its items with the new name), the live page (`MakeLivePage`: every old part drawn again where it is by `DrawPartAlone`, its pins met by a rule-made wire as joined pins, the lanes of the changed nets found again by A14's geometry, each changed pin's own items made again and checked, `CheckRemade`, `CheckRetexted`), its canvas (`CanvasOf`: everything on the page, old nets marked so nothing new touches them, an open pin's label kept free, walls round the area), the new parts' places (`PlaceNewParts`: a new anchor's block at the free place of a 4-step raster nearest to the blocks it shares nets with; a small part at its home by A8's `SmallPlacer`; a part with no group in the bottom row) and the changed nets drawn again (`DrawStepPage`: lanes, labelled form, a label that outgrew its room moved out along the lane past it, the router, a joined piece's label that does not fit tried at the piece's next pin that can carry it (B895), W6, then a lone label that still does not fit drawn again by the wiring search, `MakeRoomForLabels`, M8b2-T8b's rule 5b, then a label boxed in by its part's other pins given room by that side's lone labels drawn again at once, `RedrawPartSides`, M8b2-T8c's rule 5c, then a lane's or routed piece's label teed off its own wire, `TeeOffWires`, M8b2-T8f's rule 5e). Code in `TidyStepLive.cpp`, `TidyStepPower.cpp`, `TidyStepCanvas.cpp`, `TidyStepPlace.cpp`, `TidyStepNets.cpp`, `TidyStepRoom.cpp`, `TidyStepSpots.cpp` (rule 5b's places and the quick look at one on the router's grid), `TidyStepSide.cpp` (M8b2-T8c's rule 5c: a part's side's lone labels drawn again by the at-once rule, `RedrawPartSides`), `TidyStepRemade.cpp` and `TidyStepPowerRoom.cpp` (M8b2-T8d's rule 5d: an old pin's items made again, placed again when they do not fit), `TidyStepRetext.cpp` (M8b2-T8e: a renamed power net's longer Value, `CheckRetexted`), `TidyStepSearch.cpp` (the search rules 5b and 5d share, `SearchPlaces`, `MeetsAWall`), `TidyStepOut.cpp` (rule 5's move out along the lane), `TidyStepTee.cpp` (M8b2-T8f's rule 5e: a lane's label teed off its lane, `TeeOffWires`); `TidyStepRoom.hpp` shares those, the lone label (`FindLoneLabel`) and the rule that keeps a moved label (`IsBetter`) between the files and their tests. |
| `DrawnGeometry.hpp` | M8b2-T6b: what the readable drawing's own geometry says of its items, for KiCad's half: `LocalLabelNetNames` (the proof's name rule), `TextRunsAlongX` (a field's or title's text in its box), `PowerSymbolOfField` (a power symbol's own Value field item), `LayoutPinEnds` and `LayoutBoxOf` (the layout's pin math and boxes, set beside KiCad's in `kicad_sch/DrawingCompare.hpp`). |
| `TidyLayout.hpp` | M8b2-T6a-1: the readable drawing's placement, `LayoutSheets(layoutBefore, design, symbolTexts, sheets, options)` (the tidy layout; since M8b2-T6a-2 wired, `TidyWiring.hpp`), `CheckLayoutPage` (one page's findings with the nets each names), `CheckLayout` (its checks, `CheckWiring` among them) and `DiffLayouts` (edits as a pure function of two layouts). Code in `TidyLayout.cpp`, `TidyChecks.cpp`, `TidyPage.cpp` (A10 to A12: blocks placed on the page), `TidyBlockOrder.cpp` (A10, A11 points 1 and 2: the blocks' order and the connectors' columns), `TidyBlocks.cpp` (A8, A14, A16: one block), `TidySmallParts.cpp` (A8: one small part's place; M8b2-T6a-1b D2: which side a lying part's one row of fields takes; D5: a `k_RailOther` part beside its block's rail rows, and a part with no place in its block sent to the loose row), `TidyRailRows.cpp` (A9), `TidyParts.cpp`, `TidyUnit.cpp`, `TidyPower.cpp` (one part alone: A2 to A7, A13; D2's one row of fields), `TidyItems.cpp` (A15, the labelled form: every net's pieces, `PiecesOfPage`, and a label on each, wires in KiCad's form), `TidyCanvas.cpp` (what is free) and `TidyShapes.cpp` (symbol and text boxes); their shared parts in `TidyShapes.hpp`, `TidyCanvas.hpp`, `TidyParts.hpp`, `TidyUnit.hpp`, `TidyBlocks.hpp`, `TidySmallParts.hpp`, `TidyBlockOrder.hpp`, `TidyPage.hpp` (not API). |
| `SchematicRelayout.hpp` | M8b2-T8, the re-layout op's pure half (T2.11 T8): `RelayoutSheets(layoutBefore, design, symbolTexts, sheets)` names the pages (`/` the root page; none: every page; a name twice counts once), refuses a name the design does not have (`UNKNOWN_SHEET`, the sheets in the hint), lays the pages out again by `LayoutSheets`, and gives the op's one note and a sentence for each page that grew or shrank; `RelayoutNote`, the sentence a step-by-step `SHEET_FULL`'s hint ends with (the op, and that it rarely makes room for the change). |
| `SymbolShapes.hpp` | M8b2-T6a-1: a symbol's drawn shapes read into boxes (`ReadShapeBoxes`, for A3's body box), each grown by half its stroke; an arc by its whole circle. |
| `LayoutRules.hpp` | M8b2-T5: the readable drawing's numbers, each a named constant with its unit and the rule it serves (T2.5 rule 8): the router's prices and limits (set by M8b2-T6a-2's tuning step, W8); M8b2-T6a-1: the placement's (stubs, rooms, gaps, R4's range) and the boxes T3 measured in KiCad (fields, labels, pin marks). Each page's area (H2: A3's 311 x 191 grid points, A2, A1) is `SchematicPage.hpp`'s since B868. |
| `WireTree.hpp` | M8b2-T5: a net's wires in the form KiCad's clean-up leaves alone. `CountExits` (KiCad's count of exits at a point, K4: one per wire end by its way, two for a wire passing a point something breaks, one per symbol with a pin there; collinear wires merged first), `CanonicalWires` (the longest straight runs, cut and given a junction exactly where 3 or more exits meet), `PruneWires` (no wire end that joins nothing). |
| `TidyWiring.hpp` | M8b2-T6a-2: the readable drawing's wires (T2.9b W1 to W7): on each page's labelled form the router joins each net's pieces, one label a piece stays, and a net a check faults goes back to its labelled form (W6). Code in `TidyWiring.cpp` (a page), `TidyWiringNets.cpp` (the nets, their pieces and terminals, the router's grid of the page, B577's count) and `TidyWiringLabels.cpp` (W5, W7: one routed net drawn). Not API. |
| `RoutingGrid.hpp` | M8b2-T5: what closes each point of the page's grid to the router (the sheet's own page since M8b2-T6a-2, B868): walls, each net's connection points, wires (with their axis), rooms' lane points and label boxes. Order-free: what it holds does not depend on the order things went in. |
| `WireRouter.hpp` | M8b2-T5: the wire router. `WireRouter::RouteNet` joins a net's pieces one join at a time by A* on the grid (4 ways, whole-number prices, ties by a fixed key, a visit limit by count) and says for each join whether it was drawn or which limit stopped it; `OrderPieces` and `RouteSheet` put pieces and nets in W3's order. The search is in `WireRouterSearch.cpp`; the shared working parts in `WireRouterState.hpp` (not API). |
| `WiringChecks.hpp` | M8b2-T5: the checks `CheckLayout` gains (T2.8): `CheckWiring` on a plain form of a drawn page (`SheetWiring`): H2's grid and area, H3's joints with other nets (points, wires along each other, rooms, label boxes), each net's own form (and no tee in its own room) (overlaps, unmerged wires, crossings, pin ends, free wire ends, labels), junctions exactly at 3 or more exits, H1's boxes. Code in `WiringChecks.cpp`, `WiringChecksNet.cpp` and `WiringChecksRooms.cpp` (rooms, label boxes, tees, H1's boxes; split by meaning in M8b2-T6b, B881 item 6; shared: `WiringChecksDetail.hpp`, not API). |
| `TransactionReport.hpp` | What happened to one transaction (M8b-T6): each op's result, accepted or refused and why (the planner's, the drawing's, `DRAWING_WOULD_JOIN` (M8b2-T6b: KiCad lists a needed junction after the readable drawing's push), or `PROOF_FAILED` with the proof's findings), the PWR_FLAGs it added, the page sentences, and with the worker's `run --check-overlaps` H1's pairs by KiCad's boxes (`overlapPairs`, M8b2-T6b). |
| `TransactionJson.hpp` | Transactions as JSON lines in (`ReadTransactionJson`: a small, plain form of `SchematicTransaction.hpp`'s types, every unknown key refused) and reports as one JSON line out (`ToJsonLine`), for the worker's `run` command (M8b-T6; M8b-T7 adds the `undo_to` request, `ReadRequestJson`, and the undo's answer line; M8b2-T8 the `layout` request, `LayoutRequest`); M8b-T8 maps the proto instead. Code in `TransactionJson.cpp` (reading) and `TransactionReportJson.cpp` (the reports' lines; split by meaning, B899). |
| `SchematicJournal.hpp` | The journal (M8b-T7): `SchematicJournal` (header, `apply` and `undo_to` entries, each with the facts after it), its JSON lines (`ToJournalText`, `ReadJournalText`: strict, byte for byte), the replay plan (`MakeReplayPlan`) and the step check (`CheckReplayStep`: `REPLAY_DIFFERS`). M8b2-T7: form version 2 and the header's `drawing_method` 2; a journal of version 1 (part 1's) or of another drawing method is `OLD_DRAWING_METHOD`, found from `format` and `version` before any other key. M8b2-T8: a `layout` entry of its own for a re-layout (its sheets as the request named them, each once), a step of the replay plan like an apply. Code in `SchematicJournal.cpp`, `SchematicJournalWrite.cpp` (the writer), `SchematicJournalRead.cpp` (the reader of the header, the entries and the lines; split by meaning, B864) and `SchematicJournalReadValues.cpp` (the reader's plain JSON value readers, `JournalReadDetail.hpp`; B899), their shared words in `JournalJsonDetail.hpp` (not API). |
| `SchematicPlanner.hpp` | `PlanSchematicTransaction(transaction, design, headRevision, symbolSource)`: each op accepted or refused with a stable code and a hint, what each gave (a new part's reference, notes), the changes for the drawing, the design after, its power nets. `NextReference`: the reference numbering. The rules are in `SchematicPlanState.hpp`, `SchematicPartRules.cpp` and `SchematicNetRules.cpp`. |
| `ErcReport.hpp` | KiCad's ERC findings as plain data (M8b-T4): `ErcFinding` (KiCad's type key, severity, text, sheet, marker place in nm, items, exclusion), `ErcItem` (a pin by reference and number, a symbol, a field, a label's text, a sheet pin, a sheet, or only a place), `ErcReport` (findings, the project's exclusions apart, counts per type with errors and warnings apart, the checks the project switches off, `engineSkippedRules`). `MakeErcReport` splits, counts and sorts: one fixed order. `kicad_sch::RunErc` fills it; M8b-T8 maps it to the proto's `CheckReport`. |
| `ErcJson.hpp` | `ToErcJson`: an `ErcReport` as the worker's JSON (`perfboard-schematic erc`; the form below). Uses KiCad's bundled nlohmann/json, PRIVATE. M8b-T8: `ToErcJsonLine`, the same form on one line, for the worker's pipe. |
| `SheetView.hpp` | M8b-T8 (B52): one sheet in short form for the `sheet` query: its parts, the nets their pins are on (pins on this sheet, how many elsewhere), its labels and power symbols, its no-connect pins, every sheet's path (`MakeSheetView`, from a design read from KiCad's netlist); `ToSheetJson` (lists capped, `more_<key>`), `SheetSummary`, `ToSheetResultJson` (the worker's answer). |
| `PipeProtocol.hpp` | M8b-T8: the lines of the worker's `serve-pipe` (`kicad_sch/README.md`, "The pipe protocol"): `ReadPipeRequest` (strict: an unknown key, method or type is refused with a code; M8b2-T8's `layout` reads its params as the run file's layout request), the answer lines (`ToPipeResult`, `ToPipeError`) and the results' forms (open, render with the picture as Base64, the saved copy's files as Base64, the journal). M8b3-T6: save_copy's `SaveCopyParams` (a KiCad release and the accepted loss) and the copy for that release in its result (`SchDowngrade`). |

## The planner (M8b-T5)
The rules are the lead's, written before the code: "M8b-T5: the op rules" in
`docs/plan/milestones/M8b-schematic-engine.md`. It works like the board's planner (`kernel/TransactionPlanner.hpp`):
a pure function, each op sees the valid ops before it, all or nothing unless `allow_partial`, every problem reported
at once. Ops name a part by its reference or by `@<op_id>` for a part an earlier op of the same transaction added. A
library name is looked up through a `SymbolSource` the caller passes (a `std::function`), so the planner reads no file.
`Disconnect` takes a no-connect mark off, and a pin it names twice is handled once. After a plan,
`Validate(plan.designAfter)` reports no problem (the tests check it for every accepted case).

**Nets with no name (M8b2-T4, Q99; the lead's rules: T2.7b in `docs/plan/milestones/M8b2-readable-drawing.md`).**
A `Connect` with an empty name makes a net with no name, or adds pins to the one net with no name some of them are
on already. The design keeps it under an engine name, `N$` and one more than the highest `N$` number the design has
now (`IsEngineNetName`, `Design.hpp`: the one test for "this net has no name"); the op's note gives the name and the
pins, and the change keeps the empty name, so the journal's entry is the transaction as given. Callers can't use an
`N$` name (`RESERVED_NET_NAME`); `NameNet` from the engine name gives the net a name, and a net can't be un-named.
`Disconnect` and `RemoveSymbol` drop a net with no name left with fewer than 2 pins (its last pin is then on no net),
and say so. A number can come back after its net is gone; the design is the same on a replay, so the number is too.
The proof is handed the intended netlist with every engine name made empty (`MakeIntendedNetlist`, `Netlist.hpp`):
any drawn name passes for such a net, and its pins are still proved one by one.

**References:** the prefix and one more than the highest number that prefix has in the design now (`R1`, `R2`, ...).
A reference counts when it is the prefix and digits only (`R07` is 7; `RV1` is not an `R`). Repeatable: the same
transaction on the same design gives the same references and the same digest.

**The codes** (stable strings, part of the API: never change one, only add):

| Code | When |
|---|---|
| `UNKNOWN_BRANCH`, `STALE_REVISION`, `NO_OPS`, `TOO_MANY_OPS` | the transaction (the board planner's codes and limits: 10,000 ops) |
| `TEXT_TOO_LONG` | branch over 256 bytes, intent or rationale over 4,000, op_id over 128, over 32 sources, a source field over 2,000 |
| `EMPTY_OP_ID`, `DUPLICATE_OP_ID` | the op's id |
| `UNSUPPORTED_OP` | `AddBlock` (B502), `AddSchTestPoint` (B506) |
| `UNKNOWN_REF` | no part by that reference; an `@<op_id>` that names no part an earlier `AddSymbol` op added, or one whose part was removed (even if a later part got the same reference) |
| `BAD_NAME` | a sheet name (1 to 256 bytes, no `/`, no control character) or a net name (1 to 256 bytes, no control character, no `${`: KiCad would read it as a text variable; no `/` anywhere: KiCad writes it as `{slash}` in its netlist, so the proof would see another name, B532) |
| `NAME_TAKEN` | a sheet name used already; `NameNet` to a name another net has (renaming never joins two nets; to the net's own name: accepted, nothing changed) |
| `UNKNOWN_SHEET`, `SHEET_TOO_DEEP` | a sheet that does not exist; a sheet under a sheet (one level in M8b-1, B503) |
| `BAD_REFDES_PREFIX` | not 1 to 8 capital letters |
| `BAD_SYMBOL` | a symbol in the library `power` (the engine's own, for power symbols); not exactly one of text and library name; a text over 1 MB (refused before it is read); a text that is not one `(symbol ...)`; a symbol not named `lib:name` (each part 1 to 256 bytes, no control character; names taken as written, `{slash}` not undone); no pin, over 2,000 pins, two pins of one number (B521); a library name not `lib:name` |
| `POWER_SYMBOL_NOT_A_PART` | a symbol with `(power)`: power comes from net names |
| `UNKNOWN_SYMBOL` | the project's library has no such symbol |
| `TOO_MANY_PARTS` | the design has 5,000 parts |
| `REFERENCE_IS_ENGINES` | a `Reference` field, in any case (`reference`) |
| `BAD_FIELD` | a field name empty, over 256 bytes, with a control character, or KiCad's own (`ki_*`, `Sheetname`, `Sheetfile`); one of KiCad's own field names spelled in another case (`value`, `FOOTPRINT`; the hint gives the spelling); a value over 4,000 bytes |
| `BAD_FOOTPRINT_ID` | a `Footprint` that is not empty and not `lib:name` |
| `BUS_NOT_SUPPORTED` | a net name with `[`, `]`, `{` or `}` (B503) |
| `RESERVED_NET_NAME` | a net name starting `Net-(`, `unconnected-(` or `/` (KiCad's own), or `N$` (the drawing's own names for unnamed nets) |
| `NO_PINS` | a `Connect` with no pin (added by the code: it would make a net with no pin) |
| `NAME_NEEDED` | M8b2-T4 (Q99): a `Connect` with an empty name that needs a name: the net would hold fewer than 2 pins; a pin is on a named net (connect with that name); a pin of the net is `power_in` or `power_out` (a rail shows its name on its power symbols); the pins are on 2 or more sheets (a net that crosses sheets shows a label, with a name, on each) |
| `UNKNOWN_PIN` | a pin its part does not have |
| `PIN_ON_OTHER_NET` | `Connect` of a pin on another net: disconnect it first; a `Connect` with an empty name of pins on two different nets with no name |
| `PIN_IS_NO_CONNECT` | `Connect` of a pin marked no-connect: `Disconnect` it first, which removes the mark (the lead, 2026-11-19) |
| `UNKNOWN_NET` | `NameNet` of a net that does not exist |
| `PIN_ON_NET` | `MarkNoConnect` of a pin on a net |
| `NO_CONNECT_ON_POWER_PIN` | `MarkNoConnect` of a `power_in` pin |
| `HIDDEN_POWER_PIN` | `AddSymbol` of a symbol with a hidden `power_in` pin (KiCad joins it to a net of its name, out of sight); added by M8b-T6's review |
| `REFERENCE_ALWAYS_SHOWN` | M8b2-T6a-1b D3: a `shown` mark `"Reference": false` (a part is always drawn with its reference) |
| `UNKNOWN_FIELD` | M8b2-T6a-1b D3: a `shown` mark on a user field the part does not have once the op's `fields` are in (a field set to an empty value is gone) |

**Shown fields (M8b2-T6a-1b D3):** `AddSymbol` and `SetFields` take `shown`, a map of field name to true or false
(JSON `"shown": {"Value": false, "Val": true}`; the proto's `map<string, bool> shown`), applied after `fields`. It
names `Reference` (true only), `Value` or a user field the part has; `Footprint`, `Datasheet` and `Description` are
never drawn (`BAD_FIELD`). A field it leaves out keeps its mark (a new value too); a user field removed loses it.
With no mark at all a part is as before D3: the layout draws Reference and Value, KiCad keeps the symbol's
own flags, user fields are hidden. The design keeps the marks (`Part::isValueShown`, `Field::isShown`, and
`Part::hasShownMarks` once one is given); the digest takes them only for a marked part, and the
journal writes `"shown"` only when the op has one, so an old journal reads and writes the same bytes (its format
version stays 1; an older engine refuses a journal with a mark by its unknown key). The layout draws the shown
fields (`ShownFieldsOf`, A6); KiCad's half sets each field's visible flag from them for a marked part (and
places auto-placed fields again only when the set of visible fields changes) and reads them back
(`kicad_sch` `ReadDesign`; KiCad's netlist has no visible flag, so `ReadKicadNetlist` gives the default marks).

**Power nets:** a net is one when a pin on it is `power_in` or `power_out`, or its name is on the fixed list (`GND`,
`VCC`, `+3V3`, ...). A `PWR_FLAG` goes on a power net with no `power_out` pin only when a connector (`J`, `P`) or a
battery (`BT`) is on it; otherwise none, so ERC still catches a rail nothing feeds.

Rules:
- **Nets are matched by their pins, never by their names.** KiCad names a net with no label itself (`Net-(R1-Pad1)`,
  `unconnected-(R1-Pad2)`), so an intended net with no name matches any drawn name; a named one drawn under another
  name is a finding of its own (`k_NetNameDiffers`).
- **Names that are there are compared exactly, prefixes and all.** KiCad names a net made by a global label or a
  power symbol by the name alone, and a net made by a local label `/NAME` on the root sheet and `/sheet/NAME` on a
  sheet. Since M8b2-T7 every transaction is drawn by the readable drawing: a power net with power symbols, any other
  named net with one label on each piece, a global label when its pins are on 2 or more sheets and a local label
  when they are on one (`FactsOfDesign`, `LabelItem`). So the proof is given, for each named net drawn with local
  labels, the one name KiCad gives it (`LocalLabelNetNames`; M8b2-T6b, Q97 a): that exact name passes for that net
  and for no other. Part 1's plain drawing (M8b-T6, gone since M8b2-T7) drew every named net with a global label or
  a power symbol, so it needed no such name. The compare never strips a prefix.
- **A pin on two nets joins them.** In a drawing that is a short, so `MakeNetlist` makes them one net and the compare
  reports it.
- **No stacked pins in M8b-1** (several pins of one part with one number): the op planner refuses such a symbol
  (`BAD_SYMBOL`) and `Validate` reports it (`duplicate_pin_number`). `ReadKicadNetlist` still reads KiCad's files
  that have them (its header says how).
- **A pin meant to be alone is a net of its own.** So a pin wrongly joined to `GND` is a short, the same as two named
  nets joined.
- **Deterministic:** every result is sorted (findings by kind, then first pin; problems by code, then text); no
  `unordered_*` order reaches a result. The same design gives the same digest in every process.
- **Zone B** (not a hot path): the functions allocate freely. A bad netlist text throws `core::EngineException`
  (`k_InvalidArgument`) naming the line and what was expected: reading a file is setup, like loading a board, and the
  message is what a person needs (a `Result` would carry only the code).

## The plain drawing (M8b-T6; replaced by M8b2-T7)
*Since M8b2-T7 no transaction is drawn this way: `DrawTransaction` draws step by step by the readable drawing
(`TidyStep.hpp`, the section on it below), and the plain method's code is gone. This section stays for the
history of part 1's journals, which are refused by their version.*
The rules are the lead's, written before the code: "M8b-T6: the drawing rules of part 1" in
`docs/plan/milestones/M8b-schematic-engine.md`. Correct, stable and plain, not beautiful (that is M8b-2).
`DrawTransaction` is a pure function of (layout before, plan, symbol texts): the same transactions give the same
layout text and edits, byte for byte. It never runs KiCad: it gives `kicad_sch` a list of edits (remove, set a
label's text, add) to put into one `SCH_COMMIT` push.

**The page:** KiCad's A3 (420 x 297 mm). Cells of 12.7 mm (10 grid steps), 31 across and 19 down from
(12.7, 12.7) mm, so up to x 406.4 and y 254.0 mm: KiCad's 10 mm frame stays clear, and so do the bottom 43 mm for
the title block. Positions are nm on the page, y down.

**How each rule is done:**
1. **Grid.** Pin ends are read from the symbol's text exactly (`ParseMmAsNm`: no float). A pin end off the 1.27 mm
   grid from the symbol's origin refuses the transaction (`PIN_OFF_GRID`), since its stub could not end on the grid.
   Lengths may be off grid (they only widen the box, which is rounded out to the grid).
2. **Cells.** A part's box holds both ends of every pin (the `at` point and `at` plus `length`), rounded out to the
   grid, plus 10.16 mm on every side; a symbol of several units has one box a unit, side by side, left to right by
   unit number. The run is that size in whole cells. It takes the first free run in reading order (top row first,
   then the left column). Placements of parts that stay are kept as they are; a removed part frees its cells.
   New parts and sheets are placed in op order, then any the changes do not name, by name.
3. **Stubs and labels.** A pin on a net gets a 2.54 mm wire out of its end, away from the pin's body, and on the
   wire's end a power symbol (a power net, by `FindPowerNets`) or a global label. Both point their body the same
   way as the wire. A net with no name has its engine name in the design (Q99, M8b2-T4) and is drawn with it.
   (Part 1's own `N$` names, `DrawnNetNames` and the layout's `next_net`, went with layout text version 2.)
4. **No-connect** flags on the pin's end, no stub. A pin on no net and with no mark stays open.
5. **`PWR_FLAG`** on the stub end of the first feed pin (`PowerNet::feedPins`, sorted), at the same point as that
   pin's power symbol, turned a quarter turn from the stub so its body does not lie on the power symbol's.
6. **Sheets:** a sheet symbol of 3 x 2 cells on the root page (its box 5.08 mm in from the run on every side,
   27.94 x 15.24 mm). Its parts are on its own page.
7. **Removing** a part removes exactly its own items; nothing moves. Every item is worked out again from the design
   after and compared with the layout before by its key (page, owner, kind, pin, unit): only what differs becomes
   an edit. A label whose net was renamed becomes a "set text" edit; a power symbol of a renamed net is removed
   and added again with the new name and its old reference. A wire's net is only the layout's own note.
8. **One push:** the edits come all at once, removes first, then text changes, then adds.
9. **The checks** (`CheckPlainLayout`) run on every drawing before it is given out: runs of cells inside the page and
   apart; every item and pin inside its owner's cells; every point on the grid; wires straight; no wire end on a
   pin other than its own; no label, power symbol or flag on a wire of another net, and no no-connect flag on a
   wire. A finding refuses the transaction (`DRAWING_OVERLAP`): a symbol whose pins meet each other's stubs.

**Units of a symbol:** one symbol item a unit that has pins. A pin all units share (unit 0) is wired on every unit
(KiCad shows it on each); its `PWR_FLAG`, if any, goes on the first unit only. Pin items carry their unit.
Every placed symbol is unturned and unmirrored (KiCad's identity transform).

**A reference given again:** when one transaction removes a part and adds one that gets the same reference, the
new part is drawn fresh: the old part's items are all removed and its cells freed; nothing carries over.

**Engine references:** `#PWR01`, `#PWR02`, ... and `#FLG01`, ... in the layout's order. The layout keeps the next
number of each, which only grows: an item that stays keeps its reference, and a removed one is never given again.

**One library name, one text:** a part whose symbol text differs from another part's under the same `lib:name`
is refused (`SYMBOL_TEXT_DIFFERS`): KiCad keeps one symbol per name in a schematic.

**Engine symbols:** `MakePowerSymbolText(net)` gives `(symbol PowerSymbolLibId(net) (power) ...)` with one hidden
`power_in` pin at its origin, its Value the net's name, in one of three shapes (M8b2-T6a-1, B526, `PowerShapeOf`):
ground (KiCad's demo `GND`, a line and a bar, pointing down), a negative rail (a line and a triangle, down) and a
positive rail (KiCad's `+3V3`, a line and an arrow head, up). `PowerSymbolLibId` writes every
character KiCad's `LIB_ID` refuses (`< > " \ :`, tab, LF, CR), other control bytes and `_` itself as `_xHH`, so
`VDD:IO` is `power:VDD_x3AIO`; the Value keeps the net's name exactly (KiCad names the net from it).
`MakePwrFlagSymbolText()` gives KiCad's `power:PWR_FLAG` as its demo has it.

**The layout's text form** (for the journal, M8b-T7): `ToLayoutText` and `ReadLayoutText`, one record a line, in
the layout's canonical order; its grammar is in `SchematicLayout.hpp`. Write, read, equal; write again, the same
bytes. Since version 2 (M8b2-T6a-1) a part's place is its origin and turn: the plain method works its run of cells
out again from the origin and the symbol (`PlainRunOf`).

**The codes** (stable strings, part of the API; M8b-T8 maps them):

| Code | When |
|---|---|
| `PIN_OFF_GRID` | a part's pin end is off the 1.27 mm grid from its symbol's origin |
| `SHEET_FULL` | a page has no free run of cells big enough for a part or a sheet symbol; the hint says to add a sheet (the tidy layout: full on A1 too, the hint is the cure of the case found there, B873 item 1) |
| `NO_SYMBOL_TEXT` | a part's symbol text is neither in the transaction nor among the texts passed (a caller's bug) |
| `SYMBOL_TEXT_DIFFERS` | a part's symbol text differs from another part's under the same library name |
| `BAD_SYMBOL` | a part's symbol text does not read, or lacks a pin the part has |
| `DRAWING_OVERLAP` | the checks of rule 9 found an overlap (the message names up to five findings), or two pins of a part end at one point (stacked pins, with their own hint) |

**The text form** (version 3 when a sheet is on a page bigger than A3, with `page` records; version 2 otherwise,
read with every page on A3; the word reading in `LayoutTextWords.cpp`) also refuses what a canonical layout
cannot hold: another version, a page record in version 2 or naming A3, a version 3 text with none, counters missing or out of
their place, records out of order or repeated, a turn outside 0 to 3, a `#PWRnn` or `#FLGnn` at or above its
counter.

**Not done in part 1:** labels' text length is not measured (a long net name may reach past its part's cells: the
checks look at the label's point only); the sheet symbol's file name is `kicad_sch`'s choice.

## The ERC JSON form (M8b-T4)
`perfboard-schematic erc <root.kicad_sch>` prints `ToErcJson`'s text: one object, keys in this order, indented by 2.
A key is never renamed or dropped, only added; `format` changes only if a key changes meaning.

| Key | What |
|---|---|
| `format` | `"perfboard-erc/1"` |
| `errors`, `warnings` | how many in `findings` (excluded findings count in neither) |
| `counts`, `excluded_counts` | one `{type, errors, warnings}` per type, sorted by type (the proto's `FindingCount`): one type can hold both, as KiCad's `pin_to_pin` has a warning code and an error code |
| `disabled_rules` | the checks the project switches off (`ignore`), KiCad's keys, sorted (kicad-cli's `ignored_checks`) |
| `engine_skipped_rules` | `{type, reason, reason_key}` (M8b-T8 added `reason_key`: `needs_footprints`), sorted: checks the project has on that the worker can't run as `kicad-cli` does (`footprint_link_issues`, `pin_map_bad_pad`, `pin_map_unmapped_pin`: they need the footprint libraries, B513); their findings may be missing |
| `findings` | sorted by sheet, type, place, items, message: `{type, severity, message, sheet, sheet_uuid_path, x_nm, y_nm, items}`; `type` is kicad-cli's key, `severity` `error` or `warning`, `sheet` KiCad's sheet path by names (`/`, `/power/`), `x_nm`/`y_nm` the marker's place on that sheet |
| `excluded_findings` | the project's exclusions, the same way, each also with `exclusion_comment` |

Each item: `{kind, ref, pin, text, sheet_name, x_nm, y_nm, description, uuid}`. `kind` is `pin` (`ref`, `pin`),
`symbol` (`ref`), `field` (`ref` of its symbol, `text` the field's name), `label` (`text`), `sheet_pin` (`text`,
`sheet_name`), `sheet` (`sheet_name`) or `other` (only its place: a wire, a junction, ...); the other keys are `""`.
`description` is KiCad's own text for the item, as kicad-cli's report gives it.

## The journal (M8b-T7)
The rules are the lead's, written before the code: "M8b-T7: the journal and undo rules" in
`docs/plan/milestones/M8b-schematic-engine.md`. The board's journal (`kernel/Journal.hpp`) is the model. Here are
the journal's types, its JSON lines and the replay's checks, all KiCad-free; the session that replays (a live
`SCHEMATIC`) is `kicad_sch`'s `SchematicSession` and runs in the worker (`perfboard-schematic run` and `replay`).
Its refusals: `READ_ONLY_PROJECT` (an opened project takes no transaction and no undo), `UNKNOWN_REVISION`,
`NOTHING_TO_UNDO` and `REPLAY_DIFFERS` (`sch_error_code` in `SchematicJournal.hpp`; the last three are the board's
strings).

**What it holds.** Revision 0 is the start. The header: the format version, the engine's commit, KiCad's pin, the
start (`empty`, or `opened` with the path and each file's sha256) and the seed. One entry per accepted transaction
(`apply`: the transaction as given, each op's result, the `PWR_FLAG`s added with why) and one per undo
(`undo_to N`, N below its own revision). Every entry keeps the facts after it (`JournalFacts`): the layout text
(whole), the design's digest, each saved sheet's sha256 by file name, and the push count (the engine's ID seed is
1000 plus it: B530). An `undo_to N` entry's facts are revision N's. No clock time anywhere.

**The lines.** One JSON line for the header, one per entry, each ending with a newline. The keys come in a fixed
order (the header's comment shows it), so the same journal gives the same bytes. The transaction inside an `apply`
entry is `TransactionJson.hpp`'s form, with every key written: one form of a transaction, not two. The reader is
strict, and each refusal names its line: an unknown or missing key, a wrong type, a revision that is not one more
than the line before, an `undo_to` at or above its own revision, an `undo_to` whose facts are not its target's, a
layout text that does not read, a missing last newline, a blank line, and a line not in the writer's own form
(keys in another order, other spacing). So read then write gives the same bytes.

**The replay plan.** `MakeReplayPlan(journal, N)`: the `apply` entries to replay from the start, in order, to reach
revision N. It walks back from N: an `apply` entry stands on the revision before it, an `undo_to M` entry on M.
With applies 1 to 4, 5 `undo_to 3`, applies 6 and 7, and 8 `undo_to 5`: the plan for 8 is 1, 2, 3; for 7 it is 1,
2, 3, 6, 7. An entry is replayed on the state before it, which is what the plan has reached.

**The step check.** After each replayed step, `CheckReplayStep` compares the session's facts with the journal's
and names the first difference, in this order: the design digest, the layout text (by line: "revision 7: the
layout differs at line 12: the journal has `...`, the replay `...`"), the push count, and, at the end only, the
saved sheets. The code is the board's `REPLAY_DIFFERS`.

## The readability score (M8b2-T3)
The score of a drawn sheet, by the lead's rules (T2.2 and T2.6 of `docs/plan/milestones/M8b2-readable-drawing.md`):
`Readability.hpp` holds the plain form of a sheet (`ScoredSheet`: part boxes, pins with nets, wires, junctions,
labels, power symbols), its whole-number counts (`CountReadability`), the five numbers R1 to R5 and the judge
(`JudgeBar`: the bar, or no worse than the engineer's own sheet). One code counts both fills: our layout
(`ScoredSheetFromLayout.hpp`, no KiCad) and a sheet KiCad loaded (`kicad_sch/SheetReadability.hpp`). The wire
geometry (crossings, wired pieces) is `ReadabilityWires.hpp`; H1's overlap test on boxes is `BoxOverlaps.hpp`;
the files the worker's `readability` command reads and the JSON it writes are `ReadabilityReport.hpp`.
- **The reference is the spike's script** (`docs/research/schematic-readability-spike/readability.py`): every
  count follows its `measure`, and `scripts/sch-readability.sh reference` checks the C++ against its numbers on
  the 19 reference pages (the spike's twentieth sheet, `level_shifter_x8`, is no page of its project).
- **Whole numbers only.** R3's lengths are kept in KiCad's unit (100 nm); a verdict cross-multiplies counts
  (`k_readabilityBar` is in ten-thousandths). A crossing's point is found exactly, in 128 bits.
- **R4's groups are T4's** (`FindSheetRoles`, `PartRoles.hpp`, as `ToScoredGroups`): on both fills, so the worker
  needs no groups file; its report prints them (`"roles"`), and `scripts/sch-readability.sh reference` sets them
  beside the Python third form's, part for part (B560).
- **The KiCad-free runner** is `tests/unit/schematic/DesignScoreTest.cpp` (a long test): it plans and draws each
  reference design's transactions, scores the layout with Q98's list from the design's `nets.tsv`, and judges
  against T2.2's tables.

## The wire router (M8b2-T5)
The rules are the lead's, T2.8 of `docs/plan/milestones/M8b2-readable-drawing.md`, on the KiCad facts K1 to K7 of its
T2.4. The caller (T6a-2) puts the page into a `RoutingGrid` and gives each net as pieces (pins joined by wires
alone) with their terminals; the router joins them one at a time and draws into the grid as it goes, so each net
sees the nets before it.
- **A wire never joins another net by accident** (H3): it never touches another net's connection point (an open
  pin is another net to every net), never runs along another net's wire, crosses one only straight through at an
  inner point of both, and never enters another net's room or label box.
- **A later piece's lanes stay free** (the lead's decision of 2026-11-22): while a piece searches, the lane
  points of the rooms of every piece after it are closed to it, so no join can block a later pin's way out.
- **Bad input throws, in Release too:** a wire that is not along x or y on the grid with a length
  (`RequireGridWire`), and two nets of one name in `RouteSheet`, throw `core::EngineException` (`k_Internal`: such
  input comes from our own layout), before the grid is touched.
- **On its own net every point is a goal or closed:** an unused terminal (not from behind), a tee on a wire that is
  not a stub and not in a room, or a bend or free end with fewer than 3 exits. So a join adds one wire end at a
  terminal or one tee with its junction, and `CheckWiring` holds exactly that.
- **The same wires everywhere:** whole-number prices, ties by (price plus estimate, estimate, state number), a
  limit of states taken off the queue (never a clock), no unordered container. `WireRouterPropertyTest` pins the
  digest of 1,000 seeded pages' answers.
- **A failed join draws nothing** and says why (`k_NoPath`, `k_VisitLimit`, `k_TooLong`, `k_TooManyCrossings`), so
  the caller keeps its label (T2.8 rule 16). No wire is ever taken out again (no rip-up, B551).
- **What it gives is KiCad's own form:** `CanonicalWires` over every wire of the net, with a junction exactly where
  KiCad counts 3 or more exits (`CountExits`, one exit per symbol: a power symbol's and a `PWR_FLAG`'s pin count).

## The readable drawing's placement (M8b2-T6a-1)
The rules are the lead's, T2.9 of `docs/plan/milestones/M8b2-readable-drawing.md` (A1 to A19). `LayoutSheets` lays
out the named sheets anew from the design, as if all their parts came at once (the tidy op of M8b2-T8 calls it; T7
draws step by step with the same parts). Its placement draws no searched wire: only rule-made ones, lane
wires and rail rows, with a label on every piece (the labelled form); T6a-2 then wires it (below). `kicad_sch`
draws every item of it since M8b2-T6b.
- **Every part is put only where its whole footprint is free** (`TidyCanvas`): its body box, its fields, each pin's
  room (its lane points and its label's box, measured by T3), its stubs, power symbols, flags. A small part is put
  at the free place nearest to where its role wants it (`PlaceNear`). A pin that a rule-made wire joins (a tap's
  signal pin, a series part's pin facing its attach pin) has its stub and no room (B571).
- **The lead's stagger:** a label whose box would overlap another of its part's label boxes starts past it.
- **The helper's readings** (in the plan's "M8b2-T6a-1 notes", for the lead): power symbols and PWR_FLAGs on a
  stub that grows until they are free, their Value fields placed by the layout (along the body, or across it), and
  the ways across a stub tried last; rail rows' symbols pointing left; a field moved out step by step when its
  place is taken.
- **`CheckLayout`** puts each page into `CheckWiring`'s form (`SheetWiring`) from the layout and the design; a
  finding on a drawing the layout made is our own bug (`INTERNAL`). The rooms it checks are worked out again from
  the drawing: a pin that can carry a label has one, except a pin joined by a rule-made wire to another pin's
  lane. It also checks that every pin on a net meets an item of its net at its end (`pin_not_reached`).
- **The page grows by itself** (M8b2-T6a-1b's last step, the user's Q103 a; T2.9 A1 and A17): each sheet is laid
  out on A3 first, and only when that is refused `SHEET_FULL`, on A2, then on A1; the first page that holds it is
  taken. Each sheet chooses its own page. Any other refusal is given as A3 gave it; a sheet full on A1 is still
  `SHEET_FULL`, its message saying that A1 is the biggest page tried and its hint the cure of the case found
  there (add a sheet; use fewer sheets under the root; move a block's parts). The pages
  and their drawing areas are one table, `SchematicPage.hpp` (A3 311 x 191 grid points, A2 441 x 281, A1 641 x
  421, all by part 1's rule for A3: whole 12.7 mm cells from (12.7, 12.7) mm, KiCad's 10 mm frame and the 43 mm
  title block kept free). The layout keeps a page record for each sheet on a page bigger than A3
  (`SchematicLayout::pages`), its text is version 3 only then (version 2, as before, when every page is A3),
  each sheet's note says its page, and `SheetPageNotes` gives the plain sentence ("sheet power is drawn on A2: it
  did not fit A3"). `CheckLayout` judges H2 on the sheet's own page (`SheetWiring::page`). `kicad_sch` writes the
  page as KiCad's paper (`SetSheetPages`) and the worker's report carries the sentences (`page_notes`). The wire
  router's grid is the sheet's own page too (`RoutingGrid(PageSize)`, M8b2-T6a-2, B868).
- **`DiffLayouts`** is a pure function of two layouts (T7's undo needs it): items by their key. Pages are not
  items: `kicad_sch` sets a changed page from the two layouts' page records.

## The readable drawing's wires (M8b2-T6a-2)
The rules are the lead's, T2.9b of `docs/plan/milestones/M8b2-readable-drawing.md` (W1 to W8). `LayoutSheets` lays
each page out (T6a-1) into its **labelled form** (a label on every piece of a net: a lane wire's piece or a lone
pin), then wires it (`TidyWiring.hpp`). Nothing is placed or moved; a join that fails keeps its labels, so the
wiring never refuses a design.
- **What goes to the router** (W1, W2): every net that is not a power net with 2 or more pieces on the page. A
  lone pin of an anchor leaves from the end of its room (its lane wire through the room is drawn by rule, so its
  label can lie on it); a lone pin of a small part from its stub's end; a lane's piece from the free end of its
  lane and from any point of the lane past the room (a tee). A staggered pin (A5) keeps its labelled form.
- **The order** (W3): the nets in one block first, block by block in A11's order, then the nets between blocks;
  inside each, the router's own order. The grid is the sheet's own page (B868), its text walls rounded out to the
  grid (T2.8 rule 2).
- **One label a piece** (W5): on the lane at the net's label pin, else at the piece's first anchor pin, else at
  its first pin by PinRef; a pin carries it only when its wire runs straight through its whole room. A piece with
  no such pin loses its last join. A piece still alone keeps its labelled form's label. A net with no name in one
  piece has none.
- **The last pass** (W7): wire ends that join nothing go (`PruneWires`), the rest in KiCad's form
  (`CanonicalWires`). **W6:** a finding of the page's checks (`CheckLayoutPage`, with the nets each names) that
  names a wired net puts that net back to its labelled form; the sheet's note names it (exit check 2 wants none).
- **The note** (`SheetWiringNote` in each `SheetLayoutNote`): nets routed, wired, kept as labels, put back; joins
  and failed joins by reason; joins taken back; labels before and after; B577's shared room points (0: no two
  rooms the router is given share a point); nets with no name in 2 or more pieces.
- **The router's constants** (`LayoutRules.hpp`) were set by T6a-2's one tuning step (W8, three rounds, the plan's
  notes): a crossing 8 (was 16), 160,000 visits (was 40,000), 200 steps at most (was 120), 5 crossings a join at
  most (was 3). The router's own tests keep the start values (`k_startLimits`).
- `LayoutOptions::isWired` false gives the labelled form alone (tests and comparisons).


## The step-by-step drawing (M8b2-T7)
The rules are the lead's, T2.11 T7 of `docs/plan/milestones/M8b2-readable-drawing.md`; how each is built, with
the helper's readings, is in that plan's "M8b2-T7 notes". In short: `DrawTransaction` keeps every item drawn
before (rule 1: no part, field, room or power symbol moves), lays out the transaction's new parts in the free
space of their page as it is (rule 2: free of every footprint, room, wire, label, title and sheet symbol; rules 3
and 4: a new chip with its new parts as a block near the blocks it shares nets with, a new small part at its
home), and draws again, whole, only the nets whose name or pins changed (rule 5). A page grows (A3, A2, A1) only
when its new parts do not fit it; it never shrinks during step-by-step edits (B873 item 2). The only refusals a
valid change meets are `SHEET_FULL`: a part that finds no place on A1, or a label (or a power symbol made again)
that outgrew its room with no other place for it. Every result is checked by `CheckLayout` before it is given
out; a finding there is our own bug (`INTERNAL`).

**The step makes room for a label itself (M8b2-T8b, T2.11 rule 5b, the lead's rule of 2026-11-28).** When a
changed net's label still does not fit after the wiring (a net made to cross sheets needs a taller global label
beside an old neighbour's local one; an open pin joined to a net, B896), and the label is a lone pin's (at the end
of its stub), `MakeRoomForLabels` (`TidyStepRoom.cpp`) draws it again: first further out along the pin's lane or
up to `k_labelStaggerRows` rows aside (step 2), then at any free place within `k_labelFreePlaceSteps` of the pin
(step 3), joined to the pin's stub by a wire of its own net that the wire router finds with its own prices and
limits (no second router). Only that label and its stub change; nothing of another net and no part moves. The
new drawing is kept only when the checks no longer name the label, find fewer things and find nothing new. A label placed this
way is an old item for later steps. When no place is found, the refusal's message says why (`not moved: ...`).
What it cures, and what it can't (a pin boxed in by its neighbours' rooms with the page's edge or another part
ahead), is in the plan's "M8b2-T8b notes".

**A part's side drawn again (M8b2-T8c, T2.11 rule 5c, the lead's rule of 2026-11-28).** When rule 5b finds no
place for a changed net's lone label and the checks name it together with a label or room of another pin of the
same part (the pin is boxed in by its neighbours' rooms), `RedrawPartSides` (`TidyStepSide.cpp`) draws the lone
labels at that part's pins on that side (one unit, the pins that point the same way) again by the at-once rule:
each at its pin's A5 place (`PinPlace::labelSteps`, the stagger `DrawPartAlone` works out for the design after,
global labels first) on a straight stub. Only lone labels and their stubs change; a lane's label, a routed piece,
a power symbol and a wire that goes on to another pin stay, and no part, nothing at another part and no routed
wire moves. A label already at its A5 place keeps its bytes. The drawing is kept only when it is better
(`IsBetter`). The answer says so in one sentence (`LabelsRedrawnNote`: which part, which side, which labels
moved), a page note of its own kind (`labels_redrawn`; the API's INFO finding of that type). A refusal says why
the side was not drawn again (`its part's side not drawn again: ...`). Rule 5b's step 3 now tries its places
whose text runs outward first and never a place whose label box covers the pin's own stub or pin end (B913).
Since M8b2-T8d (B918) only a neighbour pin counts: a pin of the same unit on the same side; the caller's sentence
says the labels were drawn again "the way a fresh layout would draw them", and lists only the moved labels of
other nets (the changed net's own label is drawn again anyway).

**Power symbols and fields placed again (M8b2-T8d, T2.11 rule 5d, the lead's rule of 2026-11-28).** When an old
pin's power symbol, made again by A13 for its changed net, does not fit the room the old one had
(`CheckRemade`, `TidyStepRemade.cpp`), `PlacePowerAgain` (`TidyStepPowerRoom.cpp`) places it again like a label of
rule 5b: first further out along the pin's lane on a longer straight stub, then some rows aside or at a free place
near the pin, reached by a wire the wiring search finds (`SearchPlaces`, rule 5b's own search, `TidyStepSearch.cpp`;
here its wire may also bend at the end of the pin's stub). At each place A13's ways and Value forms are tried in
A13's order; a place is kept only when the symbol, its Value text and every point of its wire clash with nothing
on the live page (`CanvasOf`). A kept power net's longer Value text is handled the same way when its symbol is a
pin's own on a lone stub (`CheckRetexted`). A part's shown fields that fit neither where they stand nor at A6's
places take the first free place of A6's list for each field (`PlaceFieldsAgain`: its A6 place, then step by step
out the way `FieldAway` gives). Nothing of another net and no part moves; no note is added (the items are the
changed net's or part's own). A refusal now says which of the pin's items meets what, and why rule 5d found no
place (`not placed elsewhere: ...`). `TidyStepChanges.cpp` holds what `DrawTransaction` works out before any page
is laid out (the parts added and gone, the renames, the pages touched, the items taken away), moved out of
`SchematicDrawing.cpp`.

**Where the search starts, and what rule 5d keeps in view (M8b2-T8e; B919, B922, B923).** The router's grid
rounds a text box out to the grid (T2.8 rule 2), and a part's body box holds its pins with a margin (A3). So the
end of a pin's stub, where the search of rules 5b and 5d starts, could be closed on the grid while the page as it
is leaves it free (IO's C2.1 under R2's Value text; multichannel_mixer's C4.2, whose stub ends inside its own
part's body box). `SearchPlaces` now opens, on its own copy of the grid, the points of the pin's own lane from its
end out to the stub's end and on while its own unit's body box holds them, and the first point of each way the
search may leave there, each only where no other wall as it is (`StartWallsOf`, `ExactWallOf` in
`TidyWiringNets.cpp`) holds it (`RoutingGrid::OpenWall`). Every place reached is judged as before, by the boxes
as they are. Rule 5d also keeps in view what of a pin checked after it can never move (`FixedPartOf`,
`TidyStepRemade.cpp`: a later power pin's stub; every item of a pin it does not move, such as one with a
PWR_FLAG), takes exactly one power symbol with its one Value (`IsOnePowerSymbol`), never keeps a place whose
Value text lies on its own wire (`IsValueOnOwnWires`), and places a unit's third field and each after it one row
under where the one before landed, as A6 does. A kept power net's longer Value (`CheckRetexted`, now in
`TidyStepRetext.cpp`) says which reason holds when its symbol is not placed again: not a pin's own on a lone
stub, a PWR_FLAG on the stub, no place reached, or every place's wire meets another item.

**A lane's label teed off its lane (M8b2-T8f, T2.11 rule 5e, the lead's rule of 2026-11-28; B911).** After rules
5b and 5c, a changed net's label that stands at its pin's end on its own lane or wire (a lane's attach pin, A14,
or W5's carrier of a routed piece; rule 5b leaves such a label as "not lone") and still does not fit is carried by
a short new stub of its own net that tees off that wire (`TeeOffWires`, `TidyStepTee.cpp`). The tee stands at the
nearest inner point of the wire out along the pin's lane, from the first point past its own part's body to
`k_labelFreePlaceSteps` from the pin; the stub goes 1 to `k_labelStaggerRows` rows aside; the label's text runs
away from its part where that is free. A place is tried only when the stub and the label stand free on the exact
canvas (on a net of their own: only the wire teed off may lie under the label's box) and the stub meets no wall
as it is; it is kept only when it adds no finding (`IsBetter`). Nothing of another net, no part and no other wire
moves: the wire teed off is only cut at the tee, with a junction. The pin's room then holds no label, and the
page's check allows exactly that one tee in it (`CheckRoomTees`, `WiringChecksRooms.cpp`: the room's only tee, 3
exits and a junction, its wire aside going to the room's own pin's label on a lone stub). The answer says so
(`LabelTeed`, `LabelTeedNote`), as a page note of kind `labels_redrawn`. A refusal says why rule 5e left the
label (`not teed off its wire: ...`).

**The review's items on M8b2-T8e (M8b2-T8f, B929).** A tee in a room is the "name too long for its room" case only
when that pin's room grew with the change over a tee that stood there before (`OutgrownLabel`, `GrownRooms`,
`RoomsOf` in `TidyChecks.cpp`); a tee in a room that kept its size, or one the step drew, stays our own fault
(`INTERNAL`). Rule 5d no longer keeps a
later part's fields as "can never move" (`FixedPartOf`). No new wire of rules 5b, 5d or 5e may meet a wall of the
page as it is anywhere along it, not only at grid points (`MeetsAWall`, `TidyStepSearch.cpp`: a box narrower
than a grid step, or a body box between grid points that the grid does not see), and the search opens no start
point whose step meets one. Split for length: the search (`TidyStepSearch.cpp`) out of `TidyStepRoom.cpp`, rule
5's first move out along the lane (`MoveLabelsOut`, `TidyStepOut.cpp`) out of `TidyStepNets.cpp`.

## The re-layout op (M8b2-T8)
The rules are the lead's, T2.11 T8 of `docs/plan/milestones/M8b2-readable-drawing.md` (the user's Q92 a); how
each is built, and what one tidy cures, is in that plan's "M8b2-T8 notes". In short: the caller names sheets (a
sheet by its name, the root page by `/`; none: every page; a name twice counts once). Each named page forgets
every part's place and every drawn item and is laid out again at once by the tidy rules (`LayoutSheets`); every
other page stays byte for byte, and the design does not change. It is the one place a page shrinks (B873 item
2): the answer says each page that grew or shrank. In the worker (`kicad_sch`'s `SchematicSession::Layout`) it is
one push with both guards and the proof, and one journal entry of its own (`layout`), even when nothing moved;
an undo across it takes the drawing from the journal (nothing laid out or routed again), and a replay lays it out
again and must get the same text. The engine never calls it by itself: a step-by-step `SHEET_FULL`'s hint names it
last, after the cures that work, and says it rarely makes room for the change (`RelayoutNote`; the lead's words
of 2026-11-28); the caller decides, since it moves every part of the sheets it is given. What it cures is
measured, not promised: a tidy makes room for the names a sheet has now, so a change that needs a
longer label (most of the step's refusals, B894) is mostly refused again.
