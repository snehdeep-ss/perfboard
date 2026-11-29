# Unit tests for perfboard_calc (SK-T4 to SK-T6). They link perfboard_calc and perfboard_core only: if a calculator ever
# called KiCad code, this program would fail to link. A worked example's test is named after its source.

perfboard_add_unit_test( perfboard-calc-test perfboard.calc AverageCurrentTest.cpp BatteryLifeTest.cpp
    CalcReportTest.cpp CrystalLoadTest.cpp InputChecksTest.cpp PowerBudgetTest.cpp RegulatorHeatTest.cpp
    TrackWidthTest.cpp )
target_link_libraries( perfboard-calc-test PRIVATE perfboard_calc )
