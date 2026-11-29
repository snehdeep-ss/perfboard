# perfboard_calc (SK, ADR-0018): the calculators, each number in and out with its source. It links perfboard_core
# only: no KiCad, no board, no files, no network (docs/STRUCTURE.md).

# Start with no include paths or defines: this folder sits inside KiCad's build, which would otherwise hand
# us its own, and the calculators must not see KiCad's headers.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_library( perfboard_calc STATIC
    AverageCurrent.cpp
    BatteryLife.cpp
    CalcReport.cpp
    CrystalLoad.cpp
    InputChecks.cpp
    PowerBudget.cpp
    RegulatorHeat.cpp
    TrackWidth.cpp
)
target_link_libraries( perfboard_calc PUBLIC perfboard_core )
target_compile_features( perfboard_calc PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_calc )
