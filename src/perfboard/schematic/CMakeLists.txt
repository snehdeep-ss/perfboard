# perfboard_schematic (M8b-T2, ADR-0030): the intended schematic as our own types, its canonical netlist, the compare
# that proves a drawing, a digest, a reader for the netlist KiCad writes, the op planner with its symbol reader
# (M8b-T5), part 1's plain drawing as geometry (M8b-T6), KiCad's ERC findings as plain data (M8b-T4), the
# JSON-lines form of transactions and their reports (M8b-T6), and the schematic journal with its replay plan and
# step check (M8b-T7). It links perfboard_core only (and the header-only JSON library): no KiCad, no board, no
# files, no network (docs/STRUCTURE.md).

# Start with no include paths or defines: this folder sits inside KiCad's build, which would otherwise hand
# us its own, and this library must not see KiCad's headers.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_library( perfboard_schematic STATIC
    BoxOverlaps.cpp
    Design.cpp
    Digest.cpp
    DrawnGeometry.cpp
    EngineSymbols.cpp
    ErcJson.cpp
    ErcReport.cpp
    KicadNetlist.cpp
    LayoutText.cpp
    LayoutTextWords.cpp
    Netlist.cpp
    NetlistCompare.cpp
    PartHomes.cpp
    PartRoles.cpp
    PinType.cpp
    PipeProtocol.cpp
    PowerNets.cpp
    Readability.cpp
    ReadabilityJudge.cpp
    ReadabilityReport.cpp
    ReadabilityWires.cpp
    RoutingGrid.cpp
    SchematicDrawing.cpp
    SchematicFieldRules.cpp
    SchematicGeometry.cpp
    SchematicJournal.cpp
    SchematicJournalRead.cpp
    SchematicJournalReadValues.cpp
    SchematicJournalWrite.cpp
    SchematicLayout.cpp
    SchematicNetRules.cpp
    SchematicPartRules.cpp
    SchematicPlanner.cpp
    SchematicPlanState.cpp
    SchematicRelayout.cpp
    ScoredSheetFromLayout.cpp
    SExpression.cpp
    SheetView.cpp
    SymbolShapes.cpp
    SymbolText.cpp
    TidyBlockOrder.cpp
    TidyBlocks.cpp
    TidyCanvas.cpp
    TidyChecks.cpp
    TidyItems.cpp
    TidyLayout.cpp
    TidyPage.cpp
    TidyParts.cpp
    TidyPower.cpp
    TidyRailRows.cpp
    TidyShapes.cpp
    TidyStepCanvas.cpp
    TidyStepChanges.cpp
    TidyStepLanes.cpp
    TidyStepLive.cpp
    TidyStepNets.cpp
    TidyStepOut.cpp
    TidyStepPlace.cpp
    TidyStepPower.cpp
    TidyStepPowerRoom.cpp
    TidyStepRemade.cpp
    TidyStepRetext.cpp
    TidyStepRoom.cpp
    TidyStepSearch.cpp
    TidyStepSide.cpp
    TidyStepSpots.cpp
    TidyStepTee.cpp
    TidySmallParts.cpp
    TidyUnit.cpp
    TidyWiring.cpp
    TidyWiringLabels.cpp
    TidyWiringNets.cpp
    TransactionJson.cpp
    TransactionReportJson.cpp
    Validate.cpp
    WireRouter.cpp
    WireRouterOwnMap.cpp
    WireRouterSearch.cpp
    WireTree.cpp
    WiringChecks.cpp
    WiringChecksNet.cpp
    WiringChecksRooms.cpp
)
target_link_libraries( perfboard_schematic PUBLIC perfboard_core )
# nlohmann/json (KiCad's bundled, header-only copy) for the worker's ERC JSON (ErcJson.cpp, M8b-T4), its
# transactions (TransactionJson.cpp and TransactionReportJson.cpp, M8b-T6) and the journal's lines (SchematicJournalWrite.cpp, SchematicJournalRead.cpp and
# SchematicJournalReadValues.cpp, M8b-T7): PRIVATE
# (no public header exposes it) and SYSTEM (its warnings don't hit our -Werror), as in perfboard_kernel.
target_link_libraries( perfboard_schematic PRIVATE nlohmann_json )
target_include_directories( perfboard_schematic SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
target_compile_features( perfboard_schematic PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_schematic )
