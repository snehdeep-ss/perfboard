# Unit tests for perfboard_kernel. They link perfboard_kernel and what it links (core, model, solvers), never
# KiCad: if the kernel ever called KiCad code, this program would fail to link (M2-T7 done-when).

# LONG: the 10,000-step journal property test runs with smoke, not in every test run (B197).
perfboard_add_unit_test( perfboard-kernel-test perfboard.kernel LONG JournalPropertyTest.*
    AnalysisTest.cpp
    FindingSetTest.cpp
    JournalTest.cpp
    JsonCodecTest.cpp
    JsonRouteTest.cpp
    LoomPourCopperTest.cpp
    LoomTraceTest.cpp
    ModelPlacementTest.cpp
    PictureMarksTest.cpp
    PlacementCopperTest.cpp
    PlacementRequestTest.cpp
    PlacementScoreTest.cpp
    SchematicWorkerTest.cpp
    TransactionPlannerTest.cpp
    WorkerProcessTest.cpp
)
target_link_libraries( perfboard-kernel-test PRIVATE perfboard_kernel )
