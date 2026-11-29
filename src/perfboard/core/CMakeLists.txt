# perfboard_core: basics with no KiCad (Result, ErrorCode, EngineException, contracts, unit types).
# It may depend on nothing but the C++ standard library (docs/STRUCTURE.md).

# Start with an empty include path and no defines: this folder is added inside KiCad's build,
# which would otherwise hand us its include paths (wx, cairo, ...). Core must not see KiCad.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_library( perfboard_core STATIC
    Base64.cpp
    Contracts.cpp
    EngineException.cpp
    ErrorCode.cpp
    KicadText.cpp
    NaturalOrder.cpp
)

# src/ is the include root: #include "perfboard/core/Result.hpp"
target_include_directories( perfboard_core PUBLIC ${PERFBOARD_ROOT}/src )
target_compile_features( perfboard_core PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_core )
