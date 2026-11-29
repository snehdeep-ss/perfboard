# Test support shared by the unit and the end-to-end tests. No KiCad.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

# GenericCall: call any RPC of the engine service by name (M4-T12).
add_library( perfboard_test_generic_call STATIC GenericCall.cpp )
target_include_directories( perfboard_test_generic_call PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} )
target_link_libraries( perfboard_test_generic_call PUBLIC perfboard_api )
perfboard_set_warnings( perfboard_test_generic_call )
# GCC 13 reports "potential null pointer dereference" inside gRPC's own async call code (call_op_set.h) once it
# is inlined into our function. gRPC's code is fine, so the warning is off for this one file.
set_source_files_properties( GenericCall.cpp PROPERTIES COMPILE_OPTIONS -Wno-null-dereference )

# CalcExamples: the calculators' worked examples as Calculate requests, with the numbers their sources print
# (SK-T7), for the mapping's unit test and the end-to-end test.
add_library( perfboard_test_calc_examples STATIC CalcExamples.cpp )
target_include_directories( perfboard_test_calc_examples PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} )
target_link_libraries( perfboard_test_calc_examples PUBLIC perfboard_api_proto PRIVATE nlohmann_json )
target_include_directories( perfboard_test_calc_examples SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
target_compile_definitions( perfboard_test_calc_examples PRIVATE
    PERFBOARD_CALC_EXAMPLES_DIR="${PERFBOARD_ROOT}/tests/integration/requests/calc" )
perfboard_set_warnings( perfboard_test_calc_examples )
