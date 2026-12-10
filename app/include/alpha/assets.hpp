// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file assets.hpp
 * @brief Assets: colours, vertices, mesh data and its generators, images, the asset database that gives every asset
 * under the content root a GUID, and the asset cache that shares uploaded meshes, textures, fonts and glTF models,
 * loaded by path or by GUID.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <assets/asset_database.hpp>
#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/tangent.hpp>
#include <assets/vertex.hpp>
#include <core/guid.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/content_chunks.hpp>

namespace alpha
{
    using assets::asset_database;
    using assets::color;
    using assets::color_space;
    using assets::image;
    using assets::mesh_data;
    using assets::vertex_format;
    using assets::vertex_position;
    using assets::vertex_position_color;
    using assets::vertex_position_color_normal;
    using assets::vertex_position_normal;
    using assets::vertex_position_uv;
    using assets::vertex_position_uv_normal;
    using assets::vertex_position_uv_normal_tangent;
    using core::guid;
    using rendering_engine::asset_cache;
    using rendering_engine::font_asset;
    using rendering_engine::gltf_model;
    using rendering_engine::mesh_asset;
    using rendering_engine::texture_asset;
    using runtime::chunk_mounted;
    using runtime::chunk_state;
    using runtime::content_chunks;
    using runtime::content_entitlements;
    using runtime::content_version;
    /// The shapes a mesh is generated from, and @c generate.
    namespace mesh_generators = assets::mesh_generators;
} // namespace alpha
