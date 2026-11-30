# What perfboard ships that others made

This list names what the container image carries that is not perfboard's own code, with each licence. The
licence texts are in the image: `/opt/perfboard/licenses/` (perfboard's own, KiCad's, the patches), each Ubuntu
package's in `/usr/share/doc/<package>/copyright`, and each Python package's in its `dist-info` folder in the
adapter's virtual environment. The source repository itself holds only perfboard's own files, our patches, and
KiCad as a pointer (a git submodule).

## KiCad
- **What:** KiCad's source at the commit `third_party/kicad` pins, built into the engine and its schematic worker
  (`perfboard-schematic`, which holds KiCad's schematic code; both use KiCad's shared libraries in
  `/opt/perfboard/lib/`), with our patches (`patches/*.patch`). By the KiCad project, <https://www.kicad.org/>.
- **Licence:** GPL-3.0-or-later as a combined work. KiCad's own `thirdparty/` folder holds libraries under other
  free licences, and the two programs have many of them built in: MIT, BSD-2-Clause (nanoflann, libpopcnt,
  gzip-hpp), BSD-3-Clause (rapidcsv), Boost (BSL-1.0: Clipper2 and others), ISC, Apache-2.0, MPL-2.0 (Eigen),
  LGPL-2.1-or-later (planegcs), GPL-2.0-or-later (dxflib, potrace), GPL-3.0-or-later (zint), zlib (nanosvg), CC0,
  and public domain (the lemon parser generator, whose template goes into KiCad's generated parsers). KiCad's
  `LICENSE.README` names each library's licence.
- **The texts in the image:** KiCad's licence files in `/opt/perfboard/licenses/kicad/`, and each bundled library's
  own licence files in `/opt/perfboard/licenses/kicad/thirdparty/<library>/`. `thirdparty/INDEX.md` there says which
  file or text covers which library; the few with no file of their own get the common text and the notice from
  their own files.
- **Others' code inside KiCad's own folders:** some of KiCad's source files hold code from others under their own
  notices (earcut, ISC; SMAA, MIT; Bezier code under BSD-2-Clause, MIT and Apache-2.0; KiCad's IBIS code,
  BSD-3-Clause; code from the Android Open Source Project, the LLVM Project and Ecma International, Apache-2.0; and
  others). The image carries each notice in `/opt/perfboard/licenses/kicad/notices/<name>/`, listed in the same
  `thirdparty/INDEX.md`.
- **Our patches** to KiCad are GPL-3.0-or-later, like KiCad; the image carries them in
  `/opt/perfboard/licenses/patches/`.

## KiCad's demo boards
- **What:** the ecc83 and multichannel demo boards by the KiCad project, CC BY-SA 4.0, unchanged
  (`/opt/perfboard/third_party/kicad/demos/ecc83/` and `.../demos/multichannel/`: each board, its project, and for
  multichannel its footprint library table and footprints).
- **Licence:** CC BY-SA 4.0 (<https://creativecommons.org/licenses/by-sa/4.0/>; the text:
  `/opt/perfboard/licenses/kicad/LICENSE.CC-BY-SA-4.0`). They are files beside the programs, not part of them.

## Fonts
- **DejaVu** (Ubuntu's `fonts-dejavu-core` and `fonts-dejavu-mono`): the Bitstream Vera fonts licence, with
  DejaVu's changes in the public domain. Free to use and to pass on; the font may not be sold by itself.

## Ubuntu's packages
The image is built on `ubuntu:24.04` with packages from Ubuntu's archive as it was on 2026-11-18
(`snapshot.ubuntu.com`, `packaging/Dockerfile`). Each package keeps its copyright file in
`/usr/share/doc/<package>/copyright`, which names its licences (GPL, LGPL, BSD, MIT and others). The source of each
package version is in Ubuntu's archive and its snapshot of that day.

## The MCP adapter's Python packages
The adapter (`adapters/mcp/`, Apache-2.0) runs with these 30 packages, at the versions `adapters/mcp/uv.lock` pins
(`uv export --no-dev`; 2 more in the lock are for Windows or a browser only and are not installed). The licences
are as each package's own metadata states them.

| Package | Version | Licence |
|---|---|---|
| annotated-types | 0.8.0 | MIT |
| anyio | 4.15.1 | MIT |
| attrs | 26.1.0 | MIT |
| cffi | 2.1.1 | MIT-0 |
| click | 8.5.0 | BSD-3-Clause |
| cryptography | 50.0.2 | Apache-2.0 OR BSD-3-Clause |
| grpcio | 1.85.0 | Apache-2.0 |
| h11 | 0.16.0 | MIT |
| httpcore2 | 2.16.0 | BSD-3-Clause |
| httpx2 | 2.16.0 | BSD-3-Clause |
| idna | 3.20 | BSD-3-Clause |
| jsonschema | 4.26.0 | MIT |
| jsonschema-specifications | 2025.9.1 | MIT |
| mcp | 2.3.0 | MIT |
| mcp-types | 2.3.0 | MIT |
| opentelemetry-api | 1.45.1 | Apache-2.0 |
| protobuf | 7.36.2 | BSD-3-Clause |
| pycparser | 3.12 | BSD-3-Clause |
| pydantic | 2.14.1 | MIT |
| pydantic-core | 2.50.1 | MIT |
| pyjwt | 2.15.1 | MIT |
| python-multipart | 0.0.32 | Apache-2.0 |
| referencing | 0.37.0 | MIT |
| rpds-py | 2026.9.1 | MIT |
| sse-starlette | 3.6.0 | BSD-3-Clause |
| starlette | 1.10.0 | BSD-3-Clause |
| truststore | 0.10.5 | MIT |
| typing-extensions | 4.16.0 | PSF-2.0 |
| typing-inspection | 0.4.4 | MIT |
| uvicorn | 0.54.0 | BSD-3-Clause |

The four packages under Apache-2.0 (grpcio, opentelemetry-api, python-multipart, cryptography) ship their licence
text and no NOTICE file at these versions (read in their `dist-info` folders on Linux).

`opentelemetry-api` is the interface only (no part that sends data), pulled in by `mcp`; perfboard sends nothing,
and every container line in the docs runs the image with `--network none`.

## Not in the image
- **Freerouting** (GPL-3.0), which `scripts/get-freerouting.sh` fetches and builds with our patches
  (`patches/freerouting/`), for the tests and for `route_board`'s router `"freerouting"` when you build from source.
- The adapter's tools for development and tests (`pytest`, `ruff`, `mypy`, `grpcio-tools` and others in `uv.lock`'s
  `dev` group).
