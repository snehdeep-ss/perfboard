# ADR-0010: GoogleTest for unit tests
- Status: accepted
- Date: 2026-10-12
## Context
M1 needs a unit test framework for our libraries. Requirements:
- **Death tests:** our contracts (`PB_PRECONDITION`, ...) stop the program on purpose, and we must
  be able to test that.
- **Mocks** later, for the kernel (sessions, journal) without a real KiCad board.
- Runs from CTest (`scripts/test.sh`), one CTest test per test case.
- Builds inside KiCad's CMake tree and works with our strict warnings (`-Werror`).

Options we had:
| Option | For | Against |
|---|---|---|
| **GoogleTest 1.15.2** (download, pinned) | death tests and gMock built in; very widely known; `gtest_discover_tests` | a download at the first configure (needs network once) |
| Catch2 3.4.0 (already installed by apt) | no download; nice syntax | no death tests (we'd need a helper process); no mocks |
| Boost.Test 1.83 (installed; KiCad's own QA uses it) | no download; same as KiCad | no death tests; no mocks; heavier macros; ties our tests to Boost |

## Decision
Use **GoogleTest v1.15.2** (with gMock), fetched by CMake `FetchContent` from the GitHub release
tarball and checked against its SHA256
(`7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926`). Its headers are `SYSTEM`,
so its warnings don't hit our `-Werror`. Test programs are made with `perfboard_add_unit_test()`
(`tests/unit/CMakeLists.txt`); every test case becomes a CTest test named `perfboard.<lib>[.<group>].<Suite>.<Case>`
(for example `perfboard.core.ResultTest.KeepsItsError`, `perfboard.core.contracts.ContractsDeathTest.EngineExceptionRejectsOk`).

Contract death tests live in a separate program that compiles core's sources itself with
`-UNDEBUG`, so the Debug-only checks are tested even though our normal build is Release, and the
whole program has one `NDEBUG` setting.

## Consequences
+ Death tests and mocks are available with no extra tools.
+ Pinned and hash-checked, so every machine gets exactly the same GoogleTest.
− The first configure of a new build folder downloads about 0.9 MB from GitHub. After that it is
  cached in `build/<type>/_deps/`, and re-configuring needs no network.
− Offline machine: unpack the same tarball somewhere, check its SHA256 by hand, and configure with
  `-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=<that folder>`. CMake then skips both the download and the
  hash check, so the hand check matters.
