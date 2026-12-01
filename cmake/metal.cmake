# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The Metal backend (rendering_engine/gpu/backend/metal/), built for Apple
# platforms only. It calls Metal through Apple's metal-cpp, a header-only
# C++ wrapper under the Apache-2.0 licence, fetched as Apple publishes it
# and checked against its SHA-256; its headers are system headers to the
# engine, like every fetched library's. alpha_rhi links the Metal,
# QuartzCore and Foundation frameworks, and ALPHAENGINE_HAS_METAL tells
# the backend dispatch (rendering_engine/gpu/factory.cpp) that the
# backend is there.

if(NOT APPLE)
    return()
endif()

set(ALPHAENGINE_METAL_CPP_URL "https://developer.apple.com/metal/cpp/files/metal-cpp_macOS15_iOS18.zip")
set(ALPHAENGINE_METAL_CPP_SHA256 "0433df1e0ab13c2b0becbd78665071e3fa28381e9714a3fce28a497892b8a184")

FetchContent_Declare(
    metal_cpp
    URL ${ALPHAENGINE_METAL_CPP_URL}
    URL_HASH SHA256=${ALPHAENGINE_METAL_CPP_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(metal_cpp)

target_include_directories(alpha_rhi SYSTEM PRIVATE ${metal_cpp_SOURCE_DIR})
target_compile_definitions(alpha_rhi PRIVATE ALPHAENGINE_HAS_METAL)
target_link_libraries(alpha_rhi PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Foundation")
