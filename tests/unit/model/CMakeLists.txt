# Unit tests for perfboard_model (M4-T4). They link perfboard_model and perfboard_core only: if the model ever
# called KiCad code, this program would fail to link.

perfboard_add_unit_test( perfboard-model-test perfboard.model BoardTest.cpp CopperTest.cpp GridPadsTest.cpp OverlapTest.cpp PoseTest.cpp PoursTest.cpp RegionsTest.cpp
    RoutingTest.cpp RoutingWallsTest.cpp ScoreEdgesTest.cpp ScoreGapsTest.cpp ScorePairsTest.cpp ScorePropertyTest.cpp ScoreTest.cpp
    ScoreBoxesTest.cpp ScoreExplainTest.cpp WirelengthTest.cpp )
target_link_libraries( perfboard-model-test PRIVATE perfboard_model )
