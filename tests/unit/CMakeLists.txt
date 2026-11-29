# Unit tests: one folder per library (docs/STRUCTURE.md), no boards and no KiCad. GoogleTest and
# the perfboard-tests target come from tests/CMakeLists.txt.

# perfboard_add_unit_test() comes from cmake/PerfboardTests.cmake. The folders of core, model, solvers,
# analysis, calc, schematic and kernel also build without KiCad (cmake/kicad-free/, BACKLOG B144): keep them free
# of KiCad.

add_subdirectory( analysis )
add_subdirectory( api )
add_subdirectory( bench )
add_subdirectory( calc )
add_subdirectory( core )
add_subdirectory( kernel )
add_subdirectory( model )
add_subdirectory( schematic )
add_subdirectory( solvers )
