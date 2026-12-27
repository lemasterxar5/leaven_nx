# Copyright 2026 lsfg switch contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# uam has neither #include nor -D. Run as
#   cmake -DIN=<shader> -DOUT=<expanded> [-DDEFINES=<A B ...>] -P LsfgShaderExpand.cmake
# it puts each file named by a line //@include "path" (from the shader's own
# folder) in that line's place, and a #define NAME 1 for each of DEFINES
# (separated by spaces) after #version.

cmake_minimum_required(VERSION 3.24)

get_filename_component(_folder "${IN}" DIRECTORY)
file(READ "${IN}" _text)
while(_text MATCHES "\n//@include \"([^\"\n]+)\"")
    set(_line "${CMAKE_MATCH_0}")
    file(READ "${_folder}/${CMAKE_MATCH_1}" _part)
    string(REPLACE "${_line}" "\n${_part}" _text "${_text}")
endwhile()

set(_defines "")
if(DEFINES)
    string(REPLACE " " ";" _names "${DEFINES}")
    foreach(_name IN LISTS _names)
        string(APPEND _defines "#define ${_name} 1\n")
    endforeach()
endif()
if(NOT _text MATCHES "#version [0-9]+\r?\n")
    message(FATAL_ERROR "${IN} has no #version line")
endif()
set(_version "${CMAKE_MATCH_0}")
string(REPLACE "${_version}" "${_version}${_defines}" _text "${_text}")
file(WRITE "${OUT}" "${_text}")
