# perfboard_kicad: the ONLY library that includes KiCad headers (docs/STRUCTURE.md).
# Headless program shell, board loading; later the commit wrapper and KiCad <-> model conversion.
#
# Why an OBJECT library, not STATIC: from a static library the linker only takes the files that
# something read EARLIER on the link line still needs. That breaks twice here: KiCad's DRC checks
# register themselves at start-up (nothing names them), and KiCad's objects come after us yet call
# our Kiface(). Object files are always linked in full, in any order.
#
# Link set: the same as KiCad's own qa_drc_benchmark tool. pcbnew_kiface_objects (KiCad's board
# editor) is itself an OBJECT library, and CMake does not pass an object library's files on to
# whoever links us. So a PROGRAM must link it directly, together with the rest of the KiCad link
# set: use perfboard_link_kicad() below.
# ($<TARGET_OBJECTS:pcbnew_kiface_objects> doesn't work here: KiCad merges some of its sources
# into "unity" files at the very end of its configure step, and the list misses that.)
#
# pcbnew_kiface_objects still contains GUI code; we link it but never open a window. Later we may
# replace it with a GUI-free source list (see docs/build.md).

add_library( perfboard_kicad OBJECT
    BoardEditor.cpp
    BoardEditorRouting.cpp
    BoardEditorTracks.cpp
    BoardRenderer.cpp
    RenderOverlay.cpp
    BoardFingerprint.cpp
    BoardInspector.cpp
    BoardLoader.cpp
    BoardViews.cpp
    BoardWriter.cpp
    BoardDowngrade.cpp
    OwnKicadThread.cpp
    ViaProtection.cpp
    DrcRulesFile.cpp
    DrcViolations.cpp
    FootprintLibraries.cpp
    KicadFacts.cpp
    KicadThreads.cpp
    ChildProcess.cpp
    CopperChecks.cpp
    CopperReader.cpp
    DesignReader.cpp
    DetailRouter.cpp
    DsnBoard.cpp
    DsnText.cpp
    LayerLimits.cpp
    LoomCrossCheck.cpp
    ModelBuilder.cpp
    ModelChecks.cpp
    ModelOrder.cpp
    OpenFacts.cpp
    PartFrame.cpp
    PlacedCopperCheck.cpp
    PnsCacheCheck.cpp
    PnsCollisionReport.cpp
    PnsDrawing.cpp
    PnsJointCheck.cpp
    PnsPieces.cpp
    PnsSnapshot.cpp
    PnsTrackData.cpp
    PourReader.cpp
    RoutingChecks.cpp
    RoutingReader.cpp
    RoutingWallsCheck.cpp
    RoutingWallsReader.cpp
    RoutingText.cpp
    ScopedDrc.cpp
    ScopedDrcParts.cpp
    ScopedDrcSteps.cpp
    ScopedDrcView.cpp
    ScratchFolder.cpp
    SpecctraRouter.cpp
    ThermalJoins.cpp
    ThermalJoinsStarved.cpp
    ZoneFills.cpp
    ZoneTies.cpp
    EngineKiface.cpp
    HeadlessProgram.cpp
)

# KiCad's headers pick the board-editor unit scale when PCBNEW is defined. Only this library
# includes them, so it is PRIVATE.
target_compile_definitions( perfboard_kicad PRIVATE PCBNEW )

# Only src/ is public: our public headers forward-declare KiCad types, so programs that use this
# library never see KiCad's headers (the build enforces the layer rule, docs/STRUCTURE.md).
# KiCad's folders are PRIVATE and SYSTEM, so warnings inside KiCad's headers don't hit our -Werror.
target_include_directories( perfboard_kicad PUBLIC ${PERFBOARD_ROOT}/src )
target_include_directories( perfboard_kicad SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/pcbnew
    ${CMAKE_SOURCE_DIR}/pcbnew/router
    ${CMAKE_SOURCE_DIR}/pcbnew/tools
    ${CMAKE_SOURCE_DIR}/pcbnew/dialogs
    ${CMAKE_SOURCE_DIR}/3d-viewer
    ${CMAKE_SOURCE_DIR}/common/geometry
    ${CMAKE_BINARY_DIR}     # KiCad's generated headers (config.h, ...)
)
perfboard_set_warnings( perfboard_kicad )

# The KiCad link set, in KiCad's order. Static libraries are read left to right, so the order
# matters (e.g. pcbcommon needs the file importers in PCBNEW_IO_LIBRARIES AFTER it). It only stays
# in this order when a program lists it directly, so perfboard_link_kicad() does exactly that.
set( PERFBOARD_KICAD_LINK_SET
    pcbnew_kiface_objects
    3d-viewer
    connectivity
    pcbcommon
    pnsrouter
    gal
    common
    gal
    dxflib_qcad
    tinyspline_lib
    nanosvg
    markdown_lib
    nlohmann_json
    ${PCBNEW_IO_LIBRARIES}
    ${wxWidgets_LIBRARIES}
    ${GDI_PLUS_LIBRARIES}
    Boost::headers
    ${PCBNEW_EXTRA_LIBS}    # -lrt must follow Boost
)

set_property( GLOBAL PROPERTY PERFBOARD_KICAD_LINK_SET "${PERFBOARD_KICAD_LINK_SET}" )

# PRIVATE here: perfboard_kicad only needs the set's include paths and defines to compile.
target_link_libraries( perfboard_kicad PUBLIC perfboard_core perfboard_model PRIVATE ${PERFBOARD_KICAD_LINK_SET} )

# The libraries in the set hand us their include folders as plain -I paths, so warnings in those
# headers would hit our -Werror. Listing the same folders again as SYSTEM makes CMake write each
# of them once, as -isystem. (/usr/include is left out: it is already a system folder, and naming
# it with -isystem breaks the C++ standard headers' #include_next. Other standard folders such as
# /usr/local/include would need the same treatment if a KiCad library ever exported one.)
# Only each library's own folders are read, not its dependencies'. A folder that arrives deeper
# down stays -I; if its headers ever warn, the build fails loudly, so we'd notice and add it.
foreach( lib IN LISTS PERFBOARD_KICAD_LINK_SET )
    if( TARGET ${lib} )
        target_include_directories( perfboard_kicad SYSTEM PRIVATE
            "$<FILTER:$<TARGET_PROPERTY:${lib},INTERFACE_INCLUDE_DIRECTORIES>,EXCLUDE,^/usr/include/?$>" )
    endif()
endforeach()

# KiCad's API schema, copied into the build tree: HeadlessProgram sets KICAD_RUN_FROM_BUILD_DIR, so
# KiCad looks for its JSON schemas there at start-up. One shared target (not a step per program),
# so two programs built in parallel never write the same file at the same time. It copies only
# when the schema changed.
set( schemaSource ${CMAKE_SOURCE_DIR}/api/schemas/api.v1.schema.json )
set( schemaCopy ${CMAKE_BINARY_DIR}/schemas/api.v1.schema.json )
add_custom_command( OUTPUT ${schemaCopy}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/schemas
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${schemaSource} ${schemaCopy}
    DEPENDS ${schemaSource}
    COMMENT "Copying KiCad's API schema into the build tree"
)
add_custom_target( perfboard_kicad_schemas DEPENDS ${schemaCopy} )

# perfboard_add_kicad_program( <name> <sources...> ): the ONE way to make a program (or test) that
# uses perfboard_kicad. It builds two targets, so the build itself enforces the layer rule:
# - <name>_main: an OBJECT library that compiles the sources with our strict warnings. It starts
#   with no include folders or defines of its own and links only perfboard_kicad, which exports just
#   src/. So `#include <board.h>` in the program's code fails to compile.
#   CMake still adds the calling FOLDER's include folders and defines on top (inside KiCad's build,
#   every folder inherits KiCad's and wx's). So the calling folder must clear them first; this
#   function checks that and stops with the line to add if not.
# - <name>: the program. It compiles nothing itself; it is built from <name>_main's objects (our
#   own, so $<TARGET_OBJECTS> is fine here) and linked with KiCad by perfboard_link_kicad().
# Add anything else the code needs (e.g. nlohmann_json) to <name>_main.
# Neither may ever link KiCad's schematic half (perfboard_kicad_sch): the two halves never meet in one program, and
# configuring stops if one does (ADR-0030, cmake/PerfboardKicadHalves.cmake checks every target of our build).
function( perfboard_add_kicad_program name )
    get_directory_property( folderIncludes INCLUDE_DIRECTORIES )
    get_directory_property( folderDefines COMPILE_DEFINITIONS )
    if( folderIncludes OR folderDefines )
        message( FATAL_ERROR "perfboard_add_kicad_program(${name}): this folder "
            "(${CMAKE_CURRENT_SOURCE_DIR}) still has KiCad's include folders or defines, "
            "which would reach the program's code. "
            "Add this line near the top of its CMakeLists.txt:\n"
            "  set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES \"\" COMPILE_DEFINITIONS \"\" )" )
    endif()

    add_library( ${name}_main OBJECT ${ARGN} )
    set_target_properties( ${name}_main PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )
    perfboard_set_warnings( ${name}_main )
    target_link_libraries( ${name}_main PRIVATE perfboard_kicad )

    add_executable( ${name} $<TARGET_OBJECTS:${name}_main> )
    perfboard_link_kicad( ${name} )
endfunction()

# Links a program with perfboard_kicad and KiCad. Called by perfboard_add_kicad_program(); don't
# call it on a target that compiles its own sources (they would see KiCad's include folders).
#
# The KiCad link set goes directly on the program: only then does CMake keep KiCad's order, and
# only a direct link adds pcbnew_kiface_objects' files (see the top of this file).
#
# It also makes the program depend on perfboard_kicad_schemas (below), which puts KiCad's API
# schema where KiCad looks for it at start-up.
function( perfboard_link_kicad target )
    get_property( sources TARGET ${target} PROPERTY SOURCES )
    foreach( source IN LISTS sources )
        if( NOT source MATCHES "^\\$<TARGET_OBJECTS:" )
            message( FATAL_ERROR "perfboard_link_kicad(${target}): the program compiles '${source}' "
                "itself, so that file would see KiCad's headers. Use perfboard_add_kicad_program()." )
        endif()
    endforeach()

    get_property( linkSet GLOBAL PROPERTY PERFBOARD_KICAD_LINK_SET )
    target_link_libraries( ${target} PRIVATE perfboard_kicad ${linkSet} )

    add_dependencies( ${target} perfboard_kicad_schemas )
endfunction()
