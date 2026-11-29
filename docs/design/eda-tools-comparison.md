# KiCad vs LibrePCB vs Horizon EDA vs atopile: Feature Comparison

*Oct 11, 2026. Built from each project's **source code** (latest `main` cloned Oct 10–11) plus official release notes.*
*✅ yes · 🟨 partial or basic · ❌ no · ❓ not confirmed*

---

## 1. The four tools in one line each

| Tool | One-liner | Analogy |
|---|---|---|
| **KiCad 10** | The full professional open-source suite, 30+ years old, with the biggest user base | A **fully equipped industrial workshop**: every machine, a bit cluttered |
| **LibrePCB 2.1** | A clean, beginner-friendly full suite, currently being rebuilt with a modern UI and Rust | A **well-organised home workshop**: tidy and easy, fewer machines |
| **Horizon EDA 2.7** | An engineer's design-purist suite with superb parts management, built around KiCad's router | A **precision watchmaker's bench**: beautifully organised, made for experts |
| **atopile** | Not an editor. A **language and compiler**: write circuits as code, and it picks parts and updates a KiCad board | A **recipe compiler**: you write the recipe, it shops for the ingredients, but you still cook (lay out) in KiCad |

---

## 2. At a glance

| | KiCad | LibrePCB | Horizon EDA | atopile |
|---|---|---|---|---|
| **Latest version** | 10.0.x (Mar 2026) | 2.1.0 (May 2026) | 2.7.2 | 0.x (PyPI) |
| **Last commit on main (when cloned)** | Oct 10, 2026 | Oct 8, 2026 | Oct 4, 2026 | Mar 11, 2026 ⚠️ |
| **License** | GPL-3 | GPL-3 | GPL-3 | **MIT** |
| **Language** | C++ (wxWidgets) | C++ → moving to **Rust**, Slint UI | C++ (GTK) | Python + TypeScript |
| **Code size (code lines)** | **~1,150k** | ~203k | ~143k | ~183k |
| **Platforms** | Windows · macOS · Linux | Windows · macOS · Linux | Linux · Windows | macOS · Linux · Windows (WSL) |
| **Who it's for** | Everyone, hobby to professional | Beginners and makers | Experienced engineers | Software-minded engineers, teams |
| **Backing** | Big community, KiCad Services Corp, sponsors | NLnet grants, Patreon, small team | Very small team | YC startup ($500k seed) |
| **File format** | Text S-expressions | Text S-expressions | **JSON** (UUIDs everywhere) | `.ato` code → KiCad files |

⚠️ atopile's `main` branch had no commits from March to October 2026 when I cloned it. Development may have moved elsewhere or slowed. Worth checking before relying on it.

---

## 3. Detailed features

### 3.1 Schematic
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| Graphical schematic editor | ✅ | ✅ | ✅ | ❌ (code instead; viewer only) |
| Hierarchical sheets / blocks | ✅ | 🟨 (multi-page) | ✅ (blocks) | ✅ (modules) |
| Buses | ✅ | ✅ (new in 2.0) | ✅ | ✅ (interfaces) |
| Electrical rules check (ERC) | ✅ (rich) | ✅ (~14 checks) | ✅ | ✅ (compiler checks + assertions) |
| Design variants (same design, different parts) | ✅ (new in 10) | ❓ | ❓ | 🟨 (via code parameters) |
| Reusable circuit blocks | ✅ (design blocks) | ❌ | ✅ (blocks) | ✅✅ **package registry** |
| Units, tolerances, **equations in the design** | ❌ | ❌ | 🟨 (parameters) | ✅✅ **core feature** |
| Cross-probing schematic ↔ board | ✅ | ✅ (new in 2.1) | ✅ | 🟨 (via KiCad) |

### 3.2 Parts and libraries
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| Official library size | ✅✅ Huge (thousands of symbols, footprints, STEP models) | 🟨 Growing, online library manager | 🟨 "Pool" (curated) | 🟨 Package registry + LCSC parts |
| Library management quality | 🟨 Powerful but complex | ✅ Easy, auto-updates | ✅✅ **Best in class**: unified parts "pool" with parametric search | ✅ Like npm/pip packages |
| Database / HTTP libraries (company part DB) | ✅ | ❌ | 🟨 | 🟨 |
| **Automatic part picking** (choose a real resistor or capacitor for the spec) | ❌ | ❌ | 🟨 (parametric search, manual) | ✅✅ **solver picks from JLC/LCSC** |
| Import other tools' libraries | ✅ many | ✅ KiCad + Eagle libraries | 🟨 | 🟨 |

### 3.3 Board layout
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| Graphical PCB editor | ✅ | ✅ | ✅ | ❌ **(uses KiCad)** |
| Max copper layers | 32 | ✅ multi-layer | ✅ multi-layer | (KiCad's) |
| Layer stackup manager | ✅ | 🟨 | ✅ | (KiCad's) |
| Copper pours, zones, keep-outs | ✅ | ✅ (planes, zones, keep-outs) | ✅ | (KiCad's) |
| Teardrops | ✅ | ❌ | ❓ | (KiCad's) |
| Via stitching | ✅ (generator) | ❌ | ❓ | (KiCad's) |
| **Layout reuse** (copy a channel's layout) | ✅ multichannel tool | ❌ | 🟨 | ✅ **layout sync of reusable modules** |
| Auto-placement | 🟨 (old, weak) | ❌ | ❌ | ❌ |
| Auto test points | ❌ | ❌ | ❌ | ✅ (exporter) |

### 3.4 Routing
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| Interactive routing | ✅✅ | ✅ (basic) | ✅✅ | (KiCad's) |
| **Push-and-shove** | ✅✅ (the original) | ❌ | ✅ (**uses KiCad's router**) | (KiCad's) |
| Differential pairs | ✅ | ❌ | ✅ | (KiCad's) |
| Length / time tuning (meanders) | ✅✅ (overhauled in 10, time-domain) | ❌ | 🟨 ❓ | (KiCad's) |
| Built-in autorouter | ❌ (Freerouting via export) | 🟨 **Freerouting round trip built in** | ❌ | ❌ |

### 3.5 Rules and checks
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| DRC | ✅✅ ~35 checks, multithreaded, suggested fixes (10) | ✅ ~39 check types | ✅ ~22 rule types | 🟨 (post-PCB checks + KiCad's DRC) |
| **Custom rules language** | ✅✅ (+ graphical editor in 10) | ❌ | 🟨 (rule matching by net/component) | ✅ (assertions in code) |
| Schematic ↔ board parity check | ✅ | ✅ | ✅ | ✅ (compiler keeps them in sync) |
| Height restrictions | 🟨 (custom rules) | ❌ | ✅ | ❌ |
| Creepage / clearance for high voltage | ✅ (creepage engine) | ❌ | ❌ | ❌ |
| DRC settings shared via libraries | 🟨 | ✅ (new in 2.0) | 🟨 | ✅ (in packages) |

### 3.6 Simulation and analysis
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| Circuit simulation (SPICE) | ✅✅ **ngspice built in** + IBIS models | ❌ | ❌ | ❌ (not built in; their EEBench uses SPICE separately) |
| Engineering calculators | ✅ (impedance, track width, via, spacing...) | ❌ | ❌ | ✅ (equations solved in the design) |
| Power tree report | ❌ | ❌ | ❌ | ✅ (exporter) |
| Signal integrity / EMC analysis | ❌ | ❌ | ❌ | ❌ |

### 3.7 3D and outputs
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| 3D viewer | ✅✅ (+ ray-traced renders) | ✅ (layer transparency in 2.0) | ✅ | 🟨 (images via KiCad) |
| STEP export | ✅ | ✅ | ✅ | ✅ |
| Gerber + drill | ✅ | ✅ (Gerber X2) | ✅ | ✅ (via KiCad) |
| ODB++ | ✅ | ❌ | ✅ | (KiCad's) |
| IPC-2581 | ✅ | ❌ | ❌ | (KiCad's) |
| IPC-D-356 netlist | ✅ | ✅ | ❓ | (KiCad's) |
| BOM + pick-and-place | ✅ | ✅ (+ interactive HTML BOM) | ✅ | ✅ (**JLCPCB-ready BOM**) |
| PDF / SVG / images | ✅ (+ 3D PDF in 10) | ✅ | ✅ | ✅ |
| **Order PCBs from inside the app** | ❌ | ✅ (integrated ordering, runs ERC/DRC first) | ❌ | ❌ |

### 3.8 Importing other tools' designs
| From | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| Altium | ✅ | ❌ | ❌ | ❌ |
| Eagle | ✅ | ✅ (projects + libraries) | ❌ | ❌ |
| Cadence Allegro, PADS, CADSTAR, P-CAD, DipTrace, EasyEDA, gEDA, Fabmaster, Sprint Layout, EasyPC | ✅ (19 board formats total) | ❌ | ❌ | ❌ |
| DXF outlines | ✅ | ✅ | ✅ | ❌ |
| STEP models | ✅ | ✅ | ✅ | ✅ |

### 3.9 Automation, collaboration and AI-readiness (most important for perfboard)
| Feature | KiCad | LibrePCB | Horizon | atopile |
|---|---|---|---|---|
| Command-line tool | ✅✅ `kicad-cli`: ERC, DRC, all exports, render, job sets | ✅ `librepcb-cli`: ERC, DRC, exports | 🟨 (via Python) | ✅✅ `ato build` (CI-friendly) |
| **Headless scripting API** | ✅ IPC API (protobuf over socket, Python bindings) + `api-server` | ❌ | ✅ **Python module**: open board, run checks, export Gerber/ODB/STEP/PDF/BOM/pick-and-place, 3D render | ✅✅ The whole tool *is* code |
| **AI-agent integration** | 🟨 Community MCP servers; no built-in AI | ❌ | ❌ | ✅ **Built-in MCP server**, editor extension, AI-friendly language |
| Git / version control | ✅ built-in git + board **diff & merge** | 🟨 (text files work with git) | 🟨 (JSON works with git) | ✅✅ (code-native, CI) |
| Design reviewable as text | 🟨 (verbose S-expressions) | 🟨 | ✅ (clean JSON) | ✅✅ (readable code) |
| Writes edits from a program (not just reads) | ✅ (API: create, update, delete items) | ❌ | 🟨 (mainly reads and exports) | ✅ (via code → KiCad) |
| Placement / routing callable from code | ❌ (interactive only; our gap) | ❌ | ❌ | ❌ |

---

## 4. Strengths and weaknesses

### KiCad
- **Strengths:**
  - The **most complete** of the four: router, simulation, rules language, importers, exports, git diff.
  - The **biggest user base**, which means a huge library ecosystem and a file format everyone reads.
  - **Headless pieces already exist**: `kicad-cli` and the API server.
- **Weaknesses:**
  - Huge and complex (1.15M lines), with an editor-centric core.
  - No autorouter, weak autoplacement, and no built-in AI.
  - Library management is powerful but fiddly.

### LibrePCB
- **Strengths:**
  - The **easiest to learn**, with a clean new UI (2.0).
  - Integrated PCB ordering.
  - A built-in Freerouting round trip.
  - Active development, and moving to Rust.
- **Weaknesses:**
  - No push-and-shove, differential pairs or length tuning, so it isn't ready for high-speed boards.
  - No simulation and no scripting API.
  - Few importers and a smaller ecosystem.

### Horizon EDA
- **Strengths:**
  - **Best parts and library management** (the pool), with clean JSON files and IDs everywhere.
  - Uses **KiCad's router** for professional routing.
  - A **useful headless Python module**.
- **Weaknesses:**
  - A very small team.
  - Not officially on macOS.
  - No simulation or autorouter, and a niche user base.

### atopile
- **Strengths:**
  - A **unique approach**: equations, tolerances and **automatic part picking**.
  - Reusable packages and layout reuse.
  - **AI-native**: an MCP server, readable code, and their own benchmark (EEBench).
  - MIT license.
- **Weaknesses:**
  - **No layout editor**. Placement and routing happen in KiCad.
  - Requires coding.
  - Activity on main had stalled since March when I checked.
  - Its business model is unclear.

---

## 5. What this means for perfboard

| Question | Answer |
|---|---|
| **Best base for the engine?** | **KiCad.** It's the only one with push-and-shove routing *and* differential pairs, length tuning, simulation, a rules language, 19 importers, IPC-2581/ODB++, a headless CLI, an API and a board diff. Its file format is also what everyone (including atopile, Diode and Copperhead) exports to. |
| **What to learn from LibrePCB** | Built-in **ordering with a pre-flight ERC/DRC check**, and an approachable UX. That's the experience bar for our app. |
| **What to learn from Horizon** | **Parts management done right** (one unified pool with parametric search) and clean data with IDs everywhere. A model for our parts truth database. Also proof that **KiCad's router can be pulled out and reused**. |
| **What to learn from atopile** | **Design intent as data**: units, tolerances, equations and assertions, with automatic part picking. Our verified blocks and constraints should carry exactly this kind of information. Their MCP server shows where agent integration is heading. |
| **Who's a threat?** | None of the four is directly competing on "AI designs a verified board end to end". **atopile is closest in spirit**, but it has no layout engine, which is exactly what perfboard builds. |
| **Could we combine them?** | Yes. We could **accept atopile `.ato` projects as an input format** (MIT license, so easy to integrate), letting code-first users get perfboard's placement, routing and verification. |

**Bottom line:** KiCad stays the engine. Borrow **LibrePCB's UX simplicity**, **Horizon's parts discipline** and **atopile's design-intent-as-data**, and build the one thing none of them has: **automatic placement and routing with verification that can be driven from code.**

---

### Sources
- [KiCad 10.0.0 release](https://www.kicad.org/blog/2026/03/Version-10.0.0-Released/)
- [LibrePCB 2.0.0 release](https://librepcb.org/blog/2026-01-28_release_2.0.0/)
- [LibrePCB 2.0.0 RC1](https://librepcb.org/blog/2026-01-13_release_2.0.0-rc1/)
- [LibrePCB 2.1.0 release](https://librepcb.org/blog/2026-05-19_release_2.1.0/)
- [NLnet LibrePCB 2.0 project](https://nlnet.nl/project/LibrePCB2.0/)
- [Horizon EDA 2.7.0 (Guix)](https://packages.guix.gnu.org/packages/horizon-eda/2.7.0)
- [Horizon EDA (Winget 2.7.2)](https://wingetgui.com/apps/HorizonEDA-horizon-eda)
- [atopile README](https://cdn.jsdelivr.net/gh/atopile/atopile@main/README.md)
- [atopile on YC](https://ycombinator.com/companies/atopile)
- Source code: KiCad `6a26ce9d`, LibrePCB `1e79e8d`, Horizon `2ca3a5c`, atopile `619eda7`
