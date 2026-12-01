# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Generates shaders/include/bindings.glsl and shaders/include/bindings.hlsli
# from the C++ binding table in rendering_engine/gpu/shader_bindings.hpp, so
# the header is the single owner of the numbers every side uses.
#
# Every line of the form
#     constexpr uint32_t <name> = <number>;
# becomes
#     #define BINDING_<NAME> <number>
# in both headers. An HLSL resource names its binding and group with them, as
#     [[vk::binding(BINDING_<NAME>, <group>)]]
#
# Invoked as a script (cmake -P) by shaders/CMakeLists.txt with:
#   -DINPUT=<path to shader_bindings.hpp>
#   -DOUTPUT=<path to write bindings.glsl to>
#   -DOUTPUT_HLSL=<path to write bindings.hlsli to>

if(NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR NOT DEFINED OUTPUT_HLSL)
    message(FATAL_ERROR "generate_shader_bindings.cmake needs -DINPUT=<header> -DOUTPUT=<glsl> -DOUTPUT_HLSL=<hlsli>")
endif()

file(STRINGS "${INPUT}" lines REGEX "^[ \t]*constexpr uint32_t [a-z0-9_]+ = [0-9]+;")

set(defines "")
set(count 0)
foreach(line IN LISTS lines)
    string(REGEX MATCH "constexpr uint32_t ([a-z0-9_]+) = ([0-9]+);" _ "${line}")
    if(NOT CMAKE_MATCH_1)
        continue()
    endif()
    string(TOUPPER "${CMAKE_MATCH_1}" upper)
    string(APPEND defines "#define BINDING_${upper} ${CMAKE_MATCH_2}\n")
    math(EXPR count "${count} + 1")
endforeach()

if(count EQUAL 0)
    message(FATAL_ERROR "generate_shader_bindings.cmake: no 'constexpr uint32_t name = N;' lines found in ${INPUT}")
endif()

# Writes one header, touching the file only when it changes so the embed
# step (and everything that depends on the generated registry) is not
# rebuilt needlessly.
function(write_bindings output guard)
    set(content "// Generated from rendering_engine/gpu/shader_bindings.hpp by\n")
    string(APPEND content "// cmake/generate_shader_bindings.cmake. Do not edit; change the header.\n")
    string(APPEND content "//\n")
    string(APPEND content "// Binding numbers shared by every scene pipeline. They are unique across\n")
    string(APPEND content "// all descriptor sets, so a number names one resource wherever it is\n")
    string(APPEND content "// declared.\n")
    string(APPEND content "#ifndef ${guard}\n")
    string(APPEND content "#define ${guard}\n\n")
    string(APPEND content "${defines}")
    string(APPEND content "\n#endif // ${guard}\n")

    set(existing "")
    if(EXISTS "${output}")
        file(READ "${output}" existing)
    endif()
    if(NOT existing STREQUAL content)
        file(WRITE "${output}" "${content}")
    endif()
endfunction()

write_bindings("${OUTPUT}" AE_BINDINGS_GLSL)
write_bindings("${OUTPUT_HLSL}" AE_BINDINGS_HLSLI)
