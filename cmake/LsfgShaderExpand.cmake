# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# uam has neither #include nor -D. Run as
#   cmake -DIN=<shader> -DOUT=<expanded> [-DDEFINES=<A B ...>] -P LsfgShaderExpand.cmake
# it puts each file named by a line //@include "path" (from the shader's own
# folder) in that line's place, and a #define NAME 1 for each of DEFINES
# (separated by spaces) after #version.
#
# With -DCPLUSPLUS=<name> what comes out is C++ for the PC tests: the same
# text in a namespace of that name, with what tests/glsl.hpp cannot give C++
# spelled its way. main() becomes a coroutine, one for each invocation: a
# barrier or a vote is where it waits for the others.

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
if(CPLUSPLUS)
    # Its lines before the code; the block of marks is the tests' own array.
    string(REGEX REPLACE "#(version|extension) [^\n]*\n" "" _text "${_text}")
    string(REGEX REPLACE "layout\\(local_size_x[^\n]*\n" "" _text "${_text}")
    string(REGEX REPLACE "layout\\(std430[^\n]*\n" "" _text "${_text}")
    string(REGEX REPLACE "layout\\([^)]*\\) uniform (writeonly )?(sampler2D|image2D)" "\\2" _text "${_text}")
    string(REGEX REPLACE "layout\\([^)]*\\) uniform " "struct " _text "${_text}")
    # A group's arrays, with their ends watched.
    string(REGEX REPLACE "shared ([a-z0-9]+) ([a-z_]+)\\[([^;]*)\\];" "static Shared<\\1, \\3> \\2;" _text "${_text}")
    string(REPLACE "shared " "static " _text "${_text}")
    # Swizzles are functions.
    string(REGEX REPLACE "\\.(xyzw|wzyx|bgra|rgb|yz)([^A-Za-z0-9_])" ".\\1()\\2" _text "${_text}")
    string(REPLACE "void main()\n{\n" "Lane main_of_lane()\n{\n    co_await Start{};\n" _text "${_text}")
    string(REPLACE " return;" " co_return;" _text "${_text}")
    string(REPLACE " barrier();" " co_await Barrier{};" _text "${_text}")
    string(REGEX REPLACE "(any|all)Invocations?ARB\\(" "co_await Vote_\\1(" _text "${_text}")
    # Several of these go into one file.
    string(REGEX MATCHALL "#define [A-Za-z0-9_]+" _macros "${_text}")
    list(REMOVE_DUPLICATES _macros)
    list(TRANSFORM _macros REPLACE "#define " "#undef ")
    list(JOIN _macros "\n" _macros)
    set(_text "namespace ${CPLUSPLUS} {\nusing namespace glsl;\n${_text}\n${_macros}\n} // namespace ${CPLUSPLUS}\n")
endif()
file(WRITE "${OUT}" "${_text}")
