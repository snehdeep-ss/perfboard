# Integration tests for the kernel's Session: real boards, through KiCad.

# LONG: cm5's case of undo back to the board as loaded (about 31 s; One-Air-Max's and multichannel's stay in every
# run) and Loom on One-Air-Max (about 80 s, M7-T12) run with smoke, not in every test run (B208). Also M7b-T10b's
# starved pads after Loom's route of multichannel, and M7b-T11's keep on multichannel. M5-T7a's scoped
# DRC on multichannel against 10 full DRCs (3.7 s on the build machine; the plan's limit is 3 s, B223), and M5-T7b's
# board-edge case on tinytapeout (four full DRCs of a big board), and M5-T11's net tie on tinytapeout. M5-T8b's estimated overlaps on 13 boards (Jetson's load).
# M5-T10's 20 refill cycles on four boards with their replays (exit check 12; about a minute a big board).
# L1-F1's cleared route on multichannel-unrouted, its undo and its replay (about 8 s; the kicad test RestoreNetsTest
# pins the rule in every run).
# L1-F2's undo memory: a refill's bytes against the heap on four boards (Jetson's load), refills on One-Air-Max up to
# the default limit (about 185 refills), and a normal session on One-Air-Max with its route.
perfboard_add_integration_test( perfboard-kernel-integration-test perfboard.integration.kernel
    LONG Corpus/SessionTest.UndoToZeroRestoresLoadFingerprint/CM5MINIMA3:SessionLoomLong.*:LoomThermalLong.*:LoomKeepLong.*:ScopedDrcTest.MultichannelEqualsTheFullDrcAboutEachEdit:ScopedDrcTest.MovingABoardEdgeLeavesTheOutlineTypesNotChecked:ScopedDrcTest.ANetTieMovedBeforeAnyFullDrcIsNoShort:ScopedDrcScopeLong.*:Boards/SessionRefillCycles.*:ClearedRouteReplayTest.*:Boards/UndoMemoryLong.*:UndoMemoryLimitLong.*
    ClearedRouteReplayTest.cpp
    CourtyardOnPurposeTest.cpp
    DecouplingScoreTest.cpp
    EditFindingsTest.cpp
    HostileEdits.cpp
    LoomFallbackTest.cpp
    LoomKeepTest.cpp
    LoomPourCheckTest.cpp
    LoomPourTest.cpp
    LoomThermalJoinsTest.cpp
    LoomThermalTest.cpp
    LoomTraceLinesTest.cpp
    ModelPlacementTest.cpp
    OptimizePlacementTest.cpp
    PlacementCopperSessionTest.cpp
    KeptFindingsJudge.cpp
    KeptFindingsJudgeTest.cpp
    ScopedDrcJudge.cpp
    ScopedDrcOracle.cpp
    ScopedDrcOracleTest.cpp
    ScopedDrcRulesTest.cpp
    ScopedDrcScopeTest.cpp
    ScopedDrcTest.cpp
    SessionAnalyzeTest.cpp
    SessionCopperTest.cpp
    SessionDrcExclusionsTest.cpp
    SessionDrcReplayTest.cpp
    SessionExportTest.cpp
    SessionFingerprintIdTest.cpp
    SessionRefillTest.cpp
    SessionRouteTest.cpp
    SessionSharedIdsTest.cpp
    SessionTest.cpp
    SessionUndoMemoryTest.cpp
)
perfboard_use_kernel_session( perfboard-kernel-integration-test )
