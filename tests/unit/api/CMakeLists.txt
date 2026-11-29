# Unit tests for the API code (perfboard_api, perfboard_api_proto). Link no KiCad: if they ever pulled KiCad
# in, this program should fail to link (KiCad needs perfboard_add_kicad_program). Checked with
# `ldd build/Release/bin/perfboard-api-test` in M3-T3/T4: only libprotobuf (and gRPC) beyond the system.

perfboard_add_unit_test( perfboard-api-test perfboard.api AiViewsTest.cpp AnalyzeMappingTest.cpp BoardThreadTest.cpp CalcMappingTest.cpp
    ClosestNamesTest.cpp DrcMappingTest.cpp EngineFactsTest.cpp LastResortStopTest.cpp OpenFactsMappingTest.cpp PlacementMappingTest.cpp ProtoTest.cpp
    ProtoMappingTest.cpp RenderMappingTest.cpp RootPathsTest.cpp RouteMappingTest.cpp SchematicMappingTest.cpp SocketClaimTest.cpp
    UnbuiltRpcsTest.cpp )
target_link_libraries( perfboard-api-test PRIVATE perfboard_api perfboard_test_generic_call
    perfboard_test_calc_examples )
# M8b-T8: SchematicMappingTest makes the worker's JSON forms with the worker's own KiCad-free writers.
target_link_libraries( perfboard-api-test PRIVATE perfboard_schematic )
# The request files both JSON readers must agree on (M3-T4).
target_compile_definitions( perfboard-api-test PRIVATE
    PERFBOARD_REQUESTS_DIR="${PERFBOARD_ROOT}/tests/integration/requests" )
