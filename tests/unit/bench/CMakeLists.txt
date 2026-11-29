# Unit tests for the benchmark statistics (bench/).

perfboard_add_unit_test( perfboard-bench-test perfboard.bench TimingStatsTest.cpp )
target_link_libraries( perfboard-bench-test PRIVATE perfboard_bench )
