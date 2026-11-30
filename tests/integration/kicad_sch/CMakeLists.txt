# Integration tests for perfboard_kicad_sch (M8b-T3): KiCad's demo schematics loaded, read, checked (ERC, M8b-T4)
# and saved through KiCad's schematic half, on copies in a temporary folder; (M8b-T6) transactions drawn, committed
# and proved on new projects, the proof's planted mistakes (exit check 6) and the beacon-like design
# (tests/schematics/beacon-like/); (M8b-T7) the session's journal, undo by replay and replay in a second process
# (exit checks 4 and 5); (M8b2-T6b) the readable drawing put into KiCad, its guards and the compare with the
# layout (TidyDrawingTest, TidyGuardsTest); (M8b3-T6) a saved copy for an older KiCad (SchematicDowngradeTest).
# Some run the worker program, perfboard-schematic, as a second process. The long ones
# (`UndoReplayTest.Long*`: exit check 5 at its full size, and exit check 7's undo time; `TidyDrawingTest.Long*`:
# every reference design, M8b2-T6b; `RelayoutCureTest.Long*`: M8b2-T8's measuring mode at full size) are labelled
# `long`. (M8b2-T8) the re-layout op in the session (SessionRelayoutTest) and its measuring mode (RelayoutCureTest).
#
# Not perfboard_add_integration_test() (../CMakeLists.txt): that one links the board half and its main starts the
# board's program. This program is made with perfboard_add_kicad_sch_program(), its own main starts the schematic
# worker's program (SchematicTestMain.cpp), and the two halves never meet (ADR-0030). Each test case becomes its own
# CTest test named perfboard.integration.kicad_sch.<Suite>.<Case>.

set( program perfboard-kicad-sch-integration-test )
perfboard_add_kicad_sch_program( ${program}
    SchematicTestMain.cpp
    BeaconLikeTest.cpp
    DemoProject.cpp
    DrawingSupport.cpp
    SchematicDowngradeTest.cpp
    SchematicErcTest.cpp
    SchematicLoaderTest.cpp
    SchematicNetlistTest.cpp
    SchematicSaverTest.cpp
    SchematicSheetsTest.cpp
    EmptyProjectTest.cpp
    ProofCatchesMistakesTest.cpp
    RelayoutCureTest.cpp
    SessionRelayoutTest.cpp
    SchematicSessionTest.cpp
    SheetPageTest.cpp
    ShownFieldsTest.cpp
    TidyDrawingSupport.cpp
    TidyDrawingTest.cpp
    TidyGuardsTest.cpp
    TransactionRunnerTest.cpp
    UndoReplayTest.cpp
    UndoTest.cpp
)
target_compile_definitions( ${program}_main PRIVATE PERFBOARD_REPO_ROOT="${PERFBOARD_ROOT}"
    PERFBOARD_SCHEMATIC_PROGRAM="$<TARGET_FILE:perfboard-schematic>" )
target_link_libraries( ${program}_main PRIVATE GTest::gtest )
target_link_libraries( ${program} PRIVATE GTest::gtest )
perfboard_discover_tests( ${program} perfboard.integration.kicad_sch "UndoReplayTest.Long*:TidyDrawingTest.Long*:RelayoutCureTest.Long*"
    NO_PRETTY_VALUES )
add_dependencies( ${program} perfboard-schematic )
add_dependencies( perfboard-tests ${program} )
