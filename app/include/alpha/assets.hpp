// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file assets.hpp
 * @brief Assets: colours, vertices, mesh data and its generators, images, the asset database that gives every asset
 * under the content root a GUID, and the asset cache that shares uploaded meshes, textures, fonts and glTF models,
 * loaded by path or by GUID.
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
