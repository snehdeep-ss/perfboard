# Unit tests for perfboard_analysis (D1-T9). They link perfboard_analysis, perfboard_model, perfboard_calc (M5-T17)
# and perfboard_core only: if the analysis ever called KiCad code, this program would fail to link.

perfboard_add_unit_test( perfboard-analysis-test perfboard.analysis AnalysisScopeTest.cpp CapacitorValueTest.cpp DecouplingTest.cpp
    EstimatedOverlapsTest.cpp EstimateWordsTest.cpp NetRolesTest.cpp PowerLoopsTest.cpp ReturnPathTest.cpp TooThinTest.cpp )
target_link_libraries( perfboard-analysis-test PRIVATE perfboard_analysis )
