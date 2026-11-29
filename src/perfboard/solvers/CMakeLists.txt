# perfboard_solvers: the placement search (D1-T6; later global routing and fan-out, M6+). It works only on our
# board model: it links perfboard_model and perfboard_core, no KiCad, no files, no network (docs/STRUCTURE.md).

# Start with no include paths or defines: this folder sits inside KiCad's build, which would otherwise hand
# us its own, and the solvers must not see KiCad's headers.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_library( perfboard_solvers STATIC
    Annealer.cpp
    CopperPlaces.cpp
    CopperTouch.cpp
    EdgeRules.cpp
    FixedParts.cpp
    GlobalRouter.cpp
    GlobalRouterPlan.cpp
    Legaliser.cpp
    NetTrees.cpp
    PadAccess.cpp
    PathSearch.cpp
    PlaceMemory.cpp
    PlacementJob.cpp
    PlacementSearch.cpp
    PlacementWhy.cpp
    PourJoins.cpp
    PourJoinsWalled.cpp
    PourStubs.cpp
    Random.cpp
    RouteCopper.cpp
    RouteCopperChain.cpp
    RouteGrid.cpp
    RoutePasses.cpp
    RoutePassesChecks.cpp
    RoutePassesCleanUp.cpp
    RoutePassesLayAgain.cpp
    RoutePassesRepair.cpp
    RoutePieces.cpp
    SearchControl.cpp
    Starts.cpp
    ViaSites.cpp
    WallDistance.cpp
    WallShapes.cpp
    Waypoints.cpp
)
target_link_libraries( perfboard_solvers PUBLIC perfboard_model perfboard_core )
target_compile_features( perfboard_solvers PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_solvers )
