# Merge engine content with an optional game overlay into one folder next to the exe.
#
#   cmake -DENGINE_SRC=<dir> -DDST=<dir> [-DGAME_SRC=<dir>] [-DALLOWLIST=<file>] -P cmake/MergeContent.cmake
#
# ENGINE_SRC is copied first. GAME_SRC, when set, overlays it. The same relative path
# (compared without case, as on NTFS) keeps the game bytes. A conflict that is not listed
# in the allowlist prints one warning. The allowlist is one relative path per line;
# '#' comments and blank lines are ignored. When -DALLOWLIST is omitted, GAME_SRC/override-allowlist.txt
# is used if that file exists.
#
# Unchanged files are left untouched (file(COPY_FILE ... ONLY_IF_DIFFERENT)). A file locked
# by a running exe is a warning, not a failed build. ${DST}/content.manifest.json records
# each merged relative path and its owner ("engine" or "game"). Files under DST that are no
# longer in either root are removed. env/brdf_lut_<size>_<samples>.bin (the renderer LUT
# cache) and content.manifest.json are kept.
#
# Copy, never symlink.

if(NOT DEFINED ENGINE_SRC OR NOT DEFINED DST)
    message(FATAL_ERROR "MergeContent.cmake requires -DENGINE_SRC= and -DDST=")
endif()
if(NOT EXISTS "${ENGINE_SRC}")
    message(FATAL_ERROR "MergeContent: engine content does not exist: ${ENGINE_SRC}")
endif()

if(NOT DEFINED GAME_SRC OR GAME_SRC STREQUAL "")
    set(GAME_SRC "")
elseif(NOT EXISTS "${GAME_SRC}")
    message(FATAL_ERROR "MergeContent: game content does not exist: ${GAME_SRC}")
endif()

if(NOT DEFINED ALLOWLIST)
    set(ALLOWLIST "")
    if(NOT GAME_SRC STREQUAL "" AND EXISTS "${GAME_SRC}/override-allowlist.txt")
        set(ALLOWLIST "${GAME_SRC}/override-allowlist.txt")
    endif()
elseif(NOT ALLOWLIST STREQUAL "" AND NOT EXISTS "${ALLOWLIST}")
    message(WARNING "MergeContent: allowlist does not exist: ${ALLOWLIST}")
    set(ALLOWLIST "")
endif()

file(MAKE_DIRECTORY "${DST}")

# Files under <root>, relative, '/' separators. A CMake list splits a name holding ';', so the
# pieces are joined back until the name exists, and ';' is kept as '|' (not allowed in Windows
# file names) for as long as the name sits in a list.
function(_mc_list_files out_var root)
    file(GLOB_RECURSE _raw RELATIVE "${root}" "${root}/*")
    set(_names "")
    set(_pending "")
    foreach(_part IN LISTS _raw)
        if(_pending STREQUAL "")
            set(_name "${_part}")
        else()
            set(_name "${_pending};${_part}")
        endif()
        if(EXISTS "${root}/${_name}" AND NOT IS_DIRECTORY "${root}/${_name}")
            string(REPLACE "\\" "/" _name "${_name}")
            string(REPLACE ";" "|" _name "${_name}")
            list(APPEND _names "${_name}")
            set(_pending "")
        else()
            set(_pending "${_name}")
        endif()
    endforeach()
    if(NOT _pending STREQUAL "")
        message(WARNING "MergeContent: could not read a file name under ${root} (left in place): ${_pending}")
    endif()
    set(${out_var} "${_names}" PARENT_SCOPE)
endfunction()

function(_mc_blob out_var names)
    string(JOIN "\n" _blob ${names})
    string(TOLOWER "\n${_blob}\n" _blob)
    set(${out_var} "${_blob}" PARENT_SCOPE)
endfunction()

function(_mc_in_blob out_var blob lower_name)
    string(FIND "${blob}" "\n${lower_name}\n" _pos)
    if(_pos EQUAL -1)
        set(${out_var} FALSE PARENT_SCOPE)
    else()
        set(${out_var} TRUE PARENT_SCOPE)
    endif()
endfunction()

function(_mc_json_escape out_var text)
    string(REPLACE "\\" "\\\\" text "${text}")
    string(REPLACE "\"" "\\\"" text "${text}")
    set(${out_var} "${text}" PARENT_SCOPE)
endfunction()

function(_mc_copy src_root rel_stored)
    string(REPLACE "|" ";" _rel "${rel_stored}")
    set(_src "${src_root}/${_rel}")
    set(_dst "${DST}/${_rel}")
    cmake_path(GET _dst PARENT_PATH _parent)
    if(_parent)
        file(MAKE_DIRECTORY "${_parent}")
    endif()
    file(COPY_FILE "${_src}" "${_dst}" ONLY_IF_DIFFERENT RESULT _rc)
    if(NOT _rc STREQUAL "0")
        message(WARNING "MergeContent: could not copy ${_rel} (is an exe still running?)\n${_rc}")
    endif()
endfunction()

_mc_list_files(_engine_files "${ENGINE_SRC}")
set(_game_files "")
if(NOT GAME_SRC STREQUAL "")
    _mc_list_files(_game_files "${GAME_SRC}")
endif()

if(NOT _engine_files AND NOT _game_files)
    message(WARNING "MergeContent: both content listings are empty; stale files were left in place")
    return()
endif()

_mc_blob(_engine_blob "${_engine_files}")
_mc_blob(_game_blob "${_game_files}")

set(_allow_blob "\n")
if(NOT ALLOWLIST STREQUAL "")
    file(STRINGS "${ALLOWLIST}" _allow_lines)
    foreach(_line IN LISTS _allow_lines)
        string(STRIP "${_line}" _line)
        if(_line STREQUAL "" OR _line MATCHES "^#")
            continue()
        endif()
        string(REPLACE "\\" "/" _line "${_line}")
        string(TOLOWER "${_line}" _line)
        string(APPEND _allow_blob "${_line}\n")
    endforeach()
endif()

# Rows are "<lower>\t<owner>\t<rel>". An overridden engine path is omitted; the game row keeps that path.
set(_rows "")
set(_merged_names "")
foreach(_rel IN LISTS _engine_files)
    string(TOLOWER "${_rel}" _low)
    _mc_in_blob(_overridden "${_game_blob}" "${_low}")
    if(_overridden)
        continue()
    endif()
    list(APPEND _rows "${_low}\tengine\t${_rel}")
    list(APPEND _merged_names "${_rel}")
    _mc_copy("${ENGINE_SRC}" "${_rel}")
endforeach()

foreach(_rel IN LISTS _game_files)
    string(TOLOWER "${_rel}" _low)
    _mc_in_blob(_clash "${_engine_blob}" "${_low}")
    if(_clash)
        _mc_in_blob(_allowed "${_allow_blob}" "${_low}")
        if(NOT _allowed)
            string(REPLACE "|" ";" _shown "${_rel}")
            message(WARNING "MergeContent: game overrides engine file: ${_shown}")
        endif()
    endif()
    list(APPEND _rows "${_low}\tgame\t${_rel}")
    list(APPEND _merged_names "${_rel}")
    _mc_copy("${GAME_SRC}" "${_rel}")
endforeach()

# Drop destination files neither root still has.
_mc_list_files(_dst_files "${DST}")
_mc_blob(_merged_blob "${_merged_names}")

set(_failed "")
foreach(_dst IN LISTS _dst_files)
    string(TOLOWER "${_dst}" _dst_lower)
    if(_dst_lower MATCHES "(^|/)env/brdf_lut_[0-9]+_[0-9]+\\.bin$")
        continue()
    endif()
    if(_dst_lower STREQUAL "content.manifest.json")
        continue()
    endif()
    _mc_in_blob(_keep "${_merged_blob}" "${_dst_lower}")
    if(_keep)
        continue()
    endif()
    string(REPLACE "|" ";" _name "${_dst}")
    message(STATUS "MergeContent: removing stale ${_name}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${DST}/${_name}"
        RESULT_VARIABLE _rm
        ERROR_VARIABLE _rm_err
    )
    if(NOT _rm EQUAL 0 OR EXISTS "${DST}/${_name}")
        string(APPEND _failed "\n  ${_name} ${_rm_err}")
    endif()
endforeach()
if(NOT _failed STREQUAL "")
    message(WARNING "MergeContent: could not remove every stale file${_failed}")
endif()

list(SORT _rows)
set(_json "{\n  \"files\": [")
set(_first TRUE)
foreach(_row IN LISTS _rows)
    string(REGEX MATCH "^[^\t]*\t([^\t]*)\t(.*)$" _unused "${_row}")
    set(_owner "${CMAKE_MATCH_1}")
    set(_rel "${CMAKE_MATCH_2}")
    string(REPLACE "|" ";" _rel "${_rel}")
    _mc_json_escape(_rel_json "${_rel}")
    if(_first)
        set(_first FALSE)
        string(APPEND _json "\n")
    else()
        string(APPEND _json ",\n")
    endif()
    string(APPEND _json "    {\"path\": \"${_rel_json}\", \"owner\": \"${_owner}\"}")
endforeach()
if(_first)
    string(APPEND _json "]\n}\n")
else()
    string(APPEND _json "\n  ]\n}\n")
endif()

set(_manifest_tmp "${DST}.manifest.tmp")
file(WRITE "${_manifest_tmp}" "${_json}")
file(COPY_FILE "${_manifest_tmp}" "${DST}/content.manifest.json" ONLY_IF_DIFFERENT RESULT _manifest_rc)
file(REMOVE "${_manifest_tmp}")
if(NOT _manifest_rc STREQUAL "0")
    message(WARNING "MergeContent: could not write content.manifest.json\n${_manifest_rc}")
endif()

list(LENGTH _rows _merged_count)
if(GAME_SRC STREQUAL "")
    message(STATUS "MergeContent: ${_merged_count} files, engine only -> ${DST}")
else()
    message(STATUS "MergeContent: ${_merged_count} files, engine + game -> ${DST}")
endif()
