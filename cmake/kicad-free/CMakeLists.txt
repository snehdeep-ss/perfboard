# The KiCad-free part of perfboard on its own (BACKLOG B144): the libraries core, model, solvers, analysis, calc,
# schematic and kernel (perfboard_kernel, not the Session) with their unit tests, built WITHOUT KiCad's build. A
# fresh clone builds and tests them in a couple of minutes (scripts/test-kicad-free.sh), and the build proves they need
# no KiCad: there are no KiCad include paths here at all, so a KiCad header in them stops the build. The only
# thing taken from the KiCad submodule is its bundled header-only nlohmann/json (the kernel's JSON codec, the
# schematic library's ERC JSON); nothing of KiCad is built.
#
#   cmake -S cmake/kicad-free -B build/kicad-free -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/kicad-free && ctest --test-dir build/kicad-free
#
# The full build (scripts/build.sh, inside KiCad's) stays the one that builds everything else.

cmake_minimum_required( VERSION 3.22 )
project( perfboard_kicad_free LANGUAGES C CXX )

get_filename_component( PERFBOARD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE )
set( CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin )
list( APPEND CMAKE_MODULE_PATH ${PERFBOARD_ROOT}/cmake )
include( PerfboardWarnings )
enable_testing()

# A git worktree has no KiCad submodule: point this at the main checkout's copy.
set( PERFBOARD_NLOHMANN_JSON_DIR ${PERFBOARD_ROOT}/third_party/kicad/thirdparty/nlohmann_json
    CACHE PATH "KiCad's bundled nlohmann/json" )
if( NOT EXISTS ${PERFBOARD_NLOHMANN_JSON_DIR}/CMakeLists.txt )
    message( FATAL_ERROR "no nlohmann/json at PERFBOARD_NLOHMANN_JSON_DIR (${PERFBOARD_NLOHMANN_JSON_DIR}): run "
        "scripts/bootstrap.sh, or point PERFBOARD_NLOHMANN_JSON_DIR at a checkout that has the KiCad submodule" )
endif()
add_subdirectory( ${PERFBOARD_NLOHMANN_JSON_DIR} nlohmann_json EXCLUDE_FROM_ALL )

foreach( lib core model solvers analysis calc schematic kernel )
    add_subdirectory( ${PERFBOARD_ROOT}/src/perfboard/${lib} src/${lib} )
endforeach()

include( PerfboardTests )
foreach( lib core model solvers analysis calc schematic kernel )
    add_subdirectory( ${PERFBOARD_ROOT}/tests/unit/${lib} tests/${lib} )
endforeach()
