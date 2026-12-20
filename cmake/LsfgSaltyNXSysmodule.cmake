# Copyright 2026 lsfg switch contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# SaltyNX (masagrator, used with permission) as lsfg switch ships it: the
# pinned release with saltynx-no-dock-lock.patch, which keeps the display's
# EDID and DP link figures as status but caps nothing with them. Built with
# its own Makefile (devkitA64 and devkitARM) into the build tree.

option(LSFG_BUILD_SALTYNX "Build the patched SaltyNX for the SD card package" OFF)
if(NOT LSFG_BUILD_SALTYNX)
    return()
endif()

include(LsfgPatchedFork)
lsfg_declare_dependency(saltynx_sysmodule "https://github.com/masagrator/SaltyNX.git" "${LSFG_SALTYNX_SYSMODULE_COMMIT}" NO_BUILD_SYSTEM)
FetchContent_MakeAvailable(saltynx_sysmodule)
lsfg_patched_fork(
    _saltynx
    saltynx
    "${saltynx_sysmodule_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/cmake/patches/saltynx-no-dock-lock.patch"
    NORMALIZE saltysd_proc/source/display_refresh_rate.cpp
)
# SaltyNX's Makefiles take no spaces in their paths: build a copy elsewhere.
set(_work "${CMAKE_BINARY_DIR}/saltynx-work")
if(_work MATCHES " ")
    file(TO_CMAKE_PATH "$ENV{TEMP}" _temp)
    set(_work "${_temp}/lsfg-switch-saltynx")
endif()
set(LSFG_SALTYNX_BUILD_DIR "${_work}" CACHE PATH "Where SaltyNX is built (no spaces)")
set(LSFG_SALTYNX_SDCARD "${LSFG_SALTYNX_BUILD_DIR}/sdcard_out" CACHE INTERNAL "")

find_program(LSFG_MAKE NAMES make REQUIRED)
set(_nsp "${LSFG_SALTYNX_BUILD_DIR}/sdcard_out/atmosphere/contents/0000000000534C56/exefs.nsp")
add_custom_command(
    OUTPUT "${_nsp}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_saltynx}" "${LSFG_SALTYNX_BUILD_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E env "DEVKITPRO=${DEVKITPRO}" "${LSFG_MAKE}" -j4
    WORKING_DIRECTORY "${LSFG_SALTYNX_BUILD_DIR}"
    COMMENT "Building SaltyNX without the dock lock"
    USES_TERMINAL
    VERBATIM
)
file(MAKE_DIRECTORY "${LSFG_SALTYNX_BUILD_DIR}")
add_custom_target(lsfg_saltynx ALL DEPENDS "${_nsp}")
