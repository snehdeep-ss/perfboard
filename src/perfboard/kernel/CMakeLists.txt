# perfboard_kernel: sessions, transactions, journal (docs/STRUCTURE.md). No KiCad headers here.
#
# May use: perfboard_core, perfboard_model (our board model, no KiCad), perfboard_solvers (the placement
# search on the model, D1-T7), perfboard_analysis (a job's decoupling pairs, D1-T10), and the plain public headers of
# perfboard_kicad (e.g. BoardEditor.hpp's structs, which include no KiCad header). perfboard_kernel does NOT link perfboard_kicad: it and its
# unit tests build and link without KiCad. The Session, which calls perfboard_kicad, is the separate
# target perfboard_kernel_session below (see README.md).

# Start with no include paths or defines: this folder sits inside KiCad's build, which would
# otherwise hand us its own, and the kernel must not see KiCad's headers.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_library( perfboard_kernel STATIC
    Analysis.cpp
    FindingSet.cpp
    Journal.cpp
    JournalJson.cpp
    JsonChecks.cpp
    JsonCodec.cpp
    JsonOps.cpp
    JsonPlacement.cpp
    JsonRoute.cpp
    LoomPourCopper.cpp
    LoomTrace.cpp
    LoomTracePours.cpp
    ModelPlacement.cpp
    PictureMarks.cpp
    PlacementCopper.cpp
    PlacementReport.cpp
    PlacementRequest.cpp
    PlacementScore.cpp
    SchematicWorker.cpp
    TransactionPlanner.cpp
    WorkerProcess.cpp
)
# perfboard_core makes src/ public, which is also where the kicad headers above are found.
target_link_libraries( perfboard_kernel PUBLIC perfboard_core perfboard_model perfboard_solvers perfboard_analysis )
# nlohmann/json (KiCad's bundled, header-only copy) for the JSON codec: PRIVATE (no public kernel header
# exposes it) and SYSTEM (its warnings don't hit our -Werror). Linked for its define (JSON_HAS_FILESYSTEM=0).
target_link_libraries( perfboard_kernel PRIVATE nlohmann_json )
target_include_directories( perfboard_kernel SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
target_compile_features( perfboard_kernel PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_kernel )

# The KiCad-free build (cmake/kicad-free/, BACKLOG B144) has no perfboard_kicad: then only perfboard_kernel.
if( TARGET perfboard_kicad )
    # perfboard_kernel_session: the Session (M2-T9), which calls perfboard_kicad (BoardLoader, BoardEditor).
    # Its own OBJECT target, so perfboard_kernel and its unit tests stay KiCad-free. It still includes no
    # KiCad header (this folder can't see them); linking perfboard_kicad here only gives it kicad's public
    # headers. A program that uses it calls perfboard_use_kernel_session() below.
    add_library( perfboard_kernel_session OBJECT RequestRunner.cpp Session.cpp SessionAnalyze.cpp SessionPictures.cpp SessionPlacement.cpp SessionLoom.cpp
        SessionScopedDrc.cpp LoomDraw.cpp LoomFallback.cpp LoomLook.cpp LoomPasses.cpp LoomPour.cpp LoomPourCheck.cpp LoomThermal.cpp LoomTracks.cpp LoomPlan.cpp SessionRouting.cpp )
    target_link_libraries( perfboard_kernel_session PUBLIC perfboard_kernel PRIVATE perfboard_kicad )
    perfboard_set_warnings( perfboard_kernel_session )
endif()

# perfboard_use_kernel_session( <program> ): for a program made with perfboard_add_kicad_program()
# (or perfboard_add_integration_test()): compiles against the session and links its objects.
function( perfboard_use_kernel_session program )
    target_link_libraries( ${program}_main PRIVATE perfboard_kernel_session )
    target_sources( ${program} PRIVATE $<TARGET_OBJECTS:perfboard_kernel_session> )
    target_link_libraries( ${program} PRIVATE perfboard_kernel )
endfunction()
