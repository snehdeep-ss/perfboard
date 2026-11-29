# Netlists and symbols written by KiCad (test data)

From KiCad's own source tree, at the commit our submodule pins (`137344c0`).
- **The netlists** (`*.net`) are copied unchanged from KiCad's QA data, which is GPL-3.0-or-later, like our engine.
- **The symbols** (`*.kicad_sym`) are cut out of a KiCad demo, the lines unchanged. KiCad's demos are under
  **CC BY-SA 4.0** (`third_party/kicad/LICENSE.README`: "All the demo files provided in demos/*"). Credit: the KiCad
  project, demo `demos/ecc83/ecc83-pp.kicad_sch`. These two files stay under CC BY-SA 4.0.

| File | From (in KiCad's source tree) | Why |
|---|---|---|
| `noconnects.net` | `qa/data/eeschema/netlists/noconnects/noconnects.net` | one chip, no-connect marks (`+no_connect` pin types), KiCad's own net names |
| `complex_hierarchy.net` | `qa/data/eeschema/netlists/complex_hierarchy/complex_hierarchy.net` | 68 parts on 3 sheets, one sheet used twice |
| `ecc83_symbol_ECC83.kicad_sym` | `demos/ecc83/ecc83-pp.kicad_sch`, lines 538 to 1034 (its `lib_symbols`: `ecc83-pp:ECC83`); cut out, lines unchanged; the KiCad project; CC BY-SA 4.0 | a real symbol of 3 units, 9 pins (M8b-T5's symbol reader; M8b-T6's pin ends and drawing) |
| `ecc83_symbol_GND.kicad_sym` | `demos/ecc83/ecc83-pp.kicad_sch`, lines 1035 to 1121 (`ecc83-pp:GND`); cut out, lines unchanged; the KiCad project; CC BY-SA 4.0 | a real power symbol |
| `test_hier_no_connect.net` | `qa/data/eeschema/netlists/test_hier_no_connect/test_hier_no_connect.net` | sheets, and no-connect marks on stacked pins |

`tests/unit/schematic/KicadNetlistTest.cpp` reads the netlists, `SymbolTextTest.cpp` the symbols and `SchematicLayoutTest.cpp` the ECC83 (drawn); their counts were
checked against the files.
