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

add_executable(UnitTests ${DE_UNITTEST_SOURCES})

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_UNITTEST_SOURCES})

# Registry and undo tests call DarkEditorCore. Do not link DarkEditor or imgui_editor.
target_link_libraries(UnitTests
    PRIVATE
        DarkEditorCore
        DarkEngine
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
