# cmake/CompilerOptions.cmake
# Shared compiler flags for all DarkEngine6 targets

function(de_set_compiler_options target)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:
            /W4 /WX /MP /permissive- /Zc:__cplusplus
            /wd4100   # unreferenced formal parameter
            /wd4505   # unreferenced local function removed
            /EHs-c-   # no C++ exceptions
            /w14062   # enumerator not handled in a switch with no default (level 1)
            /w14189   # local variable initialized but not referenced (level 1)
        >
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:
            -Wall -Wextra -Wpedantic -Werror
        >
    )

    if(DE_ENABLE_ASSERTS)
        target_compile_definitions(${target} PRIVATE DE_ENABLE_ASSERTS=1)
    endif()

    # nlohmann JSON_*_USER macros must be visible before any include of json.hpp, in every TU.
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/FI${CMAKE_SOURCE_DIR}/Core/JsonThrowConfig.h>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-include${CMAKE_SOURCE_DIR}/Core/JsonThrowConfig.h>
    )
endfunction()
