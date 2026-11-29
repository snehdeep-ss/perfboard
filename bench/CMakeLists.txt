# Latency benchmarks (docs/STRUCTURE.md). Run them with scripts/bench.sh.

# Start with no include paths or defines: this folder sits inside KiCad's build, which would
# otherwise hand us its own. Only perfboard-bench's program target sees KiCad (for linking).
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

# perfboard_bench: the timing statistics. No KiCad, so it is unit-tested on its own.
add_library( perfboard_bench STATIC TimingStats.cpp )
target_include_directories( perfboard_bench PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} )
target_link_libraries( perfboard_bench PUBLIC perfboard_core )
perfboard_set_warnings( perfboard_bench )

# perfboard-bench: the benchmark program (see BenchMain.cpp).
perfboard_add_kicad_program( perfboard-bench BenchMain.cpp BenchOptions.cpp BenchReports.cpp EditBench.cpp
    GlobalRouteBench.cpp ModelBench.cpp RenderBench.cpp RequestMaker.cpp SearchBench.cpp )
target_link_libraries( perfboard-bench_main PRIVATE perfboard_bench perfboard_solvers nlohmann_json )
# The edit timings and the soak go through the kernel's Session (EditBench.hpp).
perfboard_use_kernel_session( perfboard-bench )
# The build type goes into every report: a number from a Debug build means nothing.
target_compile_definitions( perfboard-bench_main PRIVATE PERFBOARD_BUILD_TYPE="${CMAKE_BUILD_TYPE}" )
target_include_directories( perfboard-bench_main SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
# The program is built from perfboard-bench_main's objects, so it links their libraries itself.
target_link_libraries( perfboard-bench PRIVATE perfboard_bench perfboard_solvers )

# perfboard-api-bench: the same edits over gRPC, against `perfboard-engine serve` (M3-T11, ApiBench.cpp).
# A client only: no KiCad (the generated API code, gRPC, nlohmann/json and the stats library).
add_executable( perfboard-api-bench ApiBench.cpp )
perfboard_set_warnings( perfboard-api-bench )
target_link_libraries( perfboard-api-bench PRIVATE perfboard_api perfboard_bench nlohmann_json )
target_include_directories( perfboard-api-bench SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )

# perfboard-scoped-drc-check (M5-T7b, ScopedDrcCheck.cpp): the scoped DRC judged by the full DRC, and timed;
# run with scripts/scoped-drc-check.sh. It judges with the kernel tests' oracle (tests/integration/kernel:
# ScopedDrcOracle, ScopedDrcJudge), one code for both.
perfboard_add_kicad_program( perfboard-scoped-drc-check ScopedDrcCheck.cpp ScopedDrcCheckOptions.cpp
    ScopedDrcTally.cpp ScopedDrcExtraPasses.cpp ScopedDrcJudgedPass.cpp ScopedDrcRecorded.cpp
    ${PERFBOARD_ROOT}/tests/integration/kernel/HostileEdits.cpp
    ${PERFBOARD_ROOT}/tests/integration/kernel/KeptFindingsJudge.cpp
    ${PERFBOARD_ROOT}/tests/integration/kernel/ScopedDrcJudge.cpp
    ${PERFBOARD_ROOT}/tests/integration/kernel/ScopedDrcOracle.cpp )
perfboard_use_kernel_session( perfboard-scoped-drc-check )
target_include_directories( perfboard-scoped-drc-check_main PRIVATE ${PERFBOARD_ROOT}/tests/integration/kernel )
target_link_libraries( perfboard-scoped-drc-check_main PRIVATE perfboard_bench nlohmann_json )
target_include_directories( perfboard-scoped-drc-check_main SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
target_link_libraries( perfboard-scoped-drc-check PRIVATE perfboard_bench )
