# PerfboardTests: GoogleTest (ADR-0010), the `perfboard-tests` target, perfboard_discover_tests() and
# perfboard_add_unit_test(), shared by tests/CMakeLists.txt (the full build, inside KiCad's) and cmake/kicad-free/
# (the KiCad-free part alone, BACKLOG B144).

# GoogleTest, pinned to one release and checked against its SHA256. Downloaded once at configure time into
# build/<dir>/_deps/. SYSTEM: its headers' warnings don't hit our -Werror.
include( FetchContent )
FetchContent_Declare( googletest
    URL      https://github.com/google/googletest/releases/download/v1.15.2/googletest-1.15.2.tar.gz
    URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE  # files get the time of unpacking, so a new pin rebuilds
    SYSTEM
    EXCLUDE_FROM_ALL
)
set( INSTALL_GTEST OFF CACHE BOOL "perfboard: never install GoogleTest" FORCE )
FetchContent_MakeAvailable( googletest )
include( GoogleTest )

# `perfboard-tests` builds every test program; scripts/test.sh builds it, then runs CTest.
add_custom_target( perfboard-tests )

# perfboard_discover_tests( <program> <prefix> <long filter> [gtest_discover_tests options...] ): each test case
# becomes its own CTest test named <prefix>.<Suite>.<Case>. The cases the GoogleTest filter <long filter> picks
# (empty: none) get the CTest label `long`: scripts/test.sh leaves them out so it stays under 2 minutes, and
# scripts/smoke.sh runs them (`scripts/test.sh --long`; BACKLOG B197). The filter uses GoogleTest's own names:
# `JournalPropertyTest.*` picks that suite, but a parameterised suite is named `Corpus/Suite.Case/0`, which
# `Suite.*` misses. Two discovery runs (TEST_FILTER, CMake 3.22 or later) cover every case exactly once.
# PRE_TEST: list the test cases when CTest runs, not during the build. A long case may run 65 minutes (TIMEOUT),
# past One-Air-Max's Loom test's own one-hour budget: CTest's default 1500 s cut it on a busy machine (M7-T12p).
function( perfboard_discover_tests program prefix long_filter )
    if( long_filter STREQUAL "" )
        gtest_discover_tests( ${program} TEST_PREFIX "${prefix}." DISCOVERY_MODE PRE_TEST ${ARGN} )
        return()
    endif()
    gtest_discover_tests( ${program} TEST_PREFIX "${prefix}." DISCOVERY_MODE PRE_TEST ${ARGN}
        TEST_FILTER "-${long_filter}" )
    gtest_discover_tests( ${program} TEST_PREFIX "${prefix}." DISCOVERY_MODE PRE_TEST ${ARGN}
        TEST_FILTER "${long_filter}" PROPERTIES LABELS long TIMEOUT 3900 )
endfunction()

# perfboard_add_unit_test( <program> <prefix> [LONG <gtest filter>] <sources...> ): one GoogleTest program.
# Name test suites that contain death tests `...DeathTest`: GoogleTest runs those first.
# Each test case becomes its own CTest test named <prefix>.<Suite>.<Case>, for example
# perfboard.core.ResultTest.KeepsItsError, so `ctest -R '^perfboard\.'` finds them all. LONG: see
# perfboard_discover_tests().
# Link the library under test yourself: target_link_libraries( <program> PRIVATE perfboard_<lib> ).
function( perfboard_add_unit_test program prefix )
    cmake_parse_arguments( PARSE_ARGV 2 arg "" "LONG" "" )
    if( "LONG" IN_LIST arg_KEYWORDS_MISSING_VALUES )
        message( FATAL_ERROR "perfboard_add_unit_test( ${program} ): LONG needs a GoogleTest filter" )
    endif()
    add_executable( ${program} ${arg_UNPARSED_ARGUMENTS} )
    perfboard_set_warnings( ${program} )
    target_link_libraries( ${program} PRIVATE GTest::gtest_main GTest::gmock )
    perfboard_discover_tests( ${program} ${prefix} "${arg_LONG}" )
    add_dependencies( perfboard-tests ${program} )
endfunction()
