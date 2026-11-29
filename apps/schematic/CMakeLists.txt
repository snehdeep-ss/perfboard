# perfboard-schematic: the schematic worker program (M8b-T3, ADR-0030). Wiring and argument parsing only; the work
# is done in src/perfboard/kicad_sch/ and src/perfboard/schematic/ (docs/STRUCTURE.md).
#
# perfboard_add_kicad_sch_program() compiles Main.cpp in perfboard-schematic_main, which can't see KiCad's headers,
# and links the program with KiCad's schematic half only, never the board half (src/perfboard/kicad_sch/).

# Start with no include paths or defines from KiCad's build (the helper checks that this was done).
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

perfboard_add_kicad_sch_program( perfboard-schematic Main.cpp BuildStamp.cpp CommandLine.cpp ProjectCommands.cpp WorkerOutput.cpp )

# The commits this build is made from, for the journal's header (BuildStamp.hpp, M8b-T7): the engine's script, its
# own copy of the generated header here. It changes only when a commit does.
set( perfboardSchematicBuildStamp ${CMAKE_CURRENT_BINARY_DIR}/GeneratedBuildStamp.hpp )
add_custom_target( perfboard-schematic-build-stamp
    COMMAND ${CMAKE_COMMAND} -DPERFBOARD_ROOT=${PERFBOARD_ROOT} -DOUTPUT_FILE=${perfboardSchematicBuildStamp}
        -DPERFBOARD_VERSION=${PERFBOARD_VERSION} "-DPERFBOARD_SOURCE_ADDRESS=${PERFBOARD_SOURCE_ADDRESS}"
        -P ${PERFBOARD_ROOT}/cmake/WriteBuildStamp.cmake
    BYPRODUCTS ${perfboardSchematicBuildStamp}
    VERBATIM )
add_dependencies( perfboard-schematic_main perfboard-schematic-build-stamp )
target_include_directories( perfboard-schematic_main PRIVATE ${CMAKE_CURRENT_BINARY_DIR} )
