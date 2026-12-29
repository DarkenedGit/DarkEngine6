# UnitTests - GoogleTest-based verification target for DarkEngine6.
#
# Build:  cmake --build build --config Debug --target UnitTests
# Run:    ctest --test-dir build -C Debug --output-on-failure
#   or:   build\bin\Debug\UnitTests.exe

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

file(GLOB_RECURSE DE_UNITTEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)

add_executable(UnitTests ${DE_UNITTEST_SOURCES})
target_sources(UnitTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../Sandbox2DGame/Sandbox2DCamera.cpp")

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_UNITTEST_SOURCES})

# Registry and undo tests call DarkEditorCore. Do not link DarkEditor or imgui_editor.
target_link_libraries(UnitTests
    PRIVATE
        DarkEditorCore
        DarkEngine
        SandboxGame
        GTest::gtest_main
)

target_include_directories(UnitTests
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

if (COMMAND de_set_compiler_options)
    de_set_compiler_options(UnitTests)
endif()

set_target_properties(UnitTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)

de_copy_content(UnitTests)
de_host_exe(UnitTests SHADERS RUNTIME)

include(GoogleTest)
# PRE_TEST works reliably with multi-config generators (Visual Studio).
gtest_discover_tests(UnitTests
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY $<TARGET_FILE_DIR:UnitTests>
    PROPERTIES LABELS "unit" ENVIRONMENT "DE_NO_ASSERT_DIALOG=1"
)
