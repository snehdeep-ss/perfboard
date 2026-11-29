# Strict warnings for OUR targets only (docs/CODING_STANDARD.md §8.2).
# KiCad and third-party headers are included as SYSTEM, so their warnings never block us.
function( perfboard_set_warnings target )
    target_compile_options( ${target} PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow
        -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Woverloaded-virtual
        -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough
        -Wattributes -Wignored-attributes   # KiCad turns these off; [[nodicard]] must fail
        -Werror
    )
endfunction()
