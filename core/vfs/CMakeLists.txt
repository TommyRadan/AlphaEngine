# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_core PRIVATE
    archive.cpp
    archive.hpp
    async_io.cpp
    async_io.hpp
    byte_source.cpp
    byte_source.hpp
    directory_mount.cpp
    directory_mount.hpp
    vfs.cpp
    vfs.hpp
)
