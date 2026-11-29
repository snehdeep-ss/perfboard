# Unit tests for perfboard_solvers (D1-T6). They link perfboard_solvers, perfboard_model and perfboard_core only:
# if the search ever called KiCad code, this program would fail to link.

perfboard_add_unit_test( perfboard-solvers-test perfboard.solvers AllocationCounter.cpp AnnealerTest.cpp
    CopperTouchTest.cpp EdgeRulesTest.cpp FixedPartsTest.cpp GlobalPlanTest.cpp GlobalRouterTest.cpp LegaliserTest.cpp NetTreesTest.cpp PadAccessTest.cpp
    PathSearchTest.cpp PathSearchWallsTest.cpp PlaceMemoryTest.cpp PourJoinsTest.cpp WallShapesTest.cpp
    PlacementSearchTest.cpp PlacementWhyTest.cpp RandomTest.cpp RouteCopperTest.cpp RouteJoinAnywhereTest.cpp RoutePassesLayAgainTest.cpp RoutePassesRepairTest.cpp RoutePassesTest.cpp RoutePiecesTest.cpp StartsTest.cpp ViaSitesTest.cpp WaypointsTest.cpp )
target_link_libraries( perfboard-solvers-test PRIVATE perfboard_solvers )
