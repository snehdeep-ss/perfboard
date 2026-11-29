# PerfboardKicadHalves: the board half and the schematic half of KiCad never meet in one program (ADR-0030).
#
# KiCad's board code (pcbnew_kiface_objects, our perfboard_kicad) and its schematic code (eeschema_kiface_objects,
# our perfboard_kicad_sch) share class names with different code, and each needs its own Kiface(): linked into
# one program they clash, or worse, one copy silently wins (docs/research/schematic-headless-spike.md, S5 (a)).
#
# So once the whole build is configured, every executable and library target of our build (each folder under the
# repo root, and the folders they add, such as GoogleTest's) is checked: if what it links, directly or through
# other libraries, holds both halves, configuring stops with a clear error. KiCad's own targets are not ours to
# judge and never link our libraries, so they are left out.
#
# (CMake's own COMPATIBLE_INTERFACE_STRING would do this for static libraries, but not for OBJECT libraries,
# which both halves are.)

# Every target <target> links, directly or not (generator expressions such as $<LINK_ONLY:x> are read as x).
function( perfboard_linked_targets target outVar )
    set( seen "" )
    set( queue ${target} )
    while( queue )
        list( POP_FRONT queue current )
        if( NOT TARGET ${current} OR current IN_LIST seen )
            continue()
        endif()
        list( APPEND seen ${current} )
        get_target_property( type ${current} TYPE )
        set( links "" )
        if( NOT type STREQUAL "INTERFACE_LIBRARY" )
            get_target_property( direct ${current} LINK_LIBRARIES )
            if( direct )
                list( APPEND links ${direct} )
            endif()
        endif()
        get_target_property( interface ${current} INTERFACE_LINK_LIBRARIES )
        if( interface )
            list( APPEND links ${interface} )
        endif()
        foreach( link IN LISTS links )
            string( REGEX REPLACE "^\\$<LINK_ONLY:(.*)>$" "\\1" link "${link}" )
            if( TARGET ${link} )
                list( APPEND queue ${link} )
            endif()
        endforeach()
    endwhile()
    set( ${outVar} ${seen} PARENT_SCOPE )
endfunction()

# The targets of a folder and of every folder below it.
function( perfboard_targets_below folder outVar )
    get_property( targets DIRECTORY ${folder} PROPERTY BUILDSYSTEM_TARGETS )
    get_property( subfolders DIRECTORY ${folder} PROPERTY SUBDIRECTORIES )
    foreach( subfolder IN LISTS subfolders )
        perfboard_targets_below( ${subfolder} below )
        list( APPEND targets ${below} )
    endforeach()
    set( ${outVar} ${targets} PARENT_SCOPE )
endfunction()

# Stops configuring if one target below `root` (our build's folder) links both halves.
function( perfboard_check_kicad_halves root )
    set( boardHalf perfboard_kicad pcbnew_kiface_objects )
    set( schematicHalf perfboard_kicad_sch eeschema_kiface_objects )
    perfboard_targets_below( ${root} targets )
    foreach( target IN LISTS targets )
        get_target_property( type ${target} TYPE )
        if( NOT type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$" )
            continue()
        endif()
        perfboard_linked_targets( ${target} linked )
        set( board "" )
        set( schematic "" )
        foreach( name IN LISTS boardHalf )
            if( name IN_LIST linked )
                set( board ${name} )
            endif()
        endforeach()
        foreach( name IN LISTS schematicHalf )
            if( name IN_LIST linked )
                set( schematic ${name} )
            endif()
        endforeach()
        if( board AND schematic )
            message( FATAL_ERROR "${target} links KiCad's board half (${board}) and its schematic half "
                "(${schematic}). The two halves never meet in one program (ADR-0030, docs/STRUCTURE.md): a "
                "program that needs both talks to the schematic worker, perfboard-schematic." )
        endif()
    endforeach()
endfunction()

# Once, when the whole build is configured (KiCad's root folder: ours is one of its folders). The deferred call runs
# in KiCad's root folder, where our variables are not set, and reads its arguments' variables only when it runs: so
# our folder (the one that includes this file) is written into the call now.
cmake_language( EVAL CODE "cmake_language( DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL perfboard_check_kicad_halves [[${CMAKE_CURRENT_SOURCE_DIR}]] )" )
