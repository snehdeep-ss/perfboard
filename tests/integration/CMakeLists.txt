# Integration tests: GoogleTest programs that load real boards through KiCad (docs/STRUCTURE.md).
# One folder per library under test. Boards come from tests/boards/corpus.txt.
# GoogleTest and the perfboard-tests target come from tests/CMakeLists.txt.

# perfboard_add_kicad_program() refuses a folder that still has KiCad's include folders or defines.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

# perfboard_add_integration_test( <program> <prefix> [LONG <gtest filter>] <sources...> ): one GoogleTest
# program that may use perfboard_kicad (and so links KiCad), with our own main (common/IntegrationMain.cpp:
# KiCad starts only when tests run, not when CTest lists them) and the test-board list (common/TestBoards).
# Made with perfboard_add_kicad_program(), so `#include <board.h>` in a test fails to compile.
# Each test case becomes its own CTest test named <prefix>.<Suite>.<Case>, e.g.
# perfboard.integration.kicad.Corpus/BoardLoadTest.FingerprintIsTheSameTwice/ecc83pp. LONG: the cases
# labelled `long` (perfboard_discover_tests(), cmake/PerfboardTests.cmake).
function( perfboard_add_integration_test program prefix )
    cmake_parse_arguments( PARSE_ARGV 2 arg "" "LONG" "" )
    if( "LONG" IN_LIST arg_KEYWORDS_MISSING_VALUES )
        message( FATAL_ERROR "perfboard_add_integration_test( ${program} ): LONG needs a GoogleTest filter" )
    endif()
    set( common ${PERFBOARD_ROOT}/tests/integration/common )
    perfboard_add_kicad_program( ${program} ${common}/IntegrationMain.cpp ${common}/TestBoards.cpp
        ${arg_UNPARSED_ARGUMENTS} )
    target_include_directories( ${program}_main PRIVATE ${common} )
    target_compile_definitions( ${program}_main PRIVATE PERFBOARD_REPO_ROOT="${PERFBOARD_ROOT}" )
    target_link_libraries( ${program}_main PRIVATE GTest::gtest )
    target_link_libraries( ${program} PRIVATE GTest::gtest )
    # NO_PRETTY_VALUES: keep the board's path out of the CTest name (the board name is already in it).
    perfboard_discover_tests( ${program} ${prefix} "${arg_LONG}" NO_PRETTY_VALUES )
    add_dependencies( perfboard-tests ${program} )
endfunction()

add_subdirectory( api )
add_subdirectory( kicad )
add_subdirectory( kicad_sch )
add_subdirectory( kernel )
