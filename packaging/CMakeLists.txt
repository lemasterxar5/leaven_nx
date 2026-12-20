# Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
# Copyright 2026 lsfg switch contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# The SD card package: copy sd-package/ to the root of the card. Never
# Lossless.dll nor its shader cache: the prepare app makes the cache on the
# console from the user's own copy.
set(sd_package_root "${CMAKE_BINARY_DIR}/sd-package")

get_target_property(prepare_nro_file lsfg_prepare_nro DKP_FILE)
get_target_property(test_pattern_nro_file lsfg_test_pattern_nro DKP_FILE)
if(NOT prepare_nro_file OR NOT test_pattern_nro_file)
    message(FATAL_ERROR "Switch NRO targets do not expose their generated files")
endif()

set(package_commands
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${sd_package_root}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${sd_package_root}/switch/lsfg-switch/cache"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${sd_package_root}/SaltySD/plugins/lsfg-switch/profiles"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${sd_package_root}/switch/.overlays"
    # Every title loads the plugin; the overlay enables it per game.
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:lsfg_plugin>" "${sd_package_root}/SaltySD/plugins/lsfg-switch.elf"
    COMMAND "${CMAKE_COMMAND}" -E copy "${prepare_nro_file}" "${sd_package_root}/switch/lsfg-switch/prepare.nro"
    COMMAND "${CMAKE_COMMAND}" -E copy "${test_pattern_nro_file}" "${sd_package_root}/switch/lsfg-switch/test-pattern.nro"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/profiles" "${sd_package_root}/SaltySD/plugins/lsfg-switch/profiles"
    COMMAND "${CMAKE_COMMAND}" -E copy "${PROJECT_SOURCE_DIR}/packaging/README.txt" "${sd_package_root}/README.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy "${PROJECT_SOURCE_DIR}/LICENSE" "${sd_package_root}/LICENSE.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md" "${sd_package_root}/THIRD_PARTY_NOTICES.md"
)
set(package_dependencies lsfg_prepare_nro lsfg_test_pattern_nro lsfg_plugin)

if(TARGET lsfg_switch_overlay_ovl)
    get_target_property(overlay_ovl_file lsfg_switch_overlay_ovl DKP_FILE)
    list(APPEND package_commands
        COMMAND "${CMAKE_COMMAND}" -E copy "${overlay_ovl_file}" "${sd_package_root}/switch/.overlays/lsfg switch.ovl")
    list(APPEND package_dependencies lsfg_switch_overlay_ovl)
endif()

if(TARGET lsfg_saltynx)
    list(APPEND package_commands
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${LSFG_SALTYNX_SDCARD}" "${sd_package_root}")
    list(APPEND package_dependencies lsfg_saltynx)
endif()

add_custom_target(
    sd-package
    ${package_commands}
    DEPENDS ${package_dependencies}
    COMMENT "Staging the lsfg switch SD card package"
    VERBATIM
)

# dist/lsfg-switch-<version>.zip, the release archive.
add_custom_target(
    dist
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PROJECT_SOURCE_DIR}/dist"
    COMMAND "${CMAKE_COMMAND}" -E tar cf "${PROJECT_SOURCE_DIR}/dist/lsfg-switch-${PROJECT_VERSION}.zip" --format=zip .
    WORKING_DIRECTORY "${sd_package_root}"
    DEPENDS sd-package
    COMMENT "Writing dist/lsfg-switch-${PROJECT_VERSION}.zip"
    VERBATIM
)
