# How KiCad Works, and How Well It Fits perfboard

*Plain-English guide, based on reading KiCad's real source code (`master` @ `6a26ce9d`, Oct 10 2026).*
*Files mentioned are relative to `third_party/kicad/` (the review used master `6a26ce9d`; the submodule is pinned to a slightly newer commit).*

**Contents**
1. [The fit check: can KiCad carry perfboard?](#part-1--the-fit-check)
2. [KiCad in one picture](#part-2--kicad-in-one-picture)
3. [The building: apps, switchboard and project](#part-3--the-building-apps-switchboard-and-project)
4. [The schematic world](#part-4--the-schematic-world)
5. [The board world](#part-5--the-board-world)
6. [How an edit happens](#part-6--how-an-edit-happens)
7. [From schematic to board](#part-7--from-schematic-to-board)
8. [The specialists: connectivity, DRC, zones, router](#part-8--the-specialists)
9. [Drawing, files, jobs and the API](#part-9--drawing-files-jobs-and-the-api)
10. [Worked example: the soil sensor's journey](#part-10--worked-example-the-soil-sensors-journey)
11. [Where perfboard plugs in](#part-11--where-perfboard-plugs-in)

---

## Part 1: The fit check

**Question:** for each of the 31 design tasks (from `pcb-design-subtasks.md`), does KiCad already do it?

**Key:** ✅ KiCad has it · 🟨 KiCad has part of it (we wrap or extend) · ❌ not in KiCad (we build it, or it lives in the harness by design)

| # | Task | KiCad today | Where in the code | What perfboard adds |
|---|---|---|---|---|
| 1 | Requirements | ❌ Not KiCad's job | — | Harness: `Requirements` tool |
| 2 | Block diagram | 🟨 Hierarchical sheets can hold one block each | `eeschema/sch_sheet.h` | Harness plans blocks; engine makes one sheet per block |
| 3 | Power budget | ❌ | — | Harness: `PowerBudget` |
| 4 | Component choice | 🟨 Library tables, part fields, **database libraries** | `common/database/`, `include/lib_table_base.h` | Harness: live stock and price database |
| 5 | Datasheet reading | ❌ | — | Harness: `Datasheets` extraction |
| 6 | Footprints | 🟨 Footprint editor, library tables, Python footprint wizards, **library-parity DRC** | `pcbnew/footprint_library_adapter.h`, `pcbnew/python/wizards`, `drc_test_provider_library_parity.cpp` | Footprint-vs-drawing **verifier** |
| 7 | Circuit blocks | 🟨 **Design blocks** (reusable circuit snippets) | `common/design_block_io.h` | Harness: *verified* block library; engine inserts it |
| 8 | Calculations and simulation | ✅ **ngspice simulator built in** (with IBIS models). 🟨 Calculators exist but are tied to GUI panels | `eeschema/sim/ngspice.h`, `pcb_calculator/transline/` | Headless `Simulate` and `Calculate` calls |
| 9 | Draw schematic | 🟨 Full data model, commits, annotation, field auto-placement. **No automatic tidy layout** | `eeschema/sch_commit.h`, `eeschema/annotate.cpp` | Schematic auto-layout |
| 10 | Schematic review (ERC) | ✅ Electrical rules check, also from the command line | `eeschema/erc/erc.h`, `kicad/cli/command_sch_erc.cpp` | AI review on top, using datasheets |
| 11 | Test planning | ❌ Test-point footprints exist, but there's no planner | — | Test-point planner |
| 12 | Mechanical fit | 🟨 Imports DXF/SVG outlines; exports STEP. **No STEP import for outline** | `pcbnew/import_gfx/` | Enclosure → outline, holes, height zones |
| 13 | Layers and factory | ✅ Stackup manager. 🟨 Impedance maths (calculator) | `pcbnew/board_stackup_manager/`, `pcb_calculator/transline/` | Factory presets; impedance calculation without the GUI |
| 14 | Design rules | ✅ Net classes, **custom rules language**, component classes | `include/netclass.h`, `pcbnew/drc/drc_rule_parser.h`, `pcbnew/component_classes/` | Constraints stored as data, generated from requirements |
| 15 | Floorplan | 🟨 Rule areas, groups, **multichannel tool** (copy one channel's layout to the others) | `pcbnew/tools/multichannel_tool.h` | Region API + AI zoning |
| 16 | **Placement** | 🟨→❌ Manual helpers only (align, array, position-relative, spread). Old weak autoplacer | `pcbnew/tools/align_distribute_tool.h`, `pcbnew/autorouter/ar_autoplacer.h` | **Placement optimizer (our own)** |
| 17 | Fan-out | ❌ | — | Fan-out generator |
| 18 | Critical routing | 🟨 Excellent **interactive** router: differential pairs, length tuning (meanders) | `pcbnew/router/pns_diff_pair_placer.h`, `pcbnew/generators/pcb_tuning_pattern.h` | A facade so code (not a mouse) can drive it |
| 19 | Power delivery | 🟨 Zones and filling, thermal reliefs, **via-stitching generator**. No voltage-drop check | `pcbnew/zone_filler.h`, `pcbnew/generators/pcb_via_stitch.h` | Voltage-drop and current-density analysis |
| 20 | General routing | ❌ No built-in autorouter (exports to the external Freerouting tool) | `pcbnew/specctra_import_export/` | **Global router (our own)** |
| 21 | Ground and return paths | ❌ | — | Return-path and loop-area analysis |
| 22 | Heat | ❌ | — | Heat estimator |
| 23 | Labels and finishing | 🟨 Teardrops ✅, silkscreen-overlap DRC ✅. No auto label placement | `pcbnew/teardrop/`, `drc_test_provider_silk_clearance.cpp` | Auto silkscreen, fiducials |
| 24 | Rule check and parity | ✅ DRC engine (~35 checks) + **schematic-parity check** | `pcbnew/drc/`, `drc_test_provider_schematic_parity.cpp` | Scoped (region-only) DRC, "no disabled rules" guarantee |
| 25 | Signal, power and noise checks | 🟨 Very little: creepage engine, IBIS simulation | `pcbnew/drc/drc_creepage_engine.h` | Fast crosstalk, impedance and EMC estimates |
| 26 | Manufacturability | 🟨 Many DRC checks (annular ring, holes, slivers, solder mask, courtyards) | `pcbnew/drc/drc_test_provider_*` | Real factory profiles, assembly checks |
| 27 | Design review | 🟨 Renders PNG, SVG and ray-traced 3D; reports | `kicad/cli/command_pcb_render.cpp`, `3d-viewer/` | One-call review bundle |
| 28 | Fab files | ✅ Gerber, drill, BOM, position, IPC-2581, ODB++, STEP | `api/proto/board/board_jobs.proto`, `common/jobs/` | Factory presets, one call |
| 29 | Sourcing and ordering | ❌ | — | Harness: `Sourcing` |
| 30 | Bring-up | ❌ | — | Harness: `BringUp` |
| 31 | Revisions | ✅ **Board diff and merge**, git integration, forward and back annotation | `pcbnew/diff_merge/pcb_differ.h`, `pcbnew/git/` | Decision journal and "why it changed" |

### Score
- **✅ Has it: 8 tasks:** simulation, ERC, stackup, rules, DRC and parity, exports, revisions, and teardrops (inside 23).
- **🟨 Partly: 15 tasks.** The core machinery is there; it needs a headless, code-driven wrapper.
- **❌ Missing: 10 tasks.** **6 of them belong in the harness by design** (requirements, power budget, datasheets, sourcing, bring-up and test planning). The other 4 are **placement, fan-out, global routing and physics analysis**, which are exactly the parts perfboard planned to build anyway.

### Verdict: ✅ It fits.
KiCad covers almost all the "boring but essential" engineering: data model, rules, checks, files, simulation and interactive routing. What's missing is the hard, valuable part where AI needs tools: placement, autorouting and physics checks. That's the best possible situation. **We get maybe 2 million lines of solid groundwork, and we build only the part that makes perfboard special.**

---

## Part 2: KiCad in one picture

**Analogy:** think of KiCad as a **workshop building**.
- It has **rooms** (apps): a drawing room for the circuit (schematic editor), a construction room for the board (PCB editor), plus a few small rooms (calculator, Gerber viewer, footprint chooser).
- The rooms talk through an **intercom** (KIWAY).
- Each job lives in a **project folder** on the bench (PROJECT).
- Inside the construction room are **specialists**: an electrician who traces connections (connectivity), an inspector with a checklist (DRC), a copper pourer (zone filler) and an expert wire-layer (the router).

```mermaid
flowchart TB
    subgraph APP["KiCad application (PGM_BASE = building manager)"]
        KM["Project manager<br/>(kicad)"]
        KW{{"KIWAY<br/>intercom between rooms"}}
        SCH["Schematic editor<br/>eeschema (.kiface)"]
        PCB["PCB editor<br/>pcbnew (.kiface)"]
        CALC["Calculator<br/>pcb_calculator"]
        KM --- KW
        KW --- SCH
        KW --- PCB
        KW --- CALC
    end
    PRJ[("PROJECT<br/>.kicad_pro + settings")]
    SCHF[(".kicad_sch files")]
    PCBF[(".kicad_pcb file")]
    LIBS[("Libraries<br/>symbols · footprints · 3D · design blocks")]
    SCH --> SCHF
    PCB --> PCBF
    SCH --> LIBS
    PCB --> LIBS
    APP --> PRJ
    CLI["kicad-cli<br/>(same rooms, no windows)"] --> SCH
    CLI --> PCB
    API["IPC API server<br/>(protobuf over nng)"] --> PCB
    API --> SCH
```

**One sentence per piece:**
- **Schematic** = the *recipe*: which parts, and who is connected to whom.
- **Board** = the *city plan*: where every part physically sits, and the copper roads between them.
- **Libraries** = the *catalogue*: what each part looks like as a symbol and as copper pads.
- **kicad-cli** = the same rooms run **without windows**, for automation. This is our entry point.

---

## Part 3: The building: apps, switchboard and project

```mermaid
classDiagram
    class PGM_BASE {
        global settings
        paths, languages
        SETTINGS_MANAGER
    }
    class KIWAY {
        Player(frameType)
        ExpressMail(dest, MAIL_T, payload)
        KiFACE(faceId)
    }
    class KIFACE {
        <<loadable module>>
        CreateKiWindow()
        OnKifaceStart()
    }
    class KIWAY_PLAYER {
        <<a window>>
        KiwayMailIn(event)
    }
    class PROJECT {
        GetProjectPath()
        project settings
        library tables
    }
    class SCH_EDIT_FRAME
    class PCB_EDIT_FRAME
    PGM_BASE "1" --> "1" KIWAY
    KIWAY "1" --> "*" KIFACE : loads
    KIFACE ..> KIWAY_PLAYER : creates
    KIWAY_PLAYER <|-- SCH_EDIT_FRAME
    KIWAY_PLAYER <|-- PCB_EDIT_FRAME
    KIWAY --> PROJECT
```

- **`PGM_BASE`** (`include/pgm_base.h`): the **building manager**. One per program. It holds global settings, paths and the settings manager.
- **`KIWAY`** (`include/kiway.h`): the **intercom**. Each app is a separate loadable module (a `KIFACE`). KIWAY loads them and passes **"express mail"** between them (`include/mail_type.h`). Example: when you click "Update PCB from schematic", the schematic room mails the netlist to the board room with `MAIL_PCB_UPDATE`.
- **`KIWAY_PLAYER`** (`include/kiway_player.h`): a **window**, such as the schematic editor frame (`SCH_EDIT_FRAME`) or the board editor frame (`PCB_EDIT_FRAME`).
- **`PROJECT`** (`include/project.h`): the **job folder**: the `.kicad_pro` file, project settings, and which libraries the project uses.

**Why it matters for perfboard:** the windows are optional. `kicad-cli` and the headless API server load the same modules *without* creating windows. That's how our engine will run.

---

## Part 4: The schematic world

**Analogy: a cookbook.**
- A **library symbol** (`LIB_SYMBOL`) is a **cookie cutter**: "this is what an ESP32-C3 looks like, with these 33 pins."
- A **placed symbol** (`SCH_SYMBOL`) is **one cookie** stamped from it, with its own name (`U1`) and values.
- **Wires and labels** are strings tying pins together.
- **Sheets** are **pages/chapters** (one per block: power, radio, sensor).

```mermaid
classDiagram
    class SCHEMATIC {
        root sheet
        CONNECTION_GRAPH
        project link
    }
    class SCH_SHEET {
        <<a page/chapter>>
        name, file
        child sheets
    }
    class SCH_SCREEN {
        <<the items on one page>>
        items (spatial index)
    }
    class SCH_ITEM {
        <<base of everything drawn>>
    }
    class SCH_SYMBOL {
        refdes "U1"
        fields: Value, Footprint, MPN
        unit
    }
    class LIB_SYMBOL {
        <<cookie cutter in library>>
        pins, graphics
    }
    class SCH_PIN {
        number
        name
        electrical type
    }
    class SCH_LINE {
        <<wire>>
    }
    class SCH_LABEL_BASE {
        <<net name tag>>
    }
    class SCH_JUNCTION
    class SCH_NO_CONNECT
    class CONNECTION_GRAPH {
        <<works out the nets>>
        Recalculate()
    }
    class ERC_TESTER {
        <<schematic inspector>>
    }

    SCHEMATIC "1" --> "1" SCH_SHEET : root
    SCH_SHEET "1" --> "1" SCH_SCREEN
    SCH_SHEET "1" --> "*" SCH_SHEET : sub-sheets
    SCH_SCREEN "1" --> "*" SCH_ITEM
    SCH_ITEM <|-- SCH_SYMBOL
    SCH_ITEM <|-- SCH_LINE
    SCH_ITEM <|-- SCH_LABEL_BASE
    SCH_ITEM <|-- SCH_JUNCTION
    SCH_ITEM <|-- SCH_NO_CONNECT
    SCH_ITEM <|-- SCH_SHEET
    SCH_SYMBOL --> LIB_SYMBOL : stamped from
    SCH_SYMBOL "1" --> "*" SCH_PIN
    SCHEMATIC --> CONNECTION_GRAPH
    ERC_TESTER ..> SCHEMATIC : checks
```

**How nets are found:**
- **`CONNECTION_GRAPH`** (`eeschema/connection_graph.h`) is the **phone-line tracer**. It walks every wire, label, junction and pin, and works out which pins are on the same net ("all these pins are `3V3`").
- Labels with the same name connect even if they're far apart, like two phones on the same extension number.

**Inspector:** **`ERC_TESTER`** (`eeschema/erc/erc.h`) checks the schematic: unconnected pins, two outputs fighting each other, power pins with no power, and so on.

**Simulator:** **`NGSPICE`** (`eeschema/sim/ngspice.h`) runs a real circuit simulation of the schematic, a test kitchen that tries the recipe before you cook it.

**Edits** go through **`SCH_COMMIT`** (`eeschema/sch_commit.h`), the same shopping-cart idea as on the board (Part 6).

---

## Part 5: The board world

**Analogy: a city plan.**
- **`BOARD`** is the **city**.
- **`FOOTPRINT`** is a **building** (one per part), and its **`PAD`s** are its **doors**.
- **`PCB_TRACK`** pieces are **roads**, and **`PCB_VIA`** is a **bridge or tunnel** between layers (floors).
- **`ZONE`** is a **paved plaza**, a big area of copper, usually ground.
- **`NETINFO_ITEM`** is a **phone network**: everything on the `GND` net must be connected.
- **`NETCLASS`** is a **road category** ("power roads must be at least 0.5 mm wide").
- **`BOARD_DESIGN_SETTINGS`** is the **city building code**.

```mermaid
classDiagram
    class EDA_ITEM {
        <<base of everything>>
        KIID uuid
        flags
        drawable on screen via VIEW_ITEM
    }
    class BOARD_ITEM {
        layer
        position, move, rotate, flip
    }
    class BOARD_CONNECTED_ITEM {
        net
        netclass
    }
    class BOARD {
        footprints
        tracks
        zones
        drawings
        groups, generators, markers
        NETINFO_LIST nets
        BOARD_DESIGN_SETTINGS
        CONNECTIVITY_DATA
    }
    class FOOTPRINT {
        refdes "U1", value
        position, rotation, side
        pads, fields, graphics, 3D models
    }
    class PAD {
        number "7"
        shape
        size
        drill
        padstack
    }
    class PCB_TRACK {
        start
        end
        width
    }
    class PCB_ARC
    class PCB_VIA {
        drill
        layer pair
    }
    class ZONE {
        outline
        fill polygons
        priority
    }
    class PCB_SHAPE {
        <<lines, outline, graphics>>
    }
    class PCB_TEXT
    class PCB_GROUP
    class PCB_GENERATOR {
        <<smart objects: tuning meanders, via stitching>>
    }
    class NETINFO_ITEM {
        net code
        name
    }
    class NETCLASS {
        widths
        clearances
    }
    class BOARD_DESIGN_SETTINGS {
        <<building code>>
        rules
        stackup
        defaults
    }

    EDA_ITEM <|-- BOARD_ITEM
    BOARD_ITEM <|-- BOARD_CONNECTED_ITEM
    BOARD_ITEM <|-- FOOTPRINT
    BOARD_ITEM <|-- PCB_SHAPE
    BOARD_ITEM <|-- PCB_TEXT
    BOARD_ITEM <|-- PCB_GROUP
    BOARD_ITEM <|-- PCB_GENERATOR
    BOARD_CONNECTED_ITEM <|-- PAD
    BOARD_CONNECTED_ITEM <|-- PCB_TRACK
    BOARD_CONNECTED_ITEM <|-- ZONE
    PCB_TRACK <|-- PCB_ARC
    PCB_TRACK <|-- PCB_VIA
    BOARD "1" --> "*" FOOTPRINT
    BOARD "1" --> "*" PCB_TRACK
    BOARD "1" --> "*" ZONE
    BOARD "1" --> "*" NETINFO_ITEM
    BOARD --> BOARD_DESIGN_SETTINGS
    FOOTPRINT "1" --> "*" PAD
    BOARD_CONNECTED_ITEM --> NETINFO_ITEM : belongs to
    BOARD_DESIGN_SETTINGS --> NETCLASS
```

**Facts worth knowing:**
- **Units are whole nanometres** (`include/base_units.h:68`). 1 mm = 1,000,000. No rounding surprises: the same edit always gives exactly the same result.
- **Every item has a permanent ID** (`KIID`), like a passport number, so we can refer to "that capacitor" across edits.
- **Items are stored as lists of pointers** (`pcbnew/pcb_item_containers.h`), and the board keeps **caches** to answer questions fast (`board.h` ~line 1826). This is why copying a whole board is expensive, which matters for branching (Part 11).
- **Every item is also drawable** (`EDA_ITEM` inherits `KIGFX::VIEW_ITEM`, `include/eda_item.h:97`). The model and the screen are a little tangled, but harmless when no screen is attached.

---

## Part 6: How an edit happens

**Analogy: a shop with a receptionist and a shopping cart.**
1. You ask for something: "rotate this part". That's a **`TOOL_ACTION`**, a named command (`include/tool/tool_action.h`).
2. The **receptionist**, **`TOOL_MANAGER`** (`include/tool/tool_manager.h`), sends the request to the right **tool** (for example `EDIT_TOOL`, `ROUTER_TOOL`). Tools are little workers that can wait for your next click. They run as **coroutines** (`include/tool/coroutine.h`), meaning they can pause mid-task and resume.
3. The tool puts the changes into a **shopping cart**, a **`BOARD_COMMIT`** (`pcbnew/board_commit.h`). Before changing anything, it saves a copy of the old item so it can be undone.
4. **Checkout** is `Push()`. The changes are applied together, and then the follow-up work runs:
   - **connectivity** updates (which connections are now finished or unfinished)
   - **ratsnest** updates (the thin "rubber band" lines showing connections still to route)
   - affected **zones** are marked for refill
   - the **screen** is updated
   - an **undo receipt** is saved

```mermaid
sequenceDiagram
    actor User
    participant TM as TOOL_MANAGER (receptionist)
    participant Tool as EDIT_TOOL (worker)
    participant C as BOARD_COMMIT (shopping cart)
    participant B as BOARD (city)
    participant CN as CONNECTIVITY_DATA (electrician)
    participant V as VIEW (screen)
    participant U as Undo list (receipts)

    User->>TM: "Rotate U3" (TOOL_ACTION)
    TM->>Tool: dispatch event
    Tool->>C: Modify(U3) — saves a copy first
    Tool->>B: U3.Rotate(90°)
    Tool->>C: Push("Rotate")
    C->>CN: update items, RecalculateRatsnest()
    C->>C: propagateDamage() → which zones are stale
    C->>V: view->Update(U3)
    C->>U: store undo record
```

**Why this matters:** `BOARD_COMMIT` is the **only safe door** for changing the board, because it keeps connections, caches, zones and undo in step. Today it expects the receptionist and the screen to exist (`board_commit.h:49`, `board_commit.cpp:220`). **Our first patch is a headless commit with no receptionist and no screen.**

**Bonus:** commits support **checkpoints** (`include/commit.h:135`, `RevertToCheckpoint`), which is like saving your place in a game. We use this for quick "try it, measure it, undo it" branching.

---

## Part 7: From schematic to board

**Analogy: the architect hands the builder a list.** The schematic (architect) sends a **netlist**, a list of "these parts, connected like this", to the board (builder). The builder adds missing buildings, removes ones no longer needed, and connects doors to the right phone networks. The roads (tracks) still have to be built.

```mermaid
flowchart LR
    A["Schematic sheets<br/>(SCH_SYMBOLs, wires, labels)"] --> B["CONNECTION_GRAPH<br/>works out nets"]
    B --> C["Netlist<br/>parts + footprints + nets"]
    C -->|"KIWAY mail: MAIL_PCB_UPDATE<br/>(or API: ImportNetlist)"| D["BOARD_NETLIST_UPDATER"]
    D --> E["Board: add/remove/replace<br/>FOOTPRINTs, set pad nets"]
    E --> F["Ratsnest shows<br/>connections to route"]
    F --> G["Schematic-parity DRC<br/>checks they still match"]
```

- **`BOARD_NETLIST_UPDATER`** (`pcbnew/netlist_reader/board_netlist_updater.h`) does the "update PCB from schematic" work.
- **Back-annotation** goes the other way (`MAIL_SCH_UPDATE`). For example, if you swap pins on the board, the schematic gets updated.
- The **schematic-parity check** (`drc_test_provider_schematic_parity.cpp`) is the final "do they still match?" check.

---

## Part 8: The specialists

### 8.1 Connectivity: the electrician
**`CONNECTIVITY_DATA` + `CN_CONNECTIVITY_ALGO`** (`pcbnew/connectivity/`)
- Keeps track of **what copper touches what**, and therefore which connections are done and which are missing.
- It's **incremental**: after a change it only rechecks the affected items (`Add`, `Remove`, `Update`, `RecalculateRatsnest`).
- **Analogy:** an electrician who only re-tests the wires you just touched, not the whole house.
- **For perfboard:** a cheap answer to "how many unrouted connections now?" after every agent step.

### 8.2 DRC: the inspector with a team of specialists
**`DRC_ENGINE`** (`pcbnew/drc/drc_engine.h`)

```mermaid
flowchart TB
    R1["Board settings<br/>(net classes, widths)"] --> RE
    R2["Custom rules file<br/>(.kicad_dru language)"] --> RE
    RE["DRC_ENGINE<br/>loads rules"] --> P1["Clearance specialist"]
    RE --> P2["Track-width specialist"]
    RE --> P3["Hole / annular-ring specialist"]
    RE --> P4["Courtyard (part overlap) specialist"]
    RE --> P5["Silkscreen specialist"]
    RE --> P6["Schematic-parity specialist"]
    RE --> PN["... ~35 specialists"]
    P1 & P2 & P3 & P4 & P5 & P6 & PN --> OUT["Violations<br/>(markers + report)"]
    IDX[("DRC_RTREE<br/>spatial index")] -.->|fast neighbour lookup| P1
```

- Each check is a **specialist** (`DRC_TEST_PROVIDER`, e.g. `drc_test_provider_copper_clearance.cpp`).
- **`DRC_RTREE`** is a **map with a grid**. Instead of comparing every item with every other item, a specialist asks "who's near me?" and gets only the neighbours.
- Specialists run **in parallel** on a thread pool.
- **Limitation:** `RunTests()` always inspects the **whole city** (`drc_engine.h:201`). **We add "inspect only this street"** (scoped DRC).

### 8.3 Zone filler: pouring copper like water
**`ZONE_FILLER`** (`pcbnew/zone_filler.h`)
- **Analogy:** pour water into a tray with obstacles. It flows around every pad and track of other nets, keeping the right gap, and connects to same-net pads with small "thermal relief" spokes.
- It uses the geometry library (`SHAPE_POLY_SET`, `libs/kimath`) for polygon maths, and runs in parallel.
- **For perfboard:** ground and power pours (tasks 19 and 21). After each change we refill only the stale zones that `propagateDamage()` identifies.

### 8.4 The router (PNS, "push and shove"): the expert road builder
`pcbnew/router/`

```mermaid
classDiagram
    class ROUTER {
        StartRouting(point, item, layer)
        Move(point)
        FixRoute(point)
        state machine
    }
    class ROUTER_IFACE {
        <<adapter to the board>>
        SyncWorld()
        Commit()
    }
    class PNS_KICAD_IFACE_BASE {
        <<no screen needed>>
    }
    class NODE {
        <<a version of the copper world>>
        Branch() : NODE
        Commit(NODE)
        KillChildren()
    }
    class LINE_PLACER {
        <<draws a new track>>
    }
    class DIFF_PAIR_PLACER {
        <<two tracks together>>
    }
    class SHOVE {
        <<pushes other tracks aside>>
    }
    class WALKAROUND {
        <<goes around obstacles>>
    }
    class MEANDER_PLACER {
        <<wiggles to add length>>
    }
    ROUTER --> ROUTER_IFACE
    ROUTER_IFACE <|-- PNS_KICAD_IFACE_BASE
    ROUTER --> NODE : world
    ROUTER --> LINE_PLACER
    ROUTER --> DIFF_PAIR_PLACER
    ROUTER --> MEANDER_PLACER
    LINE_PLACER --> SHOVE
    LINE_PLACER --> WALKAROUND
```

- **Push and shove:** when you draw a track, the router **pushes existing tracks aside**, like walking down a crowded corridor and people politely stepping back. **Walkaround** goes around them instead.
- **`NODE::Branch()`** is like laying **tracing paper** over the plan (`router/pns_node.h:426`). You try a route on the tracing paper. If it's good you press it down (`Commit`); if not, you throw the paper away. Nothing in the original changes until you commit. **This is gold for AI: try many routes cheaply and keep the best.**
- **It follows a cursor:** it's driven by a sequence of points, `StartRouting → Move → Move → FixRoute` (`pns_router.h:194–198`), like a mouse dragging.
  - There's no "route U1 pin 7 to C3 pin 1" call, so **we build that facade**. Our **global router** chooses the corridor and layers, then feeds waypoints to PNS.
  - KiCad's own test tool already drives the router this way without a screen (`qa/tools/pns/pns_log_player.cpp`).

### 8.5 Other helpers worth knowing
- **Teardrops** (`pcbnew/teardrop/`): smooth "fillets" where a track meets a pad.
- **Generators** (`pcbnew/generators/`): **smart objects** that remember how they were made, such as length-tuning meanders and via stitching. If you change a parameter, they rebuild themselves.
- **Multichannel tool** (`pcbnew/tools/multichannel_tool.h`): lay out one channel, then **copy that layout** to identical channels (`RepeatLayout`). Great for boards with 8 identical sensor inputs.
- **Board diff and merge** (`pcbnew/diff_merge/`): "what changed between Rev A and Rev B".

---

## Part 9: Drawing, files, jobs and the API

### Drawing (GAL, VIEW, PAINTER): the camera and the painter
- **`VIEW`** (`include/view/view.h`) is the **camera**: what's visible, zoom, layers.
- **`PCB_PAINTER`** (`pcbnew/pcb_painter.h`) is the **painter** that knows how to draw each item type.
- **GAL** is the **canvas** (OpenGL or Cairo).
- **For perfboard:** we don't need the live screen. For images we use the **plotters and render jobs** (PNG, SVG, 3D ray-trace), which work without a window.

### Files: recipe books in brackets
KiCad files are plain text in a nested-bracket format (an "S-expression"), easy to read and to diff:
```
(footprint "Capacitor_SMD:C_0402_1005Metric" (layer "F.Cu")
  (at 41.2 18.0 90)
  (property "Reference" "C12")
  (pad "1" smd roundrect (at -0.48 0) (size 0.56 0.62) (net 3 "+3V3")) ...)
```
- **`PCB_IO_MGR`** (`pcbnew/pcb_io/pcb_io_mgr.h`) is a **plug board** for file formats. The KiCad format is one plug (`PCB_IO_KICAD_SEXPR`), and Altium, Eagle and others are importer plugs.
- **For perfboard:** native KiCad files out means the user owns their design forever.

### Jobs and CLI: the same work with no windows
- **`JOB`** objects (`common/jobs/job.h`) describe a task such as "export Gerbers with these options".
- **`kicad-cli`** runs jobs with no GUI: `pcb drc`, `sch erc`, `pcb render`, `pcb export gerbers`, and so on.

### IPC API: a phone line into KiCad
- A server speaks **protobuf over nng**, a fast local message socket (`common/api/api_server.cpp`, `api/proto/`).
- **`kicad-cli api-server`** runs it **headless** (`kicad/cli/command_api_server.cpp`).
- **Limits today:** it handles one request at a time on the main loop, it's designed for editor plugins (selection, visible layers), and it has no DRC run, routing, placement or branching. Our engine API (`perfboard_engine.proto`) fills those gaps.

### Threads
- One shared **thread pool** (`common/thread_pool.cpp`) speeds up DRC, zone filling and connectivity.
- Because it's shared across the whole program, we run **one board per worker process**.

---

## Part 10: Worked example: the soil sensor's journey

Here's how the soil-moisture sensor (ESP32-C3, LoRa, USB-C charging, LiPo) moves through KiCad today, step by step:

1. **Project created.** `PROJECT` makes `soil.kicad_pro`. `PGM_BASE` provides the global libraries.
2. **Schematic.** In `SCH_EDIT_FRAME`, a root `SCH_SHEET` gets 4 sub-sheets: *power*, *mcu*, *radio*, *sensor*. On *power*, the charger IC is placed as an `SCH_SYMBOL` stamped from its `LIB_SYMBOL` and named `U2`. Wires (`SCH_LINE`) and labels (`SCH_LABEL_BASE`, e.g. `VBAT`) connect the pins. Every change goes through an `SCH_COMMIT`.
3. **Nets worked out.** `CONNECTION_GRAPH` traces everything: `VBAT` joins U2 pin 5, the battery connector and the LDO input.
4. **Simulation (optional).** `NGSPICE` simulates the LDO's start-up to check the 3.3 V rail settles.
5. **ERC.** `ERC_TESTER` flags that the LoRa module's `BUSY` pin is unconnected, so it gets fixed.
6. **To the board.** "Update PCB" sends the netlist by `MAIL_PCB_UPDATE`. `BOARD_NETLIST_UPDATER` creates a `FOOTPRINT` for each part (U2 gets a QFN footprint with `PAD`s), and assigns each pad its `NETINFO_ITEM` (U2 pad 5 → `VBAT`). Ratsnest lines appear.
7. **Rules.** A `NETCLASS` "Power" is set to 0.4 mm tracks. A custom rule keeps 0.5 mm clearance around the antenna. The stackup is set to 2 layers.
8. **Placement (manual today).** A human drags parts. Each drag is a `BOARD_COMMIT` and connectivity updates incrementally. *This is where perfboard's optimizer takes over.*
9. **Routing (interactive today).** A human routes USB D+/D− with the **diff-pair placer**. Push-and-shove moves nearby tracks aside. *This is where perfboard's global router plus a PNS facade takes over.*
10. **Ground pour.** A bottom-layer `ZONE` on `GND` is filled by `ZONE_FILLER`, flowing around everything. Via stitching is added with the via-stitch generator.
11. **Finish.** Teardrops are added and labels placed. The silkscreen DRC check catches a label on a pad.
12. **Inspection.** `DRC_ENGINE` runs ~35 specialists, including schematic parity: 0 errors. *perfboard adds: no disabled rules allowed, plus return-path, loop-area and heat checks.*
13. **Outputs.** Jobs export Gerbers, drill files, BOM and the position file; `kicad-cli pcb render` makes images.
14. **Rev B later.** The board differ shows what changed between Rev A and Rev B.

---

## Part 11: Where perfboard plugs in

```mermaid
flowchart TB
    subgraph H["perfboard harness (private)"]
        LLM["AI planner"]
        T["Tools: requirements · parts · datasheets · blocks · sourcing · bring-up · evals"]
    end
    subgraph E["perfboard engine worker (GPL, 1 per board)"]
        API2["Engine API (perfboard_engine.proto)"]
        K["Agent kernel (new):<br/>sessions · journal · branches · semantic ops<br/>placement optimizer · global router · analysis · scoped DRC"]
        subgraph KC["KiCad core (reused)"]
            SCHM["Schematic model + ERC + ngspice"]
            BRD["BOARD + BOARD_COMMIT (headless patch)"]
            CN2["Connectivity"]
            DRC2["DRC_ENGINE"]
            PNS2["PNS router (NODE branches)"]
            ZF["Zone filler"]
            IO["Files + jobs/exports"]
        end
    end
    LLM <--> T
    LLM <-->|"batched calls"| API2
    API2 --> K
    K --> SCHM & BRD & CN2 & DRC2 & PNS2 & ZF & IO
```

**In one breath:** the AI (harness) talks to our engine API. The engine's new **agent kernel** handles sessions, branches and smart operations, and runs the **new solvers** (placement, global routing, physics checks). Under it sits **KiCad's proven machinery**: data model, commits, connectivity, DRC, router, zone filling and exports. We patch KiCad only a little (headless commit, scoped DRC) and try to get those patches accepted upstream.

### Mapping KiCad pieces to our needs
| perfboard need | KiCad piece we reuse | What we add |
|---|---|---|
| Safe, atomic edits | `BOARD_COMMIT`, `SCH_COMMIT` | Headless mode, semantic ops, journal with rationale |
| Quick try-and-undo | Commit checkpoints, `PNS::NODE::Branch` | Branch manager (3 tiers) |
| Unrouted count after each step | `CONNECTIVITY_DATA` (incremental) | Metrics service |
| Rule checking | `DRC_ENGINE` + providers | Scoped DRC, "no disabled rules" |
| Detailed routing | PNS router, diff pairs, meanders | Code-driven facade + global router |
| Copper pours | `ZONE_FILLER` | Refill only stale zones |
| Circuit correctness | `CONNECTION_GRAPH`, `ERC_TESTER`, `NGSPICE` | Headless simulate, verified blocks |
| Revisions | `PCB_DIFFER`, git | "Why it changed" from the journal |
| Outputs | Jobs, `kicad-cli` | Factory presets, Evidence Pack |

**Next practical step:** build KiCad headless (spike S1 in `kicad-core-review.md`), then time a load, a commit and a full DRC on a real board. That tells us how fast the agent loop can go.
