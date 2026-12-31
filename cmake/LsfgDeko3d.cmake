# Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
# SPDX-License-Identifier: GPL-3.0-or-later

lsfg_require_deko3d()

set(_deko3d_patch "${PROJECT_SOURCE_DIR}/cmake/patches/deko3d-borrowed-nvmap.patch")
# deko3d's CmdBuf::clear kept only the newest control chunk of a frame and
# leaked the rest: a few KiB a frame, until the plugin's pool ran dry.
set(_deko3d_leak_patch "${PROJECT_SOURCE_DIR}/cmake/patches/deko3d-ctrl-chunk-leak.patch")
file(SHA256 "${_deko3d_patch}" _deko3d_patch_hash_a)
file(SHA256 "${_deko3d_leak_patch}" _deko3d_patch_hash_b)
string(SHA256 _deko3d_patch_hash "${_deko3d_patch_hash_a}${_deko3d_patch_hash_b}")
set(_deko3d_fork "${PROJECT_BINARY_DIR}/_deps/deko3d-lsfg-${_deko3d_patch_hash}-v5")
set(_deko3d_stamp "${_deko3d_fork}/.patched")

if(NOT EXISTS "${_deko3d_stamp}")
    file(MAKE_DIRECTORY "${_deko3d_fork}")
    file(COPY "${LSFG_DEKO3D_SOURCE_DIR}/include" DESTINATION "${_deko3d_fork}")
    file(COPY "${LSFG_DEKO3D_SOURCE_DIR}/source" DESTINATION "${_deko3d_fork}")

    file(READ "${_deko3d_patch}" _deko3d_patch_contents)
    string(
        REGEX REPLACE
        "^# Copyright[^\n]*\n# SPDX-License-Identifier:[^\n]*\n"
        ""
        _deko3d_patch_contents
        "${_deko3d_patch_contents}"
    )
    set(_deko3d_build_patch "${_deko3d_fork}/interop.patch")
    file(WRITE "${_deko3d_build_patch}" "${_deko3d_patch_contents}")

    find_package(Git REQUIRED QUIET)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" init --quiet
        WORKING_DIRECTORY "${_deko3d_fork}"
        RESULT_VARIABLE _deko3d_init_result
        ERROR_VARIABLE _deko3d_init_error
    )
    if(NOT _deko3d_init_result EQUAL 0)
        message(FATAL_ERROR "could not initialize the deko3d patch workspace: ${_deko3d_init_error}")
    endif()
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply "${_deko3d_build_patch}"
        WORKING_DIRECTORY "${_deko3d_fork}"
        RESULT_VARIABLE _deko3d_patch_result
        ERROR_VARIABLE _deko3d_patch_error
    )
    if(NOT _deko3d_patch_result EQUAL 0)
        message(FATAL_ERROR "could not apply the deko3d interop patch: ${_deko3d_patch_error}")
    endif()
    file(READ "${_deko3d_leak_patch}" _deko3d_leak_contents)
    string(
        REGEX REPLACE
        "^# Copyright[^\n]*\n# SPDX-License-Identifier:[^\n]*\n"
        ""
        _deko3d_leak_contents
        "${_deko3d_leak_contents}"
    )
    file(WRITE "${_deko3d_fork}/leak.patch" "${_deko3d_leak_contents}")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply "${_deko3d_fork}/leak.patch"
        WORKING_DIRECTORY "${_deko3d_fork}"
        RESULT_VARIABLE _deko3d_leak_result
        ERROR_VARIABLE _deko3d_leak_error
    )
    if(NOT _deko3d_leak_result EQUAL 0)
        message(FATAL_ERROR "could not apply the deko3d control chunk patch: ${_deko3d_leak_error}")
    endif()
    file(TOUCH "${_deko3d_stamp}")
endif()

# Linked ahead of deko3d: these objects stand in for deko3d's own.
# compute_wait.cpp is the project's, written with deko3d's inside.
add_library(
    lsfg_deko3d_interop
    STATIC
    "${_deko3d_fork}/source/dk_memblock.cpp"
    "${_deko3d_fork}/source/dk_cmdbuf.cpp"
    "${PROJECT_SOURCE_DIR}/runtime/deko3d/source/compute_wait.cpp"
)
add_library(lsfg::deko3d_interop ALIAS lsfg_deko3d_interop)

target_include_directories(
    lsfg_deko3d_interop
    SYSTEM
    BEFORE
    PUBLIC "${_deko3d_fork}/include"
    PRIVATE "${_deko3d_fork}/source"
)
target_include_directories(lsfg_deko3d_interop PUBLIC "${PROJECT_SOURCE_DIR}/runtime/deko3d/include")
target_compile_definitions(
    lsfg_deko3d_interop
    PRIVATE
        __DK_INTERNAL__
        $<$<CONFIG:Debug>:DEBUG=1>
        $<$<NOT:$<CONFIG:Debug>>:NDEBUG=1>
)
target_compile_options(lsfg_deko3d_interop PRIVATE -fno-rtti -fno-exceptions)
