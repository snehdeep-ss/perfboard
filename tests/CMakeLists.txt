# Tests: unit/ (one folder per library, no board) and integration/ (real boards through KiCad).
# Framework: GoogleTest (ADR-0010). Run them with scripts/test.sh; the `long` ones with scripts/test.sh --long
# (smoke runs them).

# Start with no include paths or defines: this folder sits inside KiCad's build, which would
# otherwise hand us (and GoogleTest) its own. Unit tests of core must not see KiCad, and
# perfboard_add_kicad_program() refuses a folder that didn't clear them.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

# GoogleTest, the perfboard-tests target and perfboard_add_unit_test() (shared with cmake/kicad-free/).
include( PerfboardTests )

add_subdirectory( common )
add_subdirectory( unit )
add_subdirectory( integration )
