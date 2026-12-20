# Copyright 2026 lsfg switch contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# A dependency's source, copied into the build tree and patched there, as
# LsfgDeko3d.cmake does for deko3d. The pinned checkout is never touched.
# Files named in NORMALIZE get LF line endings first, so the patch applies
# whatever core.autocrlf checked them out with.
function(lsfg_patched_fork out_dir name source_dir patch)
    cmake_parse_arguments(PARSE_ARGV 4 arg "" "" "NORMALIZE")
    file(SHA256 "${patch}" _hash)
    string(SUBSTRING "${_hash}" 0 16 _hash)
    set(_fork "${PROJECT_BINARY_DIR}/_deps/${name}-lsfg-${_hash}")
    set(_stamp "${_fork}/.patched")
    if(NOT EXISTS "${_stamp}")
        file(REMOVE_RECURSE "${_fork}")
        file(MAKE_DIRECTORY "${_fork}")
        file(GLOB _entries RELATIVE "${source_dir}" "${source_dir}/*")
        foreach(_entry IN LISTS _entries)
            if(NOT _entry STREQUAL ".git")
                file(COPY "${source_dir}/${_entry}" DESTINATION "${_fork}")
            endif()
        endforeach()
        foreach(_file IN LISTS arg_NORMALIZE)
            file(READ "${_fork}/${_file}" _text)
            string(REPLACE "\r\n" "\n" _text "${_text}")
            file(WRITE "${_fork}/${_file}" "${_text}")
        endforeach()
        file(READ "${patch}" _patch_text)
        string(REGEX REPLACE "^(# [^\n]*\n)+" "" _patch_text "${_patch_text}")
        string(REPLACE "\r\n" "\n" _patch_text "${_patch_text}")
        file(WRITE "${_fork}/lsfg-switch.patch" "${_patch_text}")
        find_package(Git REQUIRED QUIET)
        # The fork is inside the project's work tree, where git apply skips,
        # silently and successfully, every path outside the current
        # directory: the fork gets a repository of its own first.
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" init -q
            WORKING_DIRECTORY "${_fork}"
            RESULT_VARIABLE _result
        )
        if(NOT _result EQUAL 0)
            message(FATAL_ERROR "could not prepare ${_fork} for patching")
        endif()
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E env LC_ALL=C LANG=C LANGUAGE=C
                    "${GIT_EXECUTABLE}" apply --verbose --unidiff-zero lsfg-switch.patch
            WORKING_DIRECTORY "${_fork}"
            RESULT_VARIABLE _result
            OUTPUT_VARIABLE _output
            ERROR_VARIABLE _error
        )
        if(NOT _result EQUAL 0)
            message(FATAL_ERROR "could not apply ${patch} to ${name}: ${_error}")
        endif()
        # Every file the patch names must have been patched.
        string(REGEX MATCHALL "\n\\+\\+\\+ b/[^\n]+" _targets "\n${_patch_text}")
        if(NOT _targets)
            message(FATAL_ERROR "${patch} names no file")
        endif()
        foreach(_target IN LISTS _targets)
            string(REGEX REPLACE "^\n\\+\\+\\+ b/" "" _target "${_target}")
            string(FIND "${_error}${_output}" "Applied patch ${_target} cleanly" _found)
            if(_found EQUAL -1)
                message(FATAL_ERROR "${patch} did not patch ${_target} in ${name}: ${_error}")
            endif()
        endforeach()
        file(TOUCH "${_stamp}")
    endif()
    set(${out_dir} "${_fork}" PARENT_SCOPE)
endfunction()
