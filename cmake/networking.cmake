# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# yojimbo, the library behind the engine's network transport
# (ALPHAENGINE_WITH_NETWORKING, core/net): client/server connections over
# UDP with reliable-ordered and unreliable channels, messages and blocks
# fragmented across packets, packets encrypted with netcode's connect
# tokens (ChaCha20-Poly1305 from the libsodium subset it carries), timeouts,
# a network simulator (latency, jitter, loss, duplicates) and per
# connection statistics. BSD-3-Clause (its libsodium subset ISC), fetched
# from upstream and pinned by release tag.
#
# Like the audio codecs, it is only populated (SOURCE_SUBDIR names a
# directory with no CMakeLists) and built here as one static library from
# an explicit file list: yojimbo's own build sets its compile options and
# output directories for the whole directory, builds its samples and
# installs itself, none of which a game wants. It carries netcode,
# reliable, serialize, tlsf and the libsodium subset in its own tree, so
# nothing else is fetched. Linked privately into alpha_core: no yojimbo
# header reaches the engine's public headers. An offline build points
# FETCHCONTENT_SOURCE_DIR_YOJIMBO at a checkout.

FetchContent_Declare(
    yojimbo
    GIT_REPOSITORY https://github.com/mas-bandwidth/yojimbo.git
    GIT_TAG v1.9.1
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR alpha-no-cmake
    SYSTEM
)
FetchContent_MakeAvailable(yojimbo)

add_library(yojimbo STATIC
    ${yojimbo_SOURCE_DIR}/sodium/sodium.c
    ${yojimbo_SOURCE_DIR}/netcode/netcode.c
    ${yojimbo_SOURCE_DIR}/reliable/reliable.c
    ${yojimbo_SOURCE_DIR}/tlsf/tlsf.c
    ${yojimbo_SOURCE_DIR}/source/yojimbo.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_address.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_allocator.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_base_client.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_base_server.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_channel.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_client.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_config.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_connection.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_network_simulator.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_platform.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_reliable_ordered_channel.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_server.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_unreliable_unordered_channel.cpp
    ${yojimbo_SOURCE_DIR}/source/yojimbo_utils.cpp)
target_include_directories(yojimbo SYSTEM PUBLIC
    $<BUILD_INTERFACE:${yojimbo_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${yojimbo_SOURCE_DIR}>
    $<BUILD_INTERFACE:${yojimbo_SOURCE_DIR}/sodium>
    $<BUILD_INTERFACE:${yojimbo_SOURCE_DIR}/netcode>
    $<BUILD_INTERFACE:${yojimbo_SOURCE_DIR}/reliable>
    $<BUILD_INTERFACE:${yojimbo_SOURCE_DIR}/serialize>
    $<BUILD_INTERFACE:${yojimbo_SOURCE_DIR}/tlsf>)
# Vendored code: its warnings are upstream's to fix.
target_compile_options(yojimbo PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/w,-w>)
target_compile_definitions(yojimbo PRIVATE $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
# libsodium, as yojimbo bundles it, hands memcpy a null source with a length
# of 0 when a packet has no additional data, which UBSan reports though no
# byte is read: under the engine's sanitizers (ALPHAENGINE_SANITIZE) yojimbo
# builds without that one check, keeping the rest of UBSan and AddressSanitizer.
if(ALPHAENGINE_SANITIZE MATCHES "undefined")
    target_compile_options(yojimbo PRIVATE -fno-sanitize=nonnull-attribute)
endif()
if(WIN32)
    target_link_libraries(yojimbo PUBLIC ws2_32 iphlpapi)
else()
    target_link_libraries(yojimbo PUBLIC m)
endif()
target_link_libraries(alpha_core PRIVATE yojimbo)
