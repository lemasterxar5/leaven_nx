# Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# Verifies the properties the SaltySD loader depends on.

if(NOT EXISTS "${PLUGIN_ELF}")
    message(FATAL_ERROR "plugin ELF not found: ${PLUGIN_ELF}")
endif()

# SaltyNX 1.9.0 maps a fixed 2 MiB scratch window and reads the whole ELF into it.
file(SIZE "${PLUGIN_ELF}" plugin_size)
if(plugin_size GREATER_EQUAL 2097152)
    message(
        FATAL_ERROR
        "plugin ELF is ${plugin_size} bytes, which does not fit SaltyNX's 2 MiB loader window"
    )
endif()

# The bootstrap gives the core a 4 MiB heap. The core takes about 1 MiB of it
# and the loader a 2 MiB aligned window at its top, so the plugins share what
# lies between: 0x106000 bytes with SaltyNX 2.1.5. A plugin whose loaded
# size (bss included) reaches into the window makes the loader retry its
# mapping forever, and the game never starts. Keep under 1 MiB.
execute_process(
    COMMAND "${READELF}" --segments --wide "${PLUGIN_ELF}"
    OUTPUT_VARIABLE segments
    ERROR_QUIET
)
string(REGEX MATCHALL "LOAD +0x[0-9a-f]+ 0x([0-9a-f]+) 0x[0-9a-f]+ 0x[0-9a-f]+ 0x([0-9a-f]+)" loads "${segments}")
set(load_end 0)
foreach(entry IN LISTS loads)
    string(REGEX REPLACE "LOAD +0x[0-9a-f]+ 0x([0-9a-f]+) 0x[0-9a-f]+ 0x[0-9a-f]+ 0x([0-9a-f]+)" "\\1;\\2" pair "${entry}")
    list(GET pair 0 vaddr)
    list(GET pair 1 memsz)
    math(EXPR end "0x${vaddr} + 0x${memsz}")
    if(end GREATER load_end)
        set(load_end ${end})
    endif()
endforeach()
if(load_end EQUAL 0)
    message(FATAL_ERROR "could not read the plugin's load segments")
endif()
if(load_end GREATER 1048576)
    message(
        FATAL_ERROR
        "plugin loads as ${load_end} bytes; SaltyNX leaves plugins about 1 MiB "
        "(the loader hangs the game otherwise). Move large buffers to the game's heap."
    )
endif()

execute_process(
    COMMAND "${READELF}" --dynamic --relocs --wide "${PLUGIN_ELF}"
    OUTPUT_VARIABLE elf_info
    ERROR_QUIET
    RESULT_VARIABLE readelf_result
)

if(NOT readelf_result EQUAL 0)
    message(FATAL_ERROR "could not inspect ${PLUGIN_ELF}")
endif()

if(NOT elf_info MATCHES "SaltySDCore_fopen")
    message(
        FATAL_ERROR
        "plugin has no dynamic relocation for SaltySDCore_fopen. "
        "The loader cannot patch imports it cannot see, and every SaltySD call "
        "would jump to zero."
    )
endif()

# A null that is relative to where the plugin is loaded is not null: what
# newlib takes for a function that is there, and calls (no_syscalls.s).
if(elf_info MATCHES "R_AARCH64_RELATIV[E]? +0[\r\n]")
    message(FATAL_ERROR "plugin has a null address that would be relocated")
endif()

# The loader patches SaltySD imports and nothing else.
execute_process(
    COMMAND "${READELF}" --dyn-syms --wide "${PLUGIN_ELF}"
    OUTPUT_VARIABLE dyn_syms
    ERROR_QUIET
)

string(REGEX MATCHALL "UND ([A-Za-z_][A-Za-z0-9_]*)" undefined_syms "${dyn_syms}")

set(foreign_imports "")
foreach(entry IN LISTS undefined_syms)
    string(REGEX REPLACE "^UND " "" name "${entry}")
    if(NOT name MATCHES "^SaltySD")
        list(APPEND foreign_imports "${name}")
    endif()
endforeach()

if(foreign_imports)
    list(REMOVE_DUPLICATES foreign_imports)
    string(REPLACE ";" ", " foreign_list "${foreign_imports}")
    message(
        FATAL_ERROR
        "plugin imports symbols the SaltySD loader will not resolve: ${foreign_list}."
        "Please either link the libnx object that defines them, or define them here."
    )
endif()

execute_process(
    COMMAND "${READELF}" --syms --wide "${PLUGIN_ELF}"
    OUTPUT_VARIABLE all_syms
    ERROR_QUIET
)

if(all_syms MATCHES "newlibSetup")
    message(
        FATAL_ERROR
        "Drop the reference to newlibSetup."
    )
endif()

if(all_syms MATCHES "svcGetResourceLimit(Limit|Current|Peak)Value")
    message(
        FATAL_ERROR
        "plugin calls a privileged resource limit SVC that retail applications may not permit"
    )
endif()

if(all_syms MATCHES " sm(Initialize|GetService|Exit)(\n|$)")
    message(
        FATAL_ERROR
        "plugin links independent service manager startup instead of the borrowed host session"
    )
endif()

if(elf_info MATCHES "\\(RELR\\)")
    message(
        FATAL_ERROR
        "plugin ELF carries DT_RELR. Keep -z pack-relative-relocs out of the link."
    )
endif()

execute_process(
    COMMAND "${READELF}" --file-header --wide "${PLUGIN_ELF}"
    OUTPUT_VARIABLE header_info
    ERROR_QUIET
)

if(NOT header_info MATCHES "DYN \\(")
    message(FATAL_ERROR "plugin is not a PIE")
endif()

if(NOT header_info MATCHES "Entry point address: *0x0\n")
    message(FATAL_ERROR "plugin entry point is not at offset zero.")
endif()
