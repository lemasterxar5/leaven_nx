# Copyright 2026 lsfg switch contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# lsfg switch.ovl: FPSLocker's overlay (masagrator, used with permission),
# patched for the dock without a refresh lock, with lsfg switch's pages for
# frame generation and Mako in front. One overlay for both.

find_path(
    LSFG_CURL_INCLUDE_DIR curl/curl.h
    PATHS "${DEVKITPRO}/portlibs/switch/include"
    NO_DEFAULT_PATH
)
if(NOT LSFG_CURL_INCLUDE_DIR)
    message(STATUS "Skipping lsfg switch.ovl: switch-curl is not installed ('(dkp-)pacman -S switch-curl switch-zlib switch-mbedtls')")
    return()
endif()

include(LsfgPatchedFork)
lsfg_require_fpslocker()
lsfg_patched_fork(
    _fpslocker
    fpslocker
    "${LSFG_FPSLOCKER_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/cmake/patches/fpslocker-lsfg-switch.patch"
    NORMALIZE source/main.cpp source/Modes/Display.hpp
)

file(GLOB _fpslocker_sources CONFIGURE_DEPENDS
    "${_fpslocker}/source/*.cpp"
    "${_fpslocker}/source/*.c"
    "${_fpslocker}/source/c4/*.cpp"
    "${_fpslocker}/source/c4/yml/*.cpp"
    "${_fpslocker}/source/asmjit/arm/*.cpp"
    "${_fpslocker}/source/asmjit/core/*.cpp"
)

set(LSFG_FPSLOCKER_VERSION "3.5.1")
add_executable(lsfg_switch_overlay ${_fpslocker_sources})
target_include_directories(
    lsfg_switch_overlay
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/source"
        "${_fpslocker}/include"
        "${_fpslocker}/libs/libtesla/include"
        "${_fpslocker}/source"
        "${DEVKITPRO}/portlibs/switch/include"
)
# FPSLocker's own flags, from its Makefile.
target_compile_definitions(
    lsfg_switch_overlay
    PRIVATE
        APP_VERSION="${LSFG_FPSLOCKER_VERSION}"
        NDEBUG
        ASMJIT_EMBED
        ASMJIT_BUILD_RELEASE
        ASMJIT_NO_X86
        ASMJIT_NO_DEPRECATED
        ASMJIT_NO_ABI_NAMESPACE
        ASMJIT_NO_JIT
        ASMJIT_NO_LOGGING
        ASMJIT_NO_VALIDATION
)
target_compile_options(
    lsfg_switch_overlay
    PRIVATE
        -w
        -fno-asynchronous-unwind-tables
        -fno-unwind-tables
        $<$<COMPILE_LANGUAGE:C>:-std=gnu17>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -std=gnu++23 --embed-dir=${_fpslocker}/source>
)
set_target_properties(lsfg_switch_overlay PROPERTIES CXX_STANDARD_REQUIRED OFF)
# main.cpp reads YAML into std::string through rapidyaml's forward declaration
# only; with GCC's inlining here nothing else emits the definition.
set_source_files_properties("${_fpslocker}/source/main.cpp" PROPERTIES COMPILE_OPTIONS "-include;c4/std/string.hpp")
target_link_options(
    lsfg_switch_overlay
    PRIVATE
        -Wl,-wrap,__cxa_throw
        -Wl,-wrap,_Unwind_Resume
        -Wl,-wrap,__gxx_personality_v0
)
target_link_libraries(
    lsfg_switch_overlay
    PRIVATE
        lsfg::profile
        lsfg::protocol
        curl mbedtls mbedx509 mbedcrypto z
)

nx_generate_nacp(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg_switch.nacp"
    NAME "lsfg switch"
    AUTHOR "lsfg switch contributors, masagrator (FPSLocker)"
    VERSION "${PROJECT_VERSION}"
)
nx_create_nro(
    lsfg_switch_overlay_ovl
    TARGET lsfg_switch_overlay
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg switch.ovl"
    NACP "${CMAKE_CURRENT_BINARY_DIR}/lsfg_switch.nacp"
    NOICON
)
