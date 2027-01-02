# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# leaven_nx.ovl: its own Ultrahand overlay. Frame generation, Mako and the
# docked refresh unlock; no FPSLocker inside, so FPSLocker can be installed
# beside it, or not at all.

find_path(
    LSFG_MBEDTLS_INCLUDE_DIR mbedtls/ssl.h
    PATHS "${DEVKITPRO}/portlibs/switch/include"
    NO_DEFAULT_PATH
)
if(NOT LSFG_MBEDTLS_INCLUDE_DIR)
    message(STATUS "Skipping leaven_nx.ovl: switch-mbedtls is not installed ('(dkp-)pacman -S switch-curl switch-zlib switch-mbedtls')")
    return()
endif()

lsfg_require_libultrahand()

file(GLOB _libultra_sources CONFIGURE_DEPENDS "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libultra/source/*.cpp")
add_library(
    leaven_nx_overlay_framework STATIC
    ${_libultra_sources}
    "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libtesla/source/tesla.cpp"
    "${LSFG_LIBULTRAHAND_SOURCE_DIR}/common/cJSON.c"
)
target_include_directories(
    leaven_nx_overlay_framework
    SYSTEM PUBLIC
        "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libultra/include"
        "${LSFG_LIBULTRAHAND_SOURCE_DIR}/libtesla/include"
        "${LSFG_LIBULTRAHAND_SOURCE_DIR}/common"
        "${DEVKITPRO}/portlibs/switch/include"
)
target_compile_definitions(
    leaven_nx_overlay_framework
    PUBLIC
        UI_OVERRIDE_PATH="/config/leaven_nx/"
        APP_VERSION="${PROJECT_VERSION}"
        USING_WIDGET_DIRECTIVE=1
)
target_compile_options(leaven_nx_overlay_framework PUBLIC $<$<COMPILE_LANGUAGE:CXX>:-std=c++26> PRIVATE -w)
set_target_properties(leaven_nx_overlay_framework PROPERTIES CXX_STANDARD_REQUIRED OFF)
target_link_libraries(
    leaven_nx_overlay_framework
    PUBLIC
        curl minizip z mbedtls mbedx509 mbedcrypto
)

add_executable(leaven_nx_overlay source/main.cpp)
target_include_directories(leaven_nx_overlay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/source")
target_link_libraries(
    leaven_nx_overlay
    PRIVATE
        leaven_nx_overlay_framework
        lsfg::community
        lsfg::network
        lsfg::policy
        lsfg::profile
        lsfg::protocol
)

lsfg_add_texts(leaven_nx_overlay overlay_texts "${CMAKE_CURRENT_SOURCE_DIR}/texts")

nx_generate_nacp(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/leaven_nx.nacp"
    NAME "leaven_nx"
    AUTHOR "leaven_nx contributors"
    VERSION "${PROJECT_VERSION}"
)
nx_create_nro(
    leaven_nx_overlay_ovl
    TARGET leaven_nx_overlay
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/leaven_nx.ovl"
    NACP "${CMAKE_CURRENT_BINARY_DIR}/leaven_nx.nacp"
    NOICON
)
