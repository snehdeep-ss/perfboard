# perfboard::api: the engine's gRPC API (docs/STRUCTURE.md: the only place that knows gRPC and protobuf).
# Three targets: perfboard_api_proto (the code generated from the proto) and perfboard_api (our code:
# ProtoMapping, AiViews, BoardThread, GrpcErrors, UnbuiltRpcs), and perfboard_api_service (the gRPC service and server, M3-T5).

# Start with no include paths or defines: this folder sits inside KiCad's build.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

# gRPC from Ubuntu's packages (ADR-0013, scripts/install-deps.sh); it shares the protobuf KiCad found.
find_package( gRPC CONFIG REQUIRED GLOBAL ) # GLOBAL: other folders link through its targets
message( STATUS "perfboard: gRPC ${gRPC_VERSION} (${gRPC_DIR})" )

# perfboard_api_proto: C++ messages and gRPC stubs for proto/perfboard/engine/v2/perfboard_engine.proto,
# generated at build time into the build folder (same folder layout as the proto: perfboard/engine/v2/).
# Not our code: compiled without our strict warnings, and its headers are SYSTEM for our code.
# Links no KiCad, so clients and unit tests can use it on their own.
set( apiGen ${CMAKE_CURRENT_BINARY_DIR}/generated )
set( apiProto perfboard/engine/v2/perfboard_engine )
set( apiGenSources ${apiGen}/${apiProto}.pb.cc ${apiGen}/${apiProto}.grpc.pb.cc )
add_custom_command(
    OUTPUT ${apiGenSources} ${apiGen}/${apiProto}.pb.h ${apiGen}/${apiProto}.grpc.pb.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${apiGen}
    COMMAND $<TARGET_FILE:protobuf::protoc> --proto_path=${PERFBOARD_ROOT}/proto
            --cpp_out=${apiGen} --grpc_out=${apiGen}
            --plugin=protoc-gen-grpc=$<TARGET_FILE:gRPC::grpc_cpp_plugin>
            --experimental_allow_proto3_optional ${apiProto}.proto
    DEPENDS ${PERFBOARD_ROOT}/proto/${apiProto}.proto
    COMMENT "perfboard: generating C++ and gRPC code from ${apiProto}.proto" )
add_library( perfboard_api_proto STATIC ${apiGenSources} )
target_include_directories( perfboard_api_proto SYSTEM PUBLIC ${apiGen} )
target_link_libraries( perfboard_api_proto PUBLIC gRPC::grpc++ protobuf::libprotobuf )
target_compile_features( perfboard_api_proto PUBLIC cxx_std_20 )

# perfboard_api: our API code that needs no KiCad: ProtoMapping (proto ↔ kernel types, M3-T4), BoardThread and
# GrpcErrors (M3-T5), UnbuiltRpcs (M4-T12), CalcMapping (the calculators, SK-T7), DrcMapping (RunDrc's scope and
# what a DRC covered, M5-T8b), AnalyzeMapping (Analyze's request and its reports, M5-T18), EngineFacts (the
# engine's version and file facts, L1-T10).
# The kernel types it uses are plain structs (perfboard_kernel links only core).
add_library( perfboard_api STATIC AiViews.cpp AnalyzeMapping.cpp AnalyzeReports.cpp BoardThread.cpp CalcMapping.cpp ClosestNames.cpp DecouplingView.cpp
    DrcMapping.cpp EngineFacts.cpp GrpcErrors.cpp LastResortStop.cpp PlacementMapping.cpp ProtoMapping.cpp RenderMapping.cpp
    RootPaths.cpp RouteMapping.cpp SchematicAnswerMapping.cpp SchematicMapping.cpp SocketClaim.cpp UnbuiltRpcs.cpp ViewJson.cpp )
target_link_libraries( perfboard_api PUBLIC perfboard_api_proto perfboard_kernel )
# The decoupling view (D1-T9) and DrcMapping's estimated overlaps (M5-T8b) use the analysis library, Calculate
# (SK-T7) the calculators. Only AnalyzeMapping.hpp (M5-T18) reaches analysis types in a public api header, through
# the kernel's Analysis.hpp (the kernel links the analysis library PUBLIC).
target_link_libraries( perfboard_api PRIVATE perfboard_analysis perfboard_calc )
# picosha2 (KiCad's bundled, header-only copy, MIT) for Calculate's calc_id: PRIVATE and SYSTEM, as nlohmann/json.
target_link_libraries( perfboard_api PRIVATE picosha2 )
target_include_directories( perfboard_api SYSTEM PRIVATE $<TARGET_PROPERTY:picosha2,INTERFACE_INCLUDE_DIRECTORIES> )
# nlohmann/json (KiCad's bundled, header-only copy) for the AI views (M3-T8): PRIVATE and SYSTEM, as in the
# kernel; no public api header includes it.
target_link_libraries( perfboard_api PRIVATE nlohmann_json )
target_include_directories( perfboard_api SYSTEM PRIVATE
    $<TARGET_PROPERTY:nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES> )
target_compile_features( perfboard_api PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_api )

# perfboard_api_service: the gRPC service and server (EngineService, EngineServer, M3-T5). They call
# kernel::Session, which calls perfboard_kicad, so this is an OBJECT target used by the engine program
# (perfboard_use_api_service below), like perfboard_kernel_session; it includes no KiCad header itself.
add_library( perfboard_api_service OBJECT EngineServer.cpp EngineService.cpp EngineServiceAnalyze.cpp EngineServiceCalc.cpp
    EngineServiceDrc.cpp EngineServiceEdits.cpp EngineServiceJobs.cpp EngineServiceOutputs.cpp EngineServiceSchematic.cpp
    EngineServiceSchematicLayout.cpp
    EngineServiceViews.cpp )
target_link_libraries( perfboard_api_service PUBLIC perfboard_api )
perfboard_set_warnings( perfboard_api_service )

# perfboard_use_api_service( <program> ): for a program made with perfboard_add_kicad_program() that also
# called perfboard_use_kernel_session(): compiles against the service and links its objects.
function( perfboard_use_api_service program )
    target_link_libraries( ${program}_main PRIVATE perfboard_api_service )
    target_sources( ${program} PRIVATE $<TARGET_OBJECTS:perfboard_api_service> )
    target_link_libraries( ${program} PRIVATE perfboard_api )
endfunction()
