# perfboard-client: drives `perfboard-engine serve` over gRPC with the same request files as
# `perfboard-engine run` (M3-T6). Links NO KiCad: only the generated API code, gRPC and nlohmann/json.

set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_executable( perfboard-client Main.cpp )
perfboard_set_warnings( perfboard-client )
target_link_libraries( perfboard-client PRIVATE perfboard_api nlohmann_json )
target_include_directories( perfboard-client SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
