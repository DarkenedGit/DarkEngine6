# UnitTests - GoogleTest-based verification target for DarkEngine6.
#
# Build:  cmake --build build --config Debug --target UnitTests
# Run:    ctest --test-dir build -C Debug --output-on-failure
#   or:   build\bin\Debug\UnitTests.exe

de_add_googletest()

file(GLOB_RECURSE DE_UNITTEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)

# Game, sandbox, and the 3D net-replica test compile only with the in-tree games.
# The engine-only binary links DarkEditorCore, DarkEngine, and GTest.
if(NOT DE_BUILD_SANDBOX_APPS)
    set(_de_unit_kept "")
    foreach(_de_src IN LISTS DE_UNITTEST_SOURCES)
        file(RELATIVE_PATH _de_rel "${CMAKE_CURRENT_SOURCE_DIR}" "${_de_src}")
        if(NOT _de_rel MATCHES "^(Game|Sandbox|Sandbox2D)/" AND NOT _de_rel MATCHES "^Editor/EditorNetReplicaTests\\.cpp$")
            list(APPEND _de_unit_kept "${_de_src}")
        endif()
    endforeach()
    set(DE_UNITTEST_SOURCES "${_de_unit_kept}")
endif()

add_executable(UnitTests ${DE_UNITTEST_SOURCES})
if(DE_BUILD_SANDBOX_APPS)
    target_sources(UnitTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../Sandbox2DGame/Sandbox2DCamera.cpp")
endif()

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_UNITTEST_SOURCES})

# Registry and undo tests call DarkEditorCore. Do not link DarkEditor or imgui_editor.
target_link_libraries(UnitTests
    PRIVATE
        DarkEditorCore
        DarkEngine
        GTest::gtest_main
)
if(DE_BUILD_SANDBOX_APPS)
    target_link_libraries(UnitTests PRIVATE SandboxGame)
endif()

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
