cmake_minimum_required(VERSION 3.22)
project(DarkEngine6 VERSION 0.1.0 LANGUAGES C CXX)

# Parent game lists call de_* functions after add_subdirectory. A directory-scope set()
# is invisible there. FORCE picks up a new engine path when DE6_SOURCE_DIR changes.
set(DE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "DarkEngine6 source tree" FORCE)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# /MD for all MSVC targets (Box3D's CMake would otherwise force /MT on its target).
# Must be set before engine and third-party targets are created.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# CMake adds /EHsc to the MSVC C++ flags. Replace it before any target is created so the
# engine, tests and third-party targets (RmlUi, Dear ImGui, Box2D, Box3D, D3D12MA) build with
# exceptions off and MSVC does not warn D9025 about an overridden /EH option.
if(MSVC)
    foreach(_de_flag_var CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELEASE CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_MINSIZEREL)
        string(REPLACE "/EHsc" "/EHs-c-" ${_de_flag_var} "${${_de_flag_var}}")
    endforeach()
    unset(_de_flag_var)
    # /EHs-c- unsets _CPPUNWIND, but the MSVC STL keeps _HAS_EXCEPTIONS at 1 unless the
    # command line defines it; C++23 <chrono> then has a try that /WX turns into an error.
    # A command-line /D is seen before any include.
    if(NOT CMAKE_CXX_FLAGS MATCHES "_HAS_EXCEPTIONS")
        string(APPEND CMAKE_CXX_FLAGS " /D_HAS_EXCEPTIONS=0")
    endif()
endif()

# Emit compile_commands.json for clang-based tools (Sourcetrail, clangd, etc.).
# Note: Visual Studio generators do not write this file; use the Ninja configure
# in scripts/setup-sourcetrail.ps1 (build-sourcetrail/) for a working database.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DE_ENABLE_ASSERTS "Enable DE_ASSERT" ON)
option(DE_BUILD_SANDBOX_APPS "Build in-tree Sandbox/Sandbox2D executables and game libs" ${PROJECT_IS_TOP_LEVEL})
option(DE_BUILD_TESTS "Build UnitTests executable and CTest targets" ${PROJECT_IS_TOP_LEVEL})
option(DE_ENABLE_BOX2D "Build Box2D 3.x static library for 2D games" ON)
option(DE_ENABLE_GPU_MARKERS "PIX + NVTX markers for PIX, Nsight Graphics, and Nsight Systems" ON)

if(DE_BUILD_SANDBOX_APPS AND NOT DE_ENABLE_BOX2D)
    message(FATAL_ERROR "DE_BUILD_SANDBOX_APPS requires DE_ENABLE_BOX2D because Sandbox2DGame includes box2d.")
endif()

# --- Generated Core/Version.h ------------------------------------------------------
# Git hash is filled by cmake/GenerateVersion.cmake (configure + whenever HEAD moves).
find_package(Git QUIET)
set(DE_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(DE_GENERATED_VERSION_H "${DE_GENERATED_DIR}/Core/Version.h")
set(DE_VERSION_IN "${CMAKE_CURRENT_SOURCE_DIR}/Core/Version.h.in")
set(DE_GENERATE_VERSION_CMAKE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateVersion.cmake")

set(_de_git_exe "")
if(GIT_FOUND)
    set(_de_git_exe "${GIT_EXECUTABLE}")
endif()

set(_de_version_deps
    "${DE_VERSION_IN}"
    "${DE_GENERATE_VERSION_CMAKE}"
)
set(_de_git_dir "")
if(EXISTS "${DE_SOURCE_DIR}/.git/HEAD")
    set(_de_git_dir "${DE_SOURCE_DIR}/.git")
elseif(EXISTS "${DE_SOURCE_DIR}/.git")
    file(READ "${DE_SOURCE_DIR}/.git" _de_gitfile)
    if(_de_gitfile MATCHES "gitdir:[ \t]*([^\n\r]+)")
        set(_de_git_dir "${CMAKE_MATCH_1}")
        if(NOT IS_ABSOLUTE "${_de_git_dir}")
            get_filename_component(_de_git_dir "${DE_SOURCE_DIR}/${_de_git_dir}" ABSOLUTE)
        endif()
    endif()
    unset(_de_gitfile)
endif()
if(_de_git_dir AND EXISTS "${_de_git_dir}/HEAD")
    list(APPEND _de_version_deps "${_de_git_dir}/HEAD")
    file(READ "${_de_git_dir}/HEAD" _de_head_contents)
    if(_de_head_contents MATCHES "ref:[ \t]*([^\n\r]+)")
        if(EXISTS "${_de_git_dir}/${CMAKE_MATCH_1}")
            list(APPEND _de_version_deps "${_de_git_dir}/${CMAKE_MATCH_1}")
        endif()
    endif()
    unset(_de_head_contents)
endif()
unset(_de_git_dir)

set(_de_generate_version_cmd
    "${CMAKE_COMMAND}"
    "-DCMAKE_PROJECT_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}"
    "-DCMAKE_PROJECT_VERSION_MINOR=${PROJECT_VERSION_MINOR}"
    "-DCMAKE_PROJECT_VERSION_PATCH=${PROJECT_VERSION_PATCH}"
    "-DCMAKE_PROJECT_VERSION=${PROJECT_VERSION}"
    "-DGIT_EXECUTABLE=${_de_git_exe}"
    "-DSOURCE_DIR=${DE_SOURCE_DIR}"
    "-DVERSION_IN=${DE_VERSION_IN}"
    "-DVERSION_OUT=${DE_GENERATED_VERSION_H}"
    -P "${DE_GENERATE_VERSION_CMAKE}"
)

execute_process(COMMAND ${_de_generate_version_cmd})

add_custom_command(
    OUTPUT "${DE_GENERATED_VERSION_H}"
    COMMAND ${_de_generate_version_cmd}
    DEPENDS ${_de_version_deps}
    COMMENT "Generating Core/Version.h"
    VERBATIM
)
unset(_de_git_exe)
unset(_de_generate_version_cmd)
unset(_de_version_deps)

include(cmake/DarkEngineTargets.cmake)

# --- Box2D (third_party, used by Sandbox2DGame and future 2D games) ---------------
# box2d's own CMake already creates the box2d::box2d alias. Do not add another.
if(DE_ENABLE_BOX2D)
# Box2D 3.x is a C library. When it is not the top-level project its samples,
# tests, and docs are already skipped (PROJECT_IS_TOP_LEVEL). Force the options
# off anyway so a cache from a standalone Box2D configure cannot leak in.
set(BOX2D_SAMPLES OFF CACHE BOOL "Build the Box2D samples" FORCE)
set(BOX2D_UNIT_TESTS OFF CACHE BOOL "Build the Box2D unit tests" FORCE)
set(BOX2D_BENCHMARKS OFF CACHE BOOL "Build the Box2D benchmarks" FORCE)
set(BOX2D_DOCS OFF CACHE BOOL "Build the Box2D documentation" FORCE)
set(BOX2D_PROFILE OFF CACHE BOOL "Enable profiling with Tracy" FORCE)
set(BOX2D_VALIDATE OFF CACHE BOOL "Enable heavy Box2D validation" FORCE)

# Box2D's CMakeLists overwrites these globals; restore them after add_subdirectory.
set(_de_save_runtime_outdir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
set(_de_save_library_outdir "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
set(_de_save_verbose "${CMAKE_VERBOSE_MAKEFILE}")

add_subdirectory(third_party/box2d EXCLUDE_FROM_ALL)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${_de_save_runtime_outdir}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${_de_save_library_outdir}")
set(CMAKE_VERBOSE_MAKEFILE "${_de_save_verbose}")
unset(_de_save_runtime_outdir)
unset(_de_save_library_outdir)
unset(_de_save_verbose)

if (TARGET box2d)
    set_property(TARGET box2d PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    set_target_properties(box2d PROPERTIES FOLDER "ThirdParty")
endif()

if(DE_BUILD_SANDBOX_APPS)
    target_link_libraries(Sandbox2DGame PRIVATE box2d::box2d)
endif()
endif()

# --- Box3D (third_party, used by DarkEngine Physics/) --------------------------------
# Box3D 0.1.0 is a C library (C17). Samples/tests/docs are skipped unless it is the
# top-level project. Force the options off so a standalone cache cannot leak in.
set(BOX3D_SAMPLES OFF CACHE BOOL "Build the Box3D samples" FORCE)
set(BOX3D_UNIT_TESTS OFF CACHE BOOL "Build the Box3D unit tests" FORCE)
set(BOX3D_BENCHMARKS OFF CACHE BOOL "Build the Box3D benchmarks" FORCE)
set(BOX3D_DOCS OFF CACHE BOOL "Build the Box3D documentation" FORCE)
set(BOX3D_PROFILE OFF CACHE BOOL "Enable profiling with Tracy" FORCE)
set(BOX3D_VALIDATE OFF CACHE BOOL "Enable heavy Box3D validation" FORCE)
set(BOX3D_DOUBLE_PRECISION OFF CACHE BOOL "Double precision world positions" FORCE)

set(_de_save_runtime_outdir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
set(_de_save_library_outdir "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
set(_de_save_verbose "${CMAKE_VERBOSE_MAKEFILE}")
set(_de_save_msvc_crt "${CMAKE_MSVC_RUNTIME_LIBRARY}")
set(_de_save_fetchcontent_base "${FETCHCONTENT_BASE_DIR}")

add_subdirectory(third_party/box3d EXCLUDE_FROM_ALL)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${_de_save_runtime_outdir}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${_de_save_library_outdir}")
set(CMAKE_VERBOSE_MAKEFILE "${_de_save_verbose}")
if (_de_save_msvc_crt)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${_de_save_msvc_crt}")
else()
    unset(CMAKE_MSVC_RUNTIME_LIBRARY)
endif()
if (_de_save_fetchcontent_base)
    set(FETCHCONTENT_BASE_DIR "${_de_save_fetchcontent_base}")
endif()
unset(_de_save_runtime_outdir)
unset(_de_save_library_outdir)
unset(_de_save_verbose)
unset(_de_save_msvc_crt)
unset(_de_save_fetchcontent_base)

# Restoring the global does not change the box3d target. Force /MD to match DarkEngine.
if (TARGET box3d)
    set_property(TARGET box3d PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    set_target_properties(box3d PROPERTIES FOLDER "ThirdParty")
endif()
if (NOT TARGET box3d::box3d AND TARGET box3d)
    add_library(box3d::box3d ALIAS box3d)
endif()

# PRIVATE: Box3D headers stay off Sandbox/Editor/UnitTests include paths.
target_link_libraries(DarkEngine PRIVATE box3d::box3d)

function(de_resolved_msvc_crt tgt out_var)
    set(_crt "")
    if (TARGET "${tgt}")
        get_property(_crt TARGET "${tgt}" PROPERTY MSVC_RUNTIME_LIBRARY)
    endif()
    if (NOT _crt)
        set(_crt "${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endif()
    if (NOT _crt)
        set(_crt "MultiThreadedDLL")
    endif()
    set(${out_var} "${_crt}" PARENT_SCOPE)
endfunction()

de_resolved_msvc_crt(box3d _de_box3d_crt)
de_resolved_msvc_crt(DarkEngine _de_engine_crt)
if (NOT _de_box3d_crt STREQUAL _de_engine_crt)
    message(FATAL_ERROR "Box3D MSVC_RUNTIME_LIBRARY '${_de_box3d_crt}' does not match DarkEngine '${_de_engine_crt}'")
endif()
message(STATUS "Box3D/DarkEngine MSVC_RUNTIME_LIBRARY: ${_de_engine_crt}")
unset(_de_box3d_crt)
if (TARGET box2d)
    de_resolved_msvc_crt(box2d _de_box2d_crt)
    if (NOT _de_box2d_crt STREQUAL _de_engine_crt)
        message(FATAL_ERROR "Box2D MSVC_RUNTIME_LIBRARY '${_de_box2d_crt}' does not match DarkEngine '${_de_engine_crt}'")
    endif()
    message(STATUS "Box2D/DarkEngine MSVC_RUNTIME_LIBRARY: ${_de_engine_crt}")
    unset(_de_box2d_crt)
endif()
unset(_de_engine_crt)

if(DE_BUILD_SANDBOX_APPS)
# --- Sandbox executable ------------------------------------------------------------
add_executable(Sandbox WIN32 ${DE_SANDBOX_SOURCES})

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_SANDBOX_SOURCES})

target_link_libraries(Sandbox PRIVATE DarkEngine SandboxGame)

if (COMMAND de_set_compiler_options)
    de_set_compiler_options(Sandbox)
endif()

set_target_properties(Sandbox PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)

de_copy_content(Sandbox)
de_host_exe(Sandbox SHADERS BAKED_RELEASE)

# --- Sandbox2D executable (side-scrolling 2D template) -----------------------------
add_executable(Sandbox2D WIN32 ${DE_SANDBOX2D_SOURCES})

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_SANDBOX2D_SOURCES})

target_link_libraries(Sandbox2D PRIVATE DarkEngine Sandbox2DGame)

if (COMMAND de_set_compiler_options)
    de_set_compiler_options(Sandbox2D)
endif()

set_target_properties(Sandbox2D PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)

de_copy_content(Sandbox2D)
de_host_exe(Sandbox2D SHADERS BAKED_RELEASE)
endif()

# --- Dear ImGui (Editor UI) --------------------------------------------------------
option(DE_ENABLE_FREETYPE "Build ImGui with FreeType (sharper UI fonts)" ON)

# FreeType and RmlUi are pinned by full commit SHA, with the tag in a comment. No GIT_SHALLOW on
# those: CMake before 4.6 rejects a commit hash with it. For an annotated tag the SHA is the
# peeled commit (git ls-remote <url> 'refs/tags/<tag>^{}'), not the tag object.
include(FetchContent)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        11b3a7c8ca23201294464c7f368614a9106af2a1 # v1.91.8-docking (peeled commit)
)
FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
    FetchContent_Populate(imgui)
endif()

set(IMGUI_SOURCES
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp
)

add_library(imgui_editor STATIC ${IMGUI_SOURCES})
target_include_directories(imgui_editor PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
# IMGUI_USE_WCHAR32 is PUBLIC so every translation unit that includes imgui.h uses a 32-bit
# ImWchar. A 16-bit ImWchar stores U+FFFD for any character above the BMP, including a
# supplementary-plane pair assembled from WM_CHAR or WM_UNICHAR. A mixed size also breaks
# ImGui struct layout.
target_compile_definitions(imgui_editor PUBLIC IMGUI_DEFINE_MATH_OPERATORS IMGUI_USE_WCHAR32)
target_link_libraries(imgui_editor PUBLIC d3d12 dxgi)
target_include_directories(imgui_editor BEFORE PRIVATE "${DE_AGILITY_INCLUDE}")

if(DE_ENABLE_FREETYPE)
    set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        freetype
        GIT_REPOSITORY https://github.com/freetype/freetype.git
        GIT_TAG        42608f77f20749dd6ddc9e0536788eaad70ea4b5 # VER-2-13-3 (peeled commit)
    )
    FetchContent_MakeAvailable(freetype)
    target_sources(imgui_editor PRIVATE ${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp)
    target_compile_definitions(imgui_editor PUBLIC IMGUI_ENABLE_FREETYPE)
    target_link_libraries(imgui_editor PUBLIC freetype)
endif()

# RmlUi is the player UI. Dear ImGui stays the editor and debug layer.
# Same exception mode as the engine: no C++ exceptions (/EHs-c- on MSVC).
# The sample DX12 backend creates its own device, so the host implements RenderInterface.
if(NOT TARGET freetype)
    set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        freetype
        GIT_REPOSITORY https://github.com/freetype/freetype.git
        GIT_TAG        42608f77f20749dd6ddc9e0536788eaad70ea4b5 # VER-2-13-3 (peeled commit)
    )
    FetchContent_MakeAvailable(freetype)
endif()
if(TARGET freetype AND NOT TARGET Freetype::Freetype)
    add_library(Freetype::Freetype ALIAS freetype)
endif()

set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_FONT_ENGINE "freetype" CACHE STRING "" FORCE)
set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
set(RMLUI_LOTTIE_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_SVG_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_HARFBUZZ_SAMPLE OFF CACHE BOOL "" FORCE)
set(RMLUI_TRACY_PROFILING OFF CACHE BOOL "" FORCE)
set(RMLUI_MATRIX_ROW_MAJOR OFF CACHE BOOL "" FORCE)
set(RMLUI_THIRDPARTY_CONTAINERS ON CACHE BOOL "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)

set(_de_rml_shared_defined FALSE)
if(DEFINED CACHE{BUILD_SHARED_LIBS} OR DEFINED BUILD_SHARED_LIBS)
    set(_de_rml_shared_before "${BUILD_SHARED_LIBS}")
    set(_de_rml_shared_defined TRUE)
endif()
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(_de_disable_freetype_find "${CMAKE_DISABLE_FIND_PACKAGE_Freetype}")
set(CMAKE_DISABLE_FIND_PACKAGE_Freetype TRUE)

set(_de_save_runtime_outdir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
set(_de_save_library_outdir "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
set(_de_save_archive_outdir "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}")

FetchContent_Declare(
    rmlui
    GIT_REPOSITORY https://github.com/mikke89/RmlUi.git
    GIT_TAG        ba95ffe8bfb6370efb2cdcca927eaad4710c5413 # 6.3
)
FetchContent_MakeAvailable(rmlui)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${_de_save_runtime_outdir}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${_de_save_library_outdir}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${_de_save_archive_outdir}")
unset(_de_save_runtime_outdir)
unset(_de_save_library_outdir)
unset(_de_save_archive_outdir)
set(CMAKE_DISABLE_FIND_PACKAGE_Freetype "${_de_disable_freetype_find}")
unset(_de_disable_freetype_find)
if(_de_rml_shared_defined)
    set(BUILD_SHARED_LIBS "${_de_rml_shared_before}" CACHE BOOL "" FORCE)
else()
    unset(BUILD_SHARED_LIBS CACHE)
endif()
unset(_de_rml_shared_defined)
unset(_de_rml_shared_before)

foreach(_de_rml_target rmlui_core rmlui_debugger rmlui)
    if(TARGET ${_de_rml_target})
        set_target_properties(${_de_rml_target} PROPERTIES FOLDER "ThirdParty")
        get_target_property(_de_rml_type ${_de_rml_target} TYPE)
        if(NOT _de_rml_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_options(${_de_rml_target} PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/EHs-c->)
            # RmlUi's bundled itlib flat_map throws std::out_of_range from at(); with this it asserts.
            target_compile_definitions(${_de_rml_target} PUBLIC ITLIB_FLAT_MAP_NO_THROW)
        endif()
        unset(_de_rml_type)
    endif()
endforeach()
unset(_de_rml_target)

# ImGui and RmlUi host sources, compiled once. MainMenu, RmlPaths, and RmlUploadPool stay in DarkEngine.
add_library(DarkUi STATIC ${DE_UI_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_UI_SOURCES})
de_engine_target_common(DarkUi)
target_link_libraries(DarkUi
    PUBLIC
        DarkEngine
        imgui_editor
        RmlUi::Core
        RmlUi::Debugger
)
set_target_properties(DarkUi PROPERTIES FOLDER "Engine")

if(DE_BUILD_SANDBOX_APPS)
target_link_libraries(Sandbox PRIVATE DarkUi)
endif()

# --- DarkEditor --------------------------------------------------------------------
# Lives here so the imgui_editor link is after add_library(imgui_editor).
add_library(DarkEditor STATIC ${DE_EDITORUI_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_EDITORUI_SOURCES})
de_engine_target_common(DarkEditor)
target_link_libraries(DarkEditor PUBLIC DarkEditorCore imgui_editor)
target_link_libraries(DarkEditor PRIVATE comdlg32)
set_target_properties(DarkEditor PROPERTIES FOLDER "Engine")

if(DE_BUILD_SANDBOX_APPS)
# --- SandboxEditor executable ------------------------------------------------------
add_executable(SandboxEditor WIN32 ${DE_EDITOR_SOURCES})

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_EDITOR_SOURCES})

target_link_libraries(SandboxEditor PRIVATE DarkEditor DarkEngine SandboxGame DarkUi comdlg32)

target_include_directories(SandboxEditor PRIVATE
    "${DE_SOURCE_DIR}/third_party"
)

if (COMMAND de_set_compiler_options)
    de_set_compiler_options(SandboxEditor)
endif()

set_target_properties(SandboxEditor PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)

de_copy_content(SandboxEditor)
de_host_exe(SandboxEditor SHADERS RUNTIME)

# --- Sandbox2DEditor executable ----------------------------------------------------
de_glob_folder(DE_SANDBOX2DEDITOR_SOURCES Sandbox2DEditor)
de_mark_ide_only(${DE_SANDBOX2DEDITOR_SOURCES})

add_executable(Sandbox2DEditor WIN32 ${DE_SANDBOX2DEDITOR_SOURCES})

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_SANDBOX2DEDITOR_SOURCES})

# EditorFileDialog.obj references GetOpenFileNameW. DarkEditor keeps comdlg32 PRIVATE.
target_link_libraries(Sandbox2DEditor PRIVATE DarkEngine Sandbox2DGame DarkEditor DarkUi comdlg32)

if (COMMAND de_set_compiler_options)
    de_set_compiler_options(Sandbox2DEditor)
endif()

set_target_properties(Sandbox2DEditor PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)

de_copy_content(Sandbox2DEditor)
de_host_exe(Sandbox2DEditor SHADERS RUNTIME)
endif()

# --- Visual Debugger executable ----------------------------------------------------
add_executable(VisualDebugger WIN32 ${DE_VISUALDEBUGGER_SOURCES})

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_VISUALDEBUGGER_SOURCES})

target_link_libraries(VisualDebugger PRIVATE DarkEngine DarkUi)

target_include_directories(VisualDebugger PRIVATE
    "${DE_SOURCE_DIR}/third_party"
)

if (COMMAND de_set_compiler_options)
    de_set_compiler_options(VisualDebugger)
endif()

set_target_properties(VisualDebugger PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)
de_host_exe(VisualDebugger SHADERS BAKED_RELEASE)

# --- Unit tests --------------------------------------------------------------------
include(cmake/GoogleTest.cmake)
if (DE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(UnitTests)
endif()

# Parent game lists call de_* after add_subdirectory. Directory-scope paths are
# invisible there. DE_DXC_EXE stays the user-overridable cache entry from Dxc.cmake.
foreach(_de_publish IN ITEMS
    DE_SHADER_SOURCE_DIR
    DE_BAKED_SHADER_DIR
    DE_BAKED_SHADER_PDB_DIR
    DE_BAKED_SHADER_DEP_DIR
    DE_SHADER_MODEL
    DE_AGILITY_BIN
    DE_AGILITY_INCLUDE
    DE_AGILITY_VERSION
    DE_AGILITY_SDK_VERSION
    DE_DXC_BIN
    DE_DXC_INCLUDE
    DE_WINPIX_DLL
    DE_WINPIX_LIB
    DE_WINPIX_INCLUDE
)
    if(DEFINED ${_de_publish})
        set(${_de_publish} "${${_de_publish}}" CACHE INTERNAL "" FORCE)
    endif()
endforeach()
unset(_de_publish)
