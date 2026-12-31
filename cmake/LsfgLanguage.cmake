# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

find_program(LSFG_PYTHON NAMES python3 python REQUIRED)

# target gets function(), the table of the translations in texts/ (a .po file
# for each language), for lsfg::language::start().
function(lsfg_add_texts target function texts)
    set(_script "${PROJECT_SOURCE_DIR}/scripts/language-tables.py")
    set(_table "${CMAKE_CURRENT_BINARY_DIR}/${function}.cpp")
    file(GLOB _files CONFIGURE_DEPENDS "${texts}/*.po")
    add_custom_command(
        OUTPUT "${_table}"
        COMMAND "${LSFG_PYTHON}" "${_script}" table --texts "${texts}" --function "${function}" --output "${_table}"
        DEPENDS "${_script}" ${_files}
        COMMENT "Making ${function}, the table of translations"
        VERBATIM
    )
    target_sources(${target} PRIVATE "${_table}")
    target_link_libraries(${target} PRIVATE lsfg::language)
endfunction()
