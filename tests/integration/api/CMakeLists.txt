# End-to-end tests (perfboard.e2e.*, M3-T5): a gRPC client with NO KiCad (only the generated code and
# perfboard_api) starts `perfboard-engine serve` in a temporary folder and talks to it over a Unix socket.
# One CTest test per GoogleTest suite (Sessions, Drc, Views, Render, JournalLimit, Root, Shutdown, Soak, Unbuilt,
# Placement, PlacementStop, Route, HarnessAsks, ExportLimit, DrcReload, Calculate, ScopedDrcApi: M5-T8b, SchematicApi:
# M8b-T8, SchematicLayoutApi: M8b2-T8, AnalyzeApi and AnalyzeHello: M5-T18, DrcItemsApi: B723, NetNamesApi: B848), so
# each suite starts one engine (KiCad starts once per suite, not once per case).

add_executable( perfboard-e2e-test AnalyzeApiTest.cpp AnalyzeCalls.cpp AnalyzeHelloTest.cpp CalculateTest.cpp DrcItemsApiTest.cpp EngineProcess.cpp HarnessAsksTest.cpp NetNamesApiTest.cpp PlacementTest.cpp RouteTest.cpp
    SchematicApiTest.cpp SchematicLayoutApiTest.cpp ScopedDrcApiTest.cpp SessionsTest.cpp UnbuiltTest.cpp )
perfboard_set_warnings( perfboard-e2e-test )
target_link_libraries( perfboard-e2e-test PRIVATE perfboard_api perfboard_test_generic_call perfboard_test_calc_examples
    nlohmann_json GTest::gtest_main )
target_include_directories( perfboard-e2e-test SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
target_compile_definitions( perfboard-e2e-test PRIVATE
    PERFBOARD_ENGINE_BIN="$<TARGET_FILE:perfboard-engine>" PERFBOARD_REPO_ROOT="${PERFBOARD_ROOT}"
    PERFBOARD_VERSION_LABEL="${PERFBOARD_VERSION}" PERFBOARD_SOURCE_ADDRESS_TEXT="${PERFBOARD_SOURCE_ADDRESS}" )
add_dependencies( perfboard-e2e-test perfboard-engine ) # the tests start the engine program
# M8b-T8: SchematicApi's engine starts the schematic worker, which must sit beside it in bin/.
add_dependencies( perfboard-e2e-test perfboard-schematic )
add_dependencies( perfboard-tests perfboard-e2e-test )

foreach( suite Sessions Drc Views Render JournalLimit Root Shutdown Soak Unbuilt Placement PlacementStop Route HarnessAsks
    ExportLimit DrcReload Calculate ScopedDrcApi SchematicApi SchematicLayoutApi AnalyzeApi AnalyzeHello DrcItemsApi NetNamesApi )
    add_test( NAME perfboard.e2e.${suite} COMMAND perfboard-e2e-test --gtest_filter=${suite}Test.* )
    # A hanging engine must fail the run, not hang it (EngineProcess::Stop also gives up after 10 s).
    set_tests_properties( perfboard.e2e.${suite} PROPERTIES TIMEOUT 180 )
endforeach()
# The slowest suites, DrcReload, Render and Soak (100 open/close cycles on cm5 since B800), run with smoke, not in every
# test run: the label `long` (scripts/test.sh --long, BACKLOG B197, B208).
set_tests_properties( perfboard.e2e.DrcReload perfboard.e2e.Render perfboard.e2e.Soak PROPERTIES LABELS long )
