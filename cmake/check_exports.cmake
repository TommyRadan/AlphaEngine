# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Checks the symbols the shared engine exports, as a step after every link
# of alpha_engine_shared (see cmake/shared_engine.cmake). Run with:
#
#   LIBRARY  the shared library
#   FORMAT   elf, macho or pe
#   TOOL     what lists its exports: nm for elf and macho, dumpbin for pe
#
# The library exports what ALPHA_API marks and nothing else, and all of
# that lies in the engine's namespaces (app, assets, core, editor,
# platform, rendering_engine, runtime): a symbol outside them is a third-party
# library's or the standard library's, which the library must not export,
# and fails the check with the list of them. The check reports how many
# symbols the library exports, so a change that widens the export table
# shows in the build's output.
cmake_minimum_required(VERSION 3.22)

if(FORMAT STREQUAL "elf")
    execute_process(COMMAND "${TOOL}" -D --defined-only "${LIBRARY}"
        OUTPUT_VARIABLE listing RESULT_VARIABLE result)
elseif(FORMAT STREQUAL "macho")
    execute_process(COMMAND "${TOOL}" -g -U "${LIBRARY}"
        OUTPUT_VARIABLE listing RESULT_VARIABLE result)
elseif(FORMAT STREQUAL "pe")
    execute_process(COMMAND "${TOOL}" -nologo -exports "${LIBRARY}"
        OUTPUT_VARIABLE listing RESULT_VARIABLE result)
else()
    message(FATAL_ERROR "check_exports.cmake: unknown FORMAT '${FORMAT}'")
endif()
if(NOT result EQUAL 0)
    message(FATAL_ERROR "check_exports.cmake: '${TOOL}' could not list the exports of ${LIBRARY}")
endif()

# The engine's namespaces, as an Itanium-mangled name spells the first
# component of a nested name (<length><name>) and as an MSVC-decorated
# name spells the outermost scope (@<name>@@, or right after an
# operator's code, ??8 for operator== say, when the operator is a
# namespace's own).
set(itanium_namespaces "(3app|6assets|4core|6editor|8platform|16rendering_engine|7runtime)")
set(msvc_namespaces "(@|^\\?\\?_?[0-9A-Z])(app|assets|core|editor|platform|rendering_engine|runtime)@@")
# A function, variable, vtable (TV), typeinfo (TI) or its name (TS), guard
# variable (GV), local static (Z) or thunk (Th, Tv) in a nested name
# (N, with cv- and ref-qualifiers) of one of those namespaces.
set(itanium_engine "^_Z(Z|T[VIST]|GV|Thn?[0-9]+_|Tvn?[0-9]+_n?[0-9]+_)?N[rVKRO]*${itanium_namespaces}")
# The symbols a linker defines in every shared library.
set(linker_defined "^(_init|_fini|_edata|_end|__bss_start|__mh_dylib_header)$")

string(REPLACE "\r" "" listing "${listing}")
string(REPLACE ";" "\\;" listing "${listing}")
string(REPLACE "\n" ";" lines "${listing}")
set(total 0)
set(foreign "")
foreach(line IN LISTS lines)
    set(symbol "")
    if(FORMAT STREQUAL "pe")
        # ordinal hint RVA name, the hint and RVA in hexadecimal.
        if(line MATCHES "^ +[0-9]+ +[0-9A-Fa-f]+ +[0-9A-Fa-f]+ +([^ ]+)")
            set(symbol "${CMAKE_MATCH_1}")
        endif()
    elseif(line MATCHES "^[0-9A-Fa-f]* *[A-Za-z] +([^ ]+)$")
        set(symbol "${CMAKE_MATCH_1}")
        # Mach-O spells a C++ symbol with an underscore before its
        # Itanium-mangled name (__Z...); an nm that prints the mangled
        # name alone (_Z...) is read as it is.
        if(FORMAT STREQUAL "macho")
            string(REGEX REPLACE "^_(_Z)" "\\1" symbol "${symbol}")
        endif()
    endif()
    if(symbol STREQUAL "" OR symbol MATCHES "${linker_defined}")
        continue()
    endif()
    math(EXPR total "${total} + 1")
    if(FORMAT STREQUAL "pe")
        if(NOT symbol MATCHES "${msvc_namespaces}")
            list(APPEND foreign "${symbol}")
        endif()
    elseif(NOT symbol MATCHES "${itanium_engine}")
        list(APPEND foreign "${symbol}")
    endif()
endforeach()

get_filename_component(name "${LIBRARY}" NAME)
list(LENGTH foreign foreign_count)
if(foreign_count GREATER 0)
    list(SUBLIST foreign 0 100 shown)
    list(JOIN shown "\n  " shown)
    message(FATAL_ERROR "${name} exports ${foreign_count} symbol(s) outside the engine's namespaces, which "
                        "only ALPHA_API may export (the first 100):\n  ${shown}")
endif()
if(total EQUAL 0)
    message(FATAL_ERROR "${name} exports no symbol; '${TOOL}' listed none")
endif()
message(STATUS "${name} exports ${total} symbols, all of them the engine's")
