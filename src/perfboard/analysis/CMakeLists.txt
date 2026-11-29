# perfboard_analysis: what the board means beyond its geometry (D1-T9: net roles and decoupling pairs; M5: return
# paths, loop areas, IR drop, heat, EMC). It works only on our board model: it links perfboard_model and
# perfboard_core, and (M5-T17) perfboard_calc for the track-width calculator; no KiCad, no files, no network
# (docs/STRUCTURE.md).

# Start with no include paths or defines: this folder sits inside KiCad's build, which would otherwise hand
# us its own, and the analysis must not see KiCad's headers.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_library( perfboard_analysis STATIC
    AnalysisScope.cpp
    CapacitorValue.cpp
    Decoupling.cpp
    EstimateWords.cpp
    EstimatedOverlaps.cpp
    NetRoles.cpp
    OwnCopper.cpp
    PlaneFills.cpp
    PowerLoops.cpp
    ReturnPath.cpp
    ReturnPathVias.cpp
    TooThin.cpp
)
target_link_libraries( perfboard_analysis PUBLIC perfboard_model perfboard_calc perfboard_core )
target_compile_features( perfboard_analysis PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_analysis )
