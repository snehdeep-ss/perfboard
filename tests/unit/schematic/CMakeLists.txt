# Unit tests for perfboard_schematic (M8b-T2; the planner: M8b-T5; the drawing: M8b-T6; the journal: M8b-T7).
# They link perfboard_schematic and perfboard_core only: if the library ever called KiCad code, this program would
# fail to link. data/ holds netlists and symbols KiCad wrote (data/README.md).

# DesignScoreTest (M8b2-T3) is the KiCad-free runner of the readability score: long (scripts/sch-readability.sh
# layout runs it on the reference designs).
perfboard_add_unit_test( perfboard-schematic-test perfboard.schematic LONG "DesignScoreTest.*:StepDrawingPropertyTest.Long*:StepRefusalSortTest.Long*"
    BoxOverlapsTest.cpp DesignScoreTest.cpp DrawnGeometryTest.cpp DesignTest.cpp DigestTest.cpp
    ErcReportTest.cpp KicadNetlistTest.cpp NetlistCompareTest.cpp PartRolesTest.cpp PipeProtocolTest.cpp
    PowerNetsTest.cpp
    ReadabilityJudgeTest.cpp ReadabilityTest.cpp ReadabilityWiresTest.cpp SchematicDrawingTest.cpp
    RelayoutTest.cpp ScoredSheetFromLayoutTest.cpp SheetViewTest.cpp SchematicJournalLayoutTest.cpp
    SchematicJournalTest.cpp SchematicLayoutTest.cpp SchematicOpRulesTest.cpp SchematicPlannerTest.cpp
    SchematicShownFieldsTest.cpp SchematicUnnamedNetTest.cpp
    SExpressionTest.cpp StepDrawingPropertyTest.cpp StepDrawingTest.cpp StepLabelPlacesTest.cpp StepLabelRoomTest.cpp StepLabelTeeTest.cpp StepPartSideTest.cpp StepPowerRoomSearchTest.cpp StepPowerRoomTest.cpp StepRefusalSortTest.cpp SymbolTextTest.cpp TidyFaultsTest.cpp TidyFieldRowTest.cpp TidyFullBlockTest.cpp TidyLayoutTest.cpp TidyPlacementTest.cpp
    TidyPageSizeTest.cpp TidyShownFieldsTest.cpp TidyWiringTest.cpp TidyWiringLabelsTest.cpp
    TidyWiringPutBackTest.cpp
    TransactionJsonTest.cpp
    ValidateTest.cpp
    LayoutJoins.cpp LayoutJoinsTest.cpp RouterPages.cpp WireRouterLimitsTest.cpp WireRouterPropertyTest.cpp WireRouterRulesTest.cpp WireRouterTest.cpp
    WireTreeTest.cpp WiringChecksTest.cpp )
target_link_libraries( perfboard-schematic-test PRIVATE perfboard_schematic )
target_compile_definitions( perfboard-schematic-test PRIVATE
    PERFBOARD_SCHEMATIC_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    PERFBOARD_BEACON_LIKE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../schematics/beacon-like" )
