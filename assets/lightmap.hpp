// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lightmap.hpp
 * @brief A baked lightmap: the diffuse irradiance that reaches the
 *        surfaces of the meshes drawn with it, laid out by their lightmap
 *        UVs (assets/lightmap_uv.hpp), in a file a game ships.
 *
 * A lightmap is a @ref half_float_texture (assets/half_float_texture.hpp):
 * square, its levels each half the one before, every texel four half
 * floats, the first three the linear HDR light a lit material multiplies
 * its albedo by for its diffuse ambient term (the irradiance over pi, as an
 * environment's irradiance map holds it, in the units of the lights'
 * intensities) and the fourth 1 where a chart covers the texel and 0 in the
 * padding between charts. A renderable names
 * the lightmap it is drawn with and the scale and offset that place its
 * mesh's lightmap UVs in it, so several meshes share one lightmap.
 *
 * **The file** (a @c .lightmap.ktx2 asset, which the cook checks and ships
 * as it is, as @c cooked/<guid>.lightmap.ktx2) is the half float texture's
 * KTX2 file.
 */

#pragma once

#include <filesystem>

#include <assets/half_float_texture.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief A baked lightmap's levels, the sharpest first. */
    using lightmap = half_float_texture;

    /** @brief Whether @p path names a baked lightmap, by its @c .lightmap.ktx2 extension (in any case). */
    ALPHA_API bool is_lightmap_path(const std::filesystem::path& path);
} // namespace assets
