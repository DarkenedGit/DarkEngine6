# GoogleTest for engine UnitTests and for game test executables.
# de_add_googletest() is safe to call more than once. Fetch happens on the first call,
# so a game can build its tests while DE_BUILD_TESTS=OFF skips engine UnitTests.

function(de_add_googletest)
    if(TARGET GTest::gtest_main)
        return()
    endif()

    include(FetchContent)

    # Keep gtest from overriding the parent project's CRT / compiler settings.
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        # Pinned by full commit SHA; no GIT_SHALLOW (CMake before 4.6 rejects a commit hash with it).
        GIT_TAG        b514bdc898e2951020cbdca1304b75f5950d1f59 # v1.15.2
    )

    FetchContent_MakeAvailable(googletest)

    # Silence third-party warnings so /WX on our tests stays clean.
    foreach(_gtest_target IN ITEMS gtest gtest_main)
        if (TARGET ${_gtest_target})
            if (MSVC)
                target_compile_options(${_gtest_target} PRIVATE /W0 /WX-)
                # gtest puts -EHsc -D_HAS_EXCEPTIONS=1 in its COMPILE_FLAGS and strips only the
                # exact /EHsc token from the directory flags, so the directory /EHs-c- stays and
                # both /EH options reach cl (D9025). Each gtest TU must have one /EH option
                # (/EHs-c-) and _HAS_EXCEPTIONS=0, matching the engine.
                get_target_property(_de_gtest_flags ${_gtest_target} COMPILE_FLAGS)
                if(_de_gtest_flags)
                    foreach(_de_gtest_drop "-EHsc" "/EHsc" "-D_HAS_EXCEPTIONS=1" "/D_HAS_EXCEPTIONS=1")
                        string(REPLACE "${_de_gtest_drop}" "" _de_gtest_flags "${_de_gtest_flags}")
                    endforeach()
                    set_target_properties(${_gtest_target} PROPERTIES COMPILE_FLAGS "${_de_gtest_flags}")
                    unset(_de_gtest_drop)
                endif()
                unset(_de_gtest_flags)
            else()
                target_compile_options(${_gtest_target} PRIVATE -w)
            endif()
        endif()
    endforeach()
endfunction()
