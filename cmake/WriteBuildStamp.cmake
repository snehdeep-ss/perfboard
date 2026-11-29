# Writes the commits this build is made from into a header, for the journal's header (B244), with perfboard's version
# label and its source address (L1-T10, `perfboard-engine --version`: the root CMakeLists.txt holds both). It runs at
# every build, and writes only when something changed, so a build with nothing new compiles nothing.
#   cmake -DPERFBOARD_ROOT=<repo> -DOUTPUT_FILE=<header> -DPERFBOARD_VERSION=<label>
#         -DPERFBOARD_SOURCE_ADDRESS=<text> -P WriteBuildStamp.cmake

# --short=8: the same length on every clone (git's own default grows with the repo's size).
execute_process( COMMAND git -C ${PERFBOARD_ROOT} rev-parse --short=8 HEAD
    OUTPUT_VARIABLE engineCommit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET )
execute_process( COMMAND git -C ${PERFBOARD_ROOT}/third_party/kicad rev-parse --short=8 HEAD
    OUTPUT_VARIABLE kicadCommit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET )

# "-dirty" after the commit when tracked files have changes, as `git describe --dirty` judges it (B825): an engine
# built from uncommitted code must not name a commit it was not built from. Not counted: files git does not track,
# and KiCad's own working tree (--ignore-submodules=dirty: our patches, applied by scripts/bootstrap.sh, and the
# files the engine writes into KiCad's demos, leave it clean; KiCad at another commit than the pin still shows).
# scripts/build-commit.sh asks git the same question, for the scripts that compare (a test keeps the two equal).
if( NOT engineCommit STREQUAL "" )
    execute_process( COMMAND git -C ${PERFBOARD_ROOT} --no-optional-locks status --porcelain --untracked-files=no
            --ignore-submodules=dirty
        RESULT_VARIABLE statusResult OUTPUT_VARIABLE changes OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET )
    if( NOT statusResult EQUAL 0 )
        message( FATAL_ERROR "WriteBuildStamp: git status failed in ${PERFBOARD_ROOT}: can't tell if the tree is clean" )
    endif()
    if( NOT changes STREQUAL "" )
        set( engineCommit "${engineCommit}-dirty" )
    endif()
endif()

# The two texts go into C++ string literals: a quote or a backslash would break them.
foreach( value IN ITEMS "${PERFBOARD_VERSION}" "${PERFBOARD_SOURCE_ADDRESS}" )
    if( value MATCHES "[\"\\]" )
        message( FATAL_ERROR "WriteBuildStamp: no quote or backslash, please: ${value}" )
    endif()
endforeach()

set( text "// Made by cmake/WriteBuildStamp.cmake at build time. Not checked in.
#pragma once

namespace perfboard::engine_app {

inline constexpr const char* k_generatedEngineCommit = \"${engineCommit}\";
inline constexpr const char* k_generatedKicadCommit = \"${kicadCommit}\";
inline constexpr const char* k_generatedVersion = \"${PERFBOARD_VERSION}\";
inline constexpr const char* k_generatedSourceAddress = \"${PERFBOARD_SOURCE_ADDRESS}\";

} // namespace perfboard::engine_app
" )

set( existing "" )
if( EXISTS ${OUTPUT_FILE} )
    file( READ ${OUTPUT_FILE} existing )
endif()
if( NOT text STREQUAL existing )
    file( WRITE ${OUTPUT_FILE} "${text}" )
endif()
