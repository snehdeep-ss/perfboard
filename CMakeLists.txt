# perfboard: root of OUR build.
#
# This is not a standalone CMake project. KiCad's build adds it as a subdirectory through
# patches/0001 (-DPERFBOARD_ROOT_DIR=<this repo>), so our code can link KiCad's libraries.
# Use scripts/build.sh. See docs/build.md and docs/STRUCTURE.md.

if( NOT TARGET pcbcommon )
    message( FATAL_ERROR "perfboard must be built through KiCad's build: run scripts/build.sh" )
endif()

set( PERFBOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR} )

# perfboard's version label (L1-T10): the engine's `--version` and every SessionInfo say it. The MCP adapter's
# adapters/mcp/pyproject.toml and src/perfboard_mcp/__init__.py say the same; its test_version.py fails if they
# differ. CHANGELOG.md's newest entry names it too.
set( PERFBOARD_VERSION "0.2.0" )
# Where the source of this build is published (L1-T10), printed by `--version`. Not decided yet (the publishing
# track, L1-T11 and L1-T14), so a plain sentence. A cache variable, so the release build can set it without a change
# here: cmake -DPERFBOARD_SOURCE_ADDRESS=<address> <build folder>. No quote or backslash (it goes into a C++ text).
set( PERFBOARD_SOURCE_ADDRESS "not published yet" CACHE STRING
    "where the source of this build is published (printed by perfboard-engine --version)" )

# All our programs land in one stable place: build/<type>/bin/
set( CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin )
list( APPEND CMAKE_MODULE_PATH ${PERFBOARD_ROOT}/cmake )
include( PerfboardWarnings )
include( PerfboardKicadHalves )

# Libraries (src/perfboard/<lib>), in layer order: lower layers first.
add_subdirectory( src/perfboard/core )
add_subdirectory( src/perfboard/model )
add_subdirectory( src/perfboard/solvers )
add_subdirectory( src/perfboard/analysis )
add_subdirectory( src/perfboard/calc )
add_subdirectory( src/perfboard/schematic )
add_subdirectory( src/perfboard/kicad )
add_subdirectory( src/perfboard/kicad_sch )
add_subdirectory( src/perfboard/kernel )
add_subdirectory( src/perfboard/api )

# Programs (apps/): wiring only.
add_subdirectory( apps/engine )
add_subdirectory( apps/client )
add_subdirectory( apps/schematic )

# Benchmarks (bench/) and tests.
add_subdirectory( bench )

# The tests need GoogleTest, which is downloaded while configuring. The release image's build (packaging/, L1-F4)
# runs with no network and builds no tests: it sets this OFF (scripts/build.sh: PERFBOARD_BUILD_TESTS=OFF).
option( PERFBOARD_BUILD_TESTS "build perfboard's tests (downloads GoogleTest while configuring)" ON )
if( PERFBOARD_BUILD_TESTS )
    add_subdirectory( tests )
endif()
