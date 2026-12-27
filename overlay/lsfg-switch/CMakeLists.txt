# Copyright 2026 lsfg switch contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# lsfg switch.ovl: its own Ultrahand overlay. Frame generation, Mako and the
# docked refresh unlock; no FPSLocker inside, so FPSLocker can be installed
# beside it, or not at all.

find_path(
    LSFG_MBEDTLS_INCLUDE_DIR mbedtls/ssl.h
    PATHS "${DEVKITPRO}/portlibs/switch/include"
    NO_DEFAULT_PATH
)
if(NOT LSFG_MBEDTLS_INCLUDE_DIR)
    message(STATUS "Skipping lsfg switch.ovl: switch-mbedtls is not installed ('(dkp-)pacman -S switch-curl switch-zlib switch-mbedtls')")
    return()
endif()

lsfg_require_libultrahand()

file(GLOB _libultra_sources CONFIGURE_DEPENDS "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libultra/source/*.cpp")
add_library(
    lsfg_switch_overlay_framework STATIC
    ${_libultra_sources}
    "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libtesla/source/tesla.cpp"
    "${LSFG_LIBULTRAHAND_SOURCE_DIR}/common/cJSON.c"
)
target_include_directories(
    lsfg_switch_overlay_framework
    SYSTEM PUBLIC
        "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libultra/include"
        "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libtesla/include"
        "${LSFG_LIBULTRAHAND_SOURCE_DIR}/common"
        "${DEVKITPRO}/portlibs/switch/include"
)
target_compile_definitions(
    lsfg_switch_overlay_framework
    PUBLIC
        UI_OVERRIDE_PATH="/config/lsfg-switch/"
        APP_VERSION="${PROJECT_VERSION}"
        USING_WIDGET_DIRECTIVE=1
)
target_compile_options(lsfg_switch_overlay_framework PUBLIC $<$<COMPILE_LANGUAGE:CXX>:-std=c++26> PRIVATE -w)
set_target_properties(lsfg_switch_overlay_framework PROPERTIES CXX_STANDARD_REQUIRED OFF)
target_link_libraries(
    lsfg_switch_overlay_framework
    PUBLIC
        curl minizip z mbedtls mbedx509 mbedcrypto
)

add_executable(lsfg_switch_overlay source/main.cpp)
target_include_directories(lsfg_switch_overlay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/source")
target_link_libraries(
    lsfg_switch_overlay
    PRIVATE
        lsfg_switch_overlay_framework
        lsfg::policy
        lsfg::profile
        lsfg::protocol
)

nx_generate_nacp(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg_switch.nacp"
    NAME "lsfg switch"
    AUTHOR "lsfg switch contributors"
    VERSION "${PROJECT_VERSION}"
)
nx_create_nro(
    lsfg_switch_overlay_ovl
    TARGET lsfg_switch_overlay
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg switch.ovl"
    NACP "${CMAKE_CURRENT_BINARY_DIR}/lsfg_switch.nacp"
    NOICON
)
