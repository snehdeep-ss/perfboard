# Integration tests for perfboard_kicad: real boards, loaded through KiCad.

# LONG: the 20 route/undo cycles on multichannel (D1 exit check 12), and One-Air-Max's cases of the routing undo/redo
# round trip and of the bad-record check (multichannel's cases stay in every run), run with smoke, not in every test
# run (B197, B208). The same for M7-T3's plain-data import: its 20 cycles and One-Air-Max's round trip; and M7-T7's
# routing facts on the two stress boards (Jetson's take about 5 s) and Jetson's rules check; M7b-T7's walls on the
# stress boards, and its edge probe of every wall (minutes).
set( kicad_long
    BoardEditorRoutingHeap.*
    Route/BoardEditorRoutingTest.ImportUndoAndRedoRoundTrip/OneAirMax
    Route/BoardEditorRoutingTest.BadRecordsChangeNothing/OneAirMax
    ImportTracksHeap.*
    Boards/ImportTracksTest.OwnCopperRoundTripUndoAndRedo/OneAirMax
    DetailRouterRepeat.*
    DetailRouterLimits.*
    DetailRouterShove.*
    Corpus/RoutingReaderTest.*/jetsonagxthorbaseboard
    Corpus/RoutingReaderTest.*/vmewren
    Corpus/RoutingWallsTest.*/jetsonagxthorbaseboard
    Corpus/RoutingWallsTest.*/vmewren
    Corpus/WallEdgesTest.*
    RoutingReaderRules.* )
string( JOIN ":" kicad_long ${kicad_long} )
perfboard_add_integration_test( perfboard-kicad-integration-test perfboard.integration.kicad
    LONG ${kicad_long}
    BoardEditorTest.cpp
    BoardEditorRoutingTest.cpp
    BoardEditorRefillTest.cpp
    CopperReaderTest.cpp
    ImportTracksTest.cpp
    RestoreNetsTest.cpp
    DetailRouterKit.cpp
    DetailRouterTest.cpp
    SpecctraRouterTest.cpp
    BoardRendererTest.cpp
    ChildProcessTest.cpp
    DsnBoardTest.cpp
    DsnTextTest.cpp
    BoardLoadTest.cpp
    DrcItemsTest.cpp
    LibraryChecksTest.cpp
    BoardWriterTest.cpp
    BoardDowngradeTest.cpp
    KicadFactsTest.cpp
    ModelBuilderTest.cpp
    RoutingReaderTest.cpp
    RoutingWallsTest.cpp
    DetailRouterLoadTest.cpp
    LoomCrossCheckTest.cpp
    LoomCrossCheckTraceTest.cpp
    WallEdgesTest.cpp
    LayerLimitsTest.cpp
    ThermalJoinsTest.cpp
    WirelengthCheckTest.cpp
    ZoneTwinsTest.cpp
    OpenFactsTest.cpp
    PlacementBlindCopperTest.cpp
    PlacedCopperCheckTest.cpp
    PlacementWhyBoardsTest.cpp
)
# M7-T4's drawing test builds its connections with solvers::NetTrees (the kicad library itself may not use solvers).
target_link_libraries( perfboard-kicad-integration-test_main PRIVATE perfboard_solvers )
target_link_libraries( perfboard-kicad-integration-test PRIVATE perfboard_solvers )
