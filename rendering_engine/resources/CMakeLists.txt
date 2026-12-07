# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_render PRIVATE
    asset_cache.cpp
    asset_cache.hpp
    cluster_page_residency.cpp
    cluster_page_residency.hpp
    cluster_page_streamer.cpp
    cluster_page_streamer.hpp
    cluster_streaming.cpp
    cluster_streaming.hpp
    font_asset.cpp
    font_asset.hpp
    gltf_model.cpp
    gltf_model.hpp
    mesh_asset.cpp
    mesh_arena.cpp
    mesh_arena.hpp
    mesh_asset.hpp
    range_allocator.cpp
    range_allocator.hpp
    texture_asset.cpp
    texture_asset.hpp
    texture_formats.cpp
    streaming_settings.hpp
    texture_formats.hpp
    texture_residency.cpp
    texture_residency.hpp
    texture_streamer.cpp
    texture_streamer.hpp
    texture_upload.cpp
    texture_upload.hpp
    virtual_texture_residency.cpp
    virtual_texture_residency.hpp
    virtual_texture.cpp
    virtual_texture.hpp
    virtual_texturing_settings.hpp
)
