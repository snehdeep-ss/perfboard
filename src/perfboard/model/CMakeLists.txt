# perfboard_model: our board model (M4, ADR-0014): flat arrays for the search, KiCad's exact pose math, a
# digest. No KiCad, no files, no network: it links perfboard_core only (docs/STRUCTURE.md). The KiCad layer
# builds it (kicad::ModelBuilder, M4-T5).

# Start with no include paths or defines: this folder sits inside KiCad's build, which would otherwise hand
# us its own, and the model must not see KiCad's headers.
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )

add_library( perfboard_model STATIC
    Board.cpp
    BoardBuilder.cpp
    Copper.cpp
    CopperBuilder.cpp
    Digest.cpp
    GridPads.cpp
    Overlap.cpp
    Pose.cpp
    Pours.cpp
    Regions.cpp
    Routing.cpp
    RoutingWalls.cpp
    Score.cpp
    ScoreEdges.cpp
    ScoreExplain.cpp
    ScoreHoles.cpp
    Wirelength.cpp
)
target_link_libraries( perfboard_model PUBLIC perfboard_core )
target_compile_features( perfboard_model PUBLIC cxx_std_20 )
perfboard_set_warnings( perfboard_model )
