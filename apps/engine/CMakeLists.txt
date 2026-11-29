# perfboard-engine: the engine program. Wiring and argument parsing only; the work is done
# in the libraries under src/perfboard/ (docs/STRUCTURE.md).
#
# perfboard_add_kicad_program() compiles Main.cpp in perfboard-engine_main, which can't see
# KiCad's headers, and links the program with KiCad (src/perfboard/kicad/CMakeLists.txt).

# Start with no include paths or defines from KiCad's build: CMake would add this folder's on top
# of the program's own. (perfboard_add_kicad_program checks that this was done.)
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

perfboard_add_kicad_program( perfboard-engine Main.cpp Hello.cpp HelloReturnPath.cpp HelloTooThin.cpp
    BuildStamp.cpp )

# nlohmann/json (KiCad's bundled copy) formats the command-line output. SYSTEM, so its warnings
# don't hit our -Werror; linked for its define (JSON_HAS_FILESYSTEM=0, the same as KiCad uses).
target_link_libraries( perfboard-engine_main PRIVATE nlohmann_json )
target_include_directories( perfboard-engine_main SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )

# The power loops (M5-T14), the return paths (M5-T16) and the tracks too thin (M5-T17) in `hello`: the analysis
# library (no KiCad; it brings the calculators with it).
target_link_libraries( perfboard-engine_main PRIVATE perfboard_analysis )
target_link_libraries( perfboard-engine PRIVATE perfboard_analysis )

# The kernel's Session (run, replay) and its JSON codec.
perfboard_use_kernel_session( perfboard-engine )
# The gRPC service and server (serve, M3-T5).
perfboard_use_api_service( perfboard-engine )

# The commits this build is made from, with the version label and the source address (BuildStamp.hpp, L1-T10). The
# generated header changes only when one of them does.
set( perfboardBuildStamp ${CMAKE_CURRENT_BINARY_DIR}/GeneratedBuildStamp.hpp )
add_custom_target( perfboard-engine-build-stamp
    COMMAND ${CMAKE_COMMAND} -DPERFBOARD_ROOT=${PERFBOARD_ROOT} -DOUTPUT_FILE=${perfboardBuildStamp}
        -DPERFBOARD_VERSION=${PERFBOARD_VERSION} "-DPERFBOARD_SOURCE_ADDRESS=${PERFBOARD_SOURCE_ADDRESS}"
        -P ${PERFBOARD_ROOT}/cmake/WriteBuildStamp.cmake
    BYPRODUCTS ${perfboardBuildStamp}
    VERBATIM )
add_dependencies( perfboard-engine_main perfboard-engine-build-stamp )
target_include_directories( perfboard-engine_main PRIVATE ${CMAKE_CURRENT_BINARY_DIR} )
