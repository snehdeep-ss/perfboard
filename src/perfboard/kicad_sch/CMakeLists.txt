# perfboard_kicad_sch (M8b-T3, ADR-0030): the ONLY library that includes KiCad's schematic headers. The schematic
# worker's program set-up, loading a schematic project as kicad-cli does, KiCad's netlist of it, its ERC (M8b-T4),
# saving a copy, (M8b-T6) the editor that puts a drawing in through one SCH_COMMIT and proves it, with the
# transaction path, (M8b-T7) the session with its journal, undo by replay and replay, and (M8b-T8) the pipe server
# the engine talks to, with a sheet's view and its pictures.
#
# KiCad's schematic code is compiled with EESCHEMA defined and eeschema's include folders, with its own Kiface()
# (the M8b plan's K11). The board half (perfboard_kicad) is compiled with PCBNEW and pcbnew's folders, with the
# board's Kiface(). So the two are separate libraries, and they never meet in one program: the board half and the
# schematic half share class names with different code (the spike's S5 (a): 40 duplicate symbols in a link try).
# cmake/PerfboardKicadHalves.cmake checks every target of our build.
#
# An OBJECT library, as perfboard_kicad, for the same reason (src/perfboard/kicad/CMakeLists.txt): KiCad's objects
# come after us on the link line yet call our Kiface(); object files are always linked in full, in any order.

add_library( perfboard_kicad_sch OBJECT
    DrawingCompare.cpp
    EmptyProject.cpp
    NewFolder.cpp
    PipeServer.cpp
    ProjectFolder.cpp
    SchematicDowngrade.cpp
    SchematicEditor.cpp
    SchematicErc.cpp
    SchematicFields.cpp
    SchematicFind.cpp
    SchematicItems.cpp
    SchematicKiface.cpp
    SchematicLoader.cpp
    SchematicNetlist.cpp
    SchematicProgram.cpp
    SchematicPush.cpp
    SchematicPushChecks.cpp
    SchematicSaver.cpp
    SchematicSession.cpp
    SchematicSessionLayout.cpp
    SchematicSessionReplay.cpp
    SchematicSessionViews.cpp
    SchematicSheets.cpp
    SheetReadability.cpp
    TransactionRunner.cpp
)

# KiCad's headers pick the schematic's unit scale (100 nm) when EESCHEMA is defined, as KiCad's own schematic
# tests are compiled (qa/tests/eeschema/CMakeLists.txt). Never PCBNEW here. PRIVATE: only this library sees them.
target_compile_definitions( perfboard_kicad_sch PRIVATE EESCHEMA )

# Only src/ is public: our public headers forward-declare KiCad types, so programs that use this library never see
# KiCad's headers. KiCad's folders are PRIVATE and SYSTEM, so warnings inside them don't hit our -Werror.
# eeschema's own folders (eeschema/CMakeLists.txt); netlist_exporter_xml.h includes sch_edit_frame.h, which needs
# the tool, widget and dialog folders on the path (headers only: nothing of the screen is called).
target_include_directories( perfboard_kicad_sch PUBLIC ${PERFBOARD_ROOT}/src )
target_include_directories( perfboard_kicad_sch SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/common/dialogs
    ${CMAKE_SOURCE_DIR}/eeschema
    ${CMAKE_SOURCE_DIR}/eeschema/netlist_exporters
    ${CMAKE_SOURCE_DIR}/eeschema/dialogs
    ${CMAKE_SOURCE_DIR}/eeschema/libview
    ${CMAKE_SOURCE_DIR}/eeschema/symbol_editor
    ${CMAKE_SOURCE_DIR}/eeschema/tools
    ${CMAKE_SOURCE_DIR}/eeschema/widgets
    ${CMAKE_SOURCE_DIR}/kicad/pcm
    ${CMAKE_BINARY_DIR}            # KiCad's generated headers (config.h, ...)
    ${CMAKE_BINARY_DIR}/eeschema   # eeschema's generated lexer headers
)
if( NGSPICE_INCLUDE_DIR )
    target_include_directories( perfboard_kicad_sch SYSTEM PRIVATE ${NGSPICE_INCLUDE_DIR} )
endif()
perfboard_set_warnings( perfboard_kicad_sch )

# The schematic link set: KiCad's own schematic test program's (qa/tests/eeschema/CMakeLists.txt, without its test
# libraries) plus what the _eeschema.kiface module adds (core, pcm, markdown_lib): the set the spike linked and ran
# on all 17 demo folders. No ngspice: KiCad loads it at run time, only when a simulation starts (the M8b plan's K2).
# Never pcbnew_kiface_objects (the board half).
set( PERFBOARD_KICAD_SCH_LINK_SET
    eeschema_kiface_objects
    common
    kicommon
    pads_common
    pcm
    kimath
    core
    markdown_lib
    nlohmann_json
    ${wxWidgets_LIBRARIES}
    ${GDI_PLUS_LIBRARIES}
    Boost::headers
)
set_property( GLOBAL PROPERTY PERFBOARD_KICAD_SCH_LINK_SET "${PERFBOARD_KICAD_SCH_LINK_SET}" )

target_link_libraries( perfboard_kicad_sch
    PUBLIC perfboard_core perfboard_schematic
    PRIVATE ${PERFBOARD_KICAD_SCH_LINK_SET} )

# The set's own include folders arrive as plain -I; list them again as SYSTEM (as perfboard_kicad does; /usr/include
# is left out, it breaks the standard headers' #include_next).
foreach( lib IN LISTS PERFBOARD_KICAD_SCH_LINK_SET )
    if( TARGET ${lib} )
        target_include_directories( perfboard_kicad_sch SYSTEM PRIVATE
            "$<FILTER:$<TARGET_PROPERTY:${lib},INTERFACE_INCLUDE_DIRECTORIES>,EXCLUDE,^/usr/include/?$>" )
    endif()
endforeach()

# picosha2 (KiCad's bundled header-only sha256): the session's journal hashes the saved sheets (M8b-T7).
target_include_directories( perfboard_kicad_sch SYSTEM PRIVATE
    $<TARGET_PROPERTY:picosha2,INTERFACE_INCLUDE_DIRECTORIES> )

# eeschema's generated lexer headers must exist before our files compile (as KiCad's qa_eeschema_tools waits).
add_dependencies( perfboard_kicad_sch eeschema_kiface_objects )

# perfboard_add_kicad_sch_program( <name> <sources...> ): the ONE way to make a program (or test) that uses
# perfboard_kicad_sch, as perfboard_add_kicad_program() is for the board half (src/perfboard/kicad/CMakeLists.txt):
# - <name>_main: an OBJECT library that compiles the sources with our strict warnings, with no include folders or
#   defines of its own, linking only perfboard_kicad_sch (which exports just src/). So `#include <schematic.h>` in
#   the program's code fails to compile. The calling folder must clear what it inherits from KiCad's build first.
# - <name>: the program, built from <name>_main's objects and linked with KiCad's schematic half.
# Neither may ever link the board half: configuring stops if one does (cmake/PerfboardKicadHalves.cmake).
function( perfboard_add_kicad_sch_program name )
    get_directory_property( folderIncludes INCLUDE_DIRECTORIES )
    get_directory_property( folderDefines COMPILE_DEFINITIONS )
    if( folderIncludes OR folderDefines )
        message( FATAL_ERROR "perfboard_add_kicad_sch_program(${name}): this folder "
            "(${CMAKE_CURRENT_SOURCE_DIR}) still has KiCad's include folders or defines, "
            "which would reach the program's code. "
            "Add this line near the top of its CMakeLists.txt:\n"
            "  set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES \"\" COMPILE_DEFINITIONS \"\" )" )
    endif()

    add_library( ${name}_main OBJECT ${ARGN} )
    set_target_properties( ${name}_main PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )
    perfboard_set_warnings( ${name}_main )
    target_link_libraries( ${name}_main PRIVATE perfboard_kicad_sch )

    add_executable( ${name} $<TARGET_OBJECTS:${name}_main> )
    perfboard_link_kicad_sch( ${name} )
endfunction()

# Links a program with perfboard_kicad_sch and KiCad's schematic half. Called by perfboard_add_kicad_sch_program();
# refuses a program that compiles its own sources (they would see KiCad's include folders). The link set goes
# directly on the program, so CMake keeps KiCad's order and adds eeschema_kiface_objects' files.
function( perfboard_link_kicad_sch target )
    get_property( sources TARGET ${target} PROPERTY SOURCES )
    foreach( source IN LISTS sources )
        if( NOT source MATCHES "^\\$<TARGET_OBJECTS:" )
            message( FATAL_ERROR "perfboard_link_kicad_sch(${target}): the program compiles '${source}' "
                "itself, so that file would see KiCad's headers. Use perfboard_add_kicad_sch_program()." )
        endif()
    endforeach()

    get_property( linkSet GLOBAL PROPERTY PERFBOARD_KICAD_SCH_LINK_SET )
    target_link_libraries( ${target} PRIVATE perfboard_kicad_sch ${linkSet} )

    # KiCad looks for its API schema in the build tree at start-up (KICAD_RUN_FROM_BUILD_DIR): the board half's
    # one shared copy step (src/perfboard/kicad/CMakeLists.txt), a plain file copy that links nothing.
    add_dependencies( ${target} perfboard_kicad_schemas )
endfunction()
