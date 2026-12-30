# cmake/DarkEngineTargets.cmake
# Layered STATIC libraries + source globs for DarkEngine6.
# Included from the root CMakeLists.txt after Version.h generation setup.
# CMAKE_CURRENT_SOURCE_DIR is the repo root (include does not change it).

# --- Collect sources via wildcards -------------------------------------------------
# CONFIGURE_DEPENDS re-scans when files are added/removed (VS / Ninja).

function(de_glob_folder out_var folder)
    file(GLOB_RECURSE _files CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.hh"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.inl"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.cxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.hlsl"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/*.natvis"
    )
    set(${out_var} "${_files}" PARENT_SCOPE)
endfunction()

function(de_glob_folders out_var)
    set(_all "")
    foreach(folder IN LISTS ARGN)
        de_glob_folder(_folder_sources "${folder}")
        list(APPEND _all ${_folder_sources})
    endforeach()
    set(${out_var} "${_all}" PARENT_SCOPE)
endfunction()

# Mark non-C/C++ sources as IDE-only (not passed to the compiler).
function(de_mark_ide_only)
    foreach(src IN LISTS ARGN)
        get_filename_component(_ext "${src}" EXT)
        string(TOLOWER "${_ext}" _ext)
        if(NOT _ext MATCHES "\\.(c|cc|cpp|cxx)$")
            set_source_files_properties("${src}" PROPERTIES HEADER_FILE_ONLY TRUE)
        endif()
        if(_ext MATCHES "\\.(hlsl|hlsli)$")
            set_source_files_properties("${src}" PROPERTIES VS_TOOL_OVERRIDE "None")
        endif()
    endforeach()
endfunction()

# Shared includes / defs / warnings for every engine layer (and the umbrella).
function(de_engine_target_common target)
    # Agility SDK headers first, so d3d12.h/d3dcommon.h are the Agility versions (cmake/AgilitySdk.cmake).
    target_include_directories(${target} BEFORE PUBLIC "${DE_AGILITY_INCLUDE}")
    target_include_directories(${target}
        PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${DE_GENERATED_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    )
    target_compile_definitions(${target}
        PUBLIC
            $<$<BOOL:${DE_ENABLE_ASSERTS}>:DE_ENABLE_ASSERTS=1>
            NOMINMAX
            WIN32_LEAN_AND_MEAN
    )
    if (COMMAND de_set_compiler_options)
        de_set_compiler_options(${target})
    endif()
endfunction()

# --- Layer folder maps -------------------------------------------------------------
# Geometry/ does not exist in-tree (only UnitTests/Geometry); omitted.
# Shaders/ source folder is empty; runtime HLSL is under content/shaders/.

set(DE_FOUNDATION_FOLDERS
    Math
    Collision
    ECS
)

# Core split: foundation-safe TUs stay out of Renderer/Network/Debug coupling.
# Application.cpp / Window.cpp / MemoryTracker.cpp live in the DarkEngine umbrella.
set(DE_FOUNDATION_CORE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/AtomicFile.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/AtomicFile.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Log.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Log.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Json.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Json.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/FrameCapture.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/FrameCapture.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Paths.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Paths.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/ContentRoots.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/ContentRoots.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/ConfinedPath.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/ConfinedPath.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/PathText.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/PathText.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/SecureRandom.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/SecureRandom.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Hmac.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Hmac.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/UUID.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/UUID.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/JobSystem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/JobSystem.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/MainThread.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/GridAt.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/TimerQueue.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/TimerQueue.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Utf16.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Utf16.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/ClockMs.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/TextSpace.h"
)

set(DE_ENGINE_CORE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Application.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Application.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/AssetPinTable.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/AssetPinTable.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/EntityPins.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/EntityPins.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Window.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Window.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/MemoryTracker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/MemoryTracker.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/UiPalette.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/AsciiSpace.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/UnpackRgba8.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Version.h.in"
)

set(DE_RENDER_FOLDERS Render)
set(DE_ASSETS_FOLDERS Assets)
set(DE_NET_FOLDERS Network)
set(DE_GAMEPLAY_FOLDERS
    Weapons
    Gameplay
    Combat
)
# The game's shader root (Game/GameShaders.h), baked beside content/shaders by de_shaders.
set(DE_GAME_SHADER_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/content/game/shaders")

# Remaining engine folders compiled by the DarkEngine umbrella only.
set(DE_ENGINE_REST_FOLDERS
    AI
    Animation
    Audio
    Media
    Character
    Debug
    Input
    Particles
    Physics
    Scene
    Sky
    Sprite
    Terrain
    Water
    Save
    Play
)

de_glob_folders(DE_FOUNDATION_SOURCES ${DE_FOUNDATION_FOLDERS})
list(APPEND DE_FOUNDATION_SOURCES ${DE_FOUNDATION_CORE_SOURCES})

de_glob_folders(DE_RENDER_SOURCES ${DE_RENDER_FOLDERS})
de_glob_folders(DE_ASSETS_SOURCES ${DE_ASSETS_FOLDERS})
de_glob_folders(DE_NET_SOURCES ${DE_NET_FOLDERS})
de_glob_folders(DE_GAMEPLAY_SOURCES ${DE_GAMEPLAY_FOLDERS})
de_glob_folders(DE_ENGINE_REST_SOURCES ${DE_ENGINE_REST_FOLDERS})
list(APPEND DE_ENGINE_REST_SOURCES ${DE_ENGINE_CORE_SOURCES})

# Engine C++ for the content database lives in ContentDb/ (not content/, which holds data
# assets, and not Content/, which is the same folder as content/ on Windows).
file(GLOB DE_CONTENT_CODE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/ContentDb/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ContentDb/*.h"
)
list(APPEND DE_ENGINE_REST_SOURCES ${DE_CONTENT_CODE_SOURCES})

# Runtime HLSL lives under content/shaders (not a Shaders/ source folder), the game's under
# DE_GAME_SHADER_ROOT. Add them to DarkEngine and SandboxGame so they appear in the VS solution;
# do not compile them.
file(GLOB_RECURSE DE_SHADER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/content/shaders/*.hlsl"
    "${CMAKE_CURRENT_SOURCE_DIR}/content/shaders/*.hlsli"
)
list(APPEND DE_ENGINE_REST_SOURCES ${DE_SHADER_SOURCES})
file(GLOB_RECURSE DE_GAME_SHADER_SOURCES CONFIGURE_DEPENDS
    "${DE_GAME_SHADER_ROOT}/*.hlsl"
    "${DE_GAME_SHADER_ROOT}/*.hlsli"
)

de_glob_folder(DE_SANDBOXGAME_SOURCES Game)
list(APPEND DE_SANDBOXGAME_SOURCES ${DE_GAME_SHADER_SOURCES})
# Not under Sandbox/, so de_glob_folder(Sandbox) does not compile these.
list(APPEND DE_SANDBOXGAME_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/SandboxPlay/SandboxPlay.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/SandboxPlay/SandboxPlay.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SandboxPlay/SandboxFrameFeatures.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/SandboxPlay/SandboxFrameFeatures.cpp"
)

de_glob_folder(DE_SANDBOX_SOURCES Sandbox)
de_glob_folder(DE_SANDBOX2D_SOURCES Sandbox2D)
de_glob_folder(DE_SANDBOX2DGAME_SOURCES Sandbox2DGame)
de_glob_folder(DE_EDITOR_SOURCES Editor)
de_glob_folder(DE_EDITORCORE_SOURCES EditorCore)
de_glob_folder(DE_EDITORUI_SOURCES EditorUi)
de_glob_folder(DE_UI_SOURCES Ui)
de_glob_folder(DE_VISUALDEBUGGER_SOURCES VisualDebugger)

# MainMenu is non-ImGui host UI (SpritePipeline); RmlPaths (path policy) and RmlUploadPool
# (upload sub-allocation) have no RmlUi dependency and are linked here so UnitTests can test
# them. Keep them out of DarkRender and compile
# it once into DarkEngine so Sandbox / Sandbox2D / UnitTests / Editor all link it without
# pulling ImGuiHost into targets that do not use Dear ImGui.
# Other Ui/*.cpp (ImGuiHost, ImGuiGameChrome, ImGuiWidgets) stay in DE_UI_SOURCES and link
# only into Editor, Sandbox, and VisualDebugger.
set(DE_MAINMENU_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/Ui/MainMenu.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Ui/MainMenu.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Ui/RmlPaths.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Ui/RmlPaths.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Ui/RmlUploadPool.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Ui/RmlUploadPool.h"
)
list(REMOVE_ITEM DE_UI_SOURCES ${DE_MAINMENU_SOURCES})
list(APPEND DE_ENGINE_REST_SOURCES ${DE_MAINMENU_SOURCES})

list(APPEND DE_EDITOR_SOURCES ${DE_UI_SOURCES})
list(APPEND DE_VISUALDEBUGGER_SOURCES ${DE_UI_SOURCES})

de_mark_ide_only(
    ${DE_FOUNDATION_SOURCES}
    ${DE_RENDER_SOURCES}
    ${DE_ASSETS_SOURCES}
    ${DE_NET_SOURCES}
    ${DE_GAMEPLAY_SOURCES}
    ${DE_ENGINE_REST_SOURCES}
    ${DE_SANDBOXGAME_SOURCES}
    ${DE_SANDBOX2DGAME_SOURCES}
    ${DE_SANDBOX_SOURCES}
    ${DE_SANDBOX2D_SOURCES}
    ${DE_EDITOR_SOURCES}
    ${DE_EDITORCORE_SOURCES}
    ${DE_EDITORUI_SOURCES}
    ${DE_VISUALDEBUGGER_SOURCES}
)

# Compiler options helper (used by de_engine_target_common and host exes).
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CompilerOptions.cmake")
    include(cmake/CompilerOptions.cmake)
endif()

include(cmake/WinPixEventRuntime.cmake)
include(cmake/AgilitySdk.cmake)
include(cmake/Dxc.cmake)
include(cmake/D3D12MA.cmake)
include(cmake/ShaderBake.cmake)
de_add_shader_root("${DE_GAME_SHADER_ROOT}")
include(cmake/HostExe.cmake)

# --- Layered engine libraries ------------------------------------------------------
# Target graph (STATIC; each .cpp compiled exactly once):
#
#   DarkFoundation  (Math, Collision, ECS, foundation Core)
#        ^
#        |-- DarkAssets    (Assets/*; WIC decode via windowscodecs + ole32)
#        |        ^
#        |        `-- DarkRender  (Render/* + D3D12 stack; PUBLIC-links DarkAssets)
#        |
#        |-- DarkNet       (Network/*; PRIVATE ws2_32)
#        `-- DarkGameplay  (Weapons/* + Gameplay/* + Combat/*; PUBLIC Foundation)
#
#   DarkEngine umbrella PUBLIC-links all layers and compiles the rest
#   (AI Animation Audio Character Debug Input Media Particles Scene Sky Sprite
#    Terrain Water + Application/Window/MemoryTracker + content shaders).
#   SandboxGame compiles Game/* plus the listed SandboxPlay sources and lists
#   content/game/shaders. It PRIVATE-links DarkEngine. DarkEngine does not
#   link SandboxGame.
#   Sandbox2DGame compiles Sandbox2DGame/*. It PRIVATE-links DarkEngine. The root
#   CMakeLists PRIVATE-links box2d after that target exists. DarkEngine does not
#   link Sandbox2DGame. Sandbox2D links Sandbox2DGame instead of box2d.
#
#   Assets headers include Animation types; Animation/*.cpp stay in DarkEngine.
#   Gameplay/HealthPack includes Character/Health; ProjectileWeapon includes
#   Audio/Particles. Those .cpp stay in DarkEngine — unresolved symbols in
#   DarkAssets / DarkGameplay resolve at final link.
#
#   DarkEditorCore links DarkFoundation only and must not see imgui.
#   DarkEditor links DarkEditorCore and imgui_editor. Only editor exes
#   link DarkEditor. UnitTests does not link DarkEditor.

add_library(DarkFoundation STATIC ${DE_FOUNDATION_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_FOUNDATION_SOURCES})
de_engine_target_common(DarkFoundation)
# IO workers call CoInitializeEx. Final exes also link ole32 via DarkEngine.
# Core/SecureRandom calls BCryptGenRandom; Core/Hmac calls BCryptHash.
target_link_libraries(DarkFoundation PRIVATE ole32 bcrypt)
set_target_properties(DarkFoundation PROPERTIES FOLDER "Engine")

add_library(DarkAssets STATIC ${DE_ASSETS_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_ASSETS_SOURCES})
de_engine_target_common(DarkAssets)
target_link_libraries(DarkAssets
    PUBLIC
        DarkFoundation
        windowscodecs
        ole32
)
set_target_properties(DarkAssets PROPERTIES FOLDER "Engine")

add_library(DarkRender STATIC ${DE_RENDER_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_RENDER_SOURCES})
de_engine_target_common(DarkRender)
target_link_libraries(DarkRender
    PUBLIC
        DarkFoundation
        DarkAssets
        d3d12
        dxgi
        dxguid
        d3dcompiler
)
# D3D12MA (cmake/D3D12MA.cmake) backs Render/GpuAllocator; PRIVATE, only GpuAllocator.cpp includes it.
target_link_libraries(DarkRender PRIVATE D3D12MA)
# dxcapi.h for Render/ShaderDxc.cpp. DXC itself is loaded at runtime (no import library).
target_include_directories(DarkRender PRIVATE "${DE_DXC_INCLUDE}")
if(DE_ENABLE_GPU_MARKERS)
    target_compile_definitions(DarkRender PRIVATE DE_GPU_MARKERS=1)
    target_include_directories(DarkRender PRIVATE
        "${DE_WINPIX_INCLUDE}"
        "${CMAKE_SOURCE_DIR}/third_party/nvtx/include"
    )
    # PUBLIC so the import library reaches Sandbox / Editor / UnitTests.
    # A STATIC library does not absorb a DLL import lib on its own.
    target_link_libraries(DarkRender PUBLIC "${DE_WINPIX_LIB}")
else()
    target_compile_definitions(DarkRender PRIVATE DE_GPU_MARKERS=0)
endif()
set_target_properties(DarkRender PROPERTIES FOLDER "Engine")

add_library(DarkNet STATIC ${DE_NET_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_NET_SOURCES})
de_engine_target_common(DarkNet)
target_link_libraries(DarkNet
    PUBLIC
        DarkFoundation
    PRIVATE
        # UDP/TCP sockets. PRIVATE on this STATIC lib still propagates to
        # dependents at final link (CMake 3.13+).
        ws2_32
)
set_target_properties(DarkNet PROPERTIES FOLDER "Engine")

add_library(DarkGameplay STATIC ${DE_GAMEPLAY_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_GAMEPLAY_SOURCES})
de_engine_target_common(DarkGameplay)
target_link_libraries(DarkGameplay
    PUBLIC
        DarkFoundation
)
set_target_properties(DarkGameplay PROPERTIES FOLDER "Engine")

add_library(DarkEngine STATIC ${DE_ENGINE_REST_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_ENGINE_REST_SOURCES})
de_engine_target_common(DarkEngine)

target_sources(DarkEngine PRIVATE "${DE_GENERATED_DIR}/Core/Version.h")
set_source_files_properties("${DE_GENERATED_DIR}/Core/Version.h" PROPERTIES HEADER_FILE_ONLY TRUE)
source_group("generated" FILES "${DE_GENERATED_DIR}/Core/Version.h")

# Media/LoadingScreen.cpp includes the generated splash shader bytes (cmake/ShaderBake.cmake).
target_sources(DarkEngine PRIVATE "${DE_LOADING_SCREEN_SHADERS_H}")
set_source_files_properties("${DE_LOADING_SCREEN_SHADERS_H}" PROPERTIES HEADER_FILE_ONLY TRUE)
source_group("generated" FILES "${DE_LOADING_SCREEN_SHADERS_H}")

target_link_libraries(DarkEngine
    PUBLIC
        DarkFoundation
        DarkRender
        DarkAssets
        DarkNet
        DarkGameplay
        xinput
        xaudio2
        ole32
    PRIVATE
        psapi
        mfplat
        mfreadwrite
        mfuuid
        d3d11
)

# Box3D is added in the root CMakeLists after this file. Root appends
# target_link_libraries(DarkEngine PRIVATE box3d::box3d).
set_target_properties(DarkEngine PROPERTIES FOLDER "Engine")

add_library(SandboxGame STATIC ${DE_SANDBOXGAME_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_SANDBOXGAME_SOURCES})
de_engine_target_common(SandboxGame)
target_link_libraries(SandboxGame PRIVATE DarkEngine)
set_target_properties(SandboxGame PROPERTIES FOLDER "Engine")

add_library(Sandbox2DGame STATIC ${DE_SANDBOX2DGAME_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_SANDBOX2DGAME_SOURCES})
de_engine_target_common(Sandbox2DGame)
# box2d/box2d.h is included by Sandbox2DSim.h. PRIVATE box2d (root CMakeLists) does not
# publish that include directory to Sandbox2D.
target_include_directories(Sandbox2DGame PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/box2d/include")
target_link_libraries(Sandbox2DGame PRIVATE DarkEngine)
set_target_properties(Sandbox2DGame PROPERTIES FOLDER "Engine")

add_library(DarkEditorCore STATIC ${DE_EDITORCORE_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_EDITORCORE_SOURCES})
de_engine_target_common(DarkEditorCore)
target_link_libraries(DarkEditorCore PRIVATE DarkFoundation)
set_target_properties(DarkEditorCore PROPERTIES FOLDER "Engine")
