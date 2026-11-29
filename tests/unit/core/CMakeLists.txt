# Unit tests for perfboard_core.

perfboard_add_unit_test( perfboard-core-test perfboard.core
    Base64Test.cpp
    ContractsTest.cpp
    EngineExceptionTest.cpp
    ErrorCodeTest.cpp
    HashTest.cpp
    KicadTextTest.cpp
    NaturalOrderTest.cpp
    ResultTest.cpp
    UnitsTest.cpp
)
target_link_libraries( perfboard-core-test PRIVATE perfboard_core )

# The real build is Release, where PB_PRECONDITION and PB_INVARIANT are off (NDEBUG). This second
# program is compiled with -UNDEBUG, so the checks are ON in it, and its death tests prove that a
# broken contract really stops the program.
#
# It compiles core's own .cpp files itself instead of linking perfboard_core (which is built with
# NDEBUG). So the whole program has one setting: no function exists in a checked and an unchecked
# copy, and the checks inside core's .cpp files can be death-tested too.
get_target_property( coreSources perfboard_core SOURCES )
get_target_property( coreDir perfboard_core SOURCE_DIR )
list( TRANSFORM coreSources PREPEND "${coreDir}/" )
perfboard_add_unit_test( perfboard-core-contracts-test perfboard.core.contracts
    ContractsDeathTest.cpp
    ${coreSources}
)
target_include_directories( perfboard-core-contracts-test PRIVATE ${PERFBOARD_ROOT}/src )
target_compile_features( perfboard-core-contracts-test PRIVATE cxx_std_20 )
target_compile_options( perfboard-core-contracts-test PRIVATE -UNDEBUG )
