// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file morph_targets.hpp
 * @brief Morph targets (blend shapes) of CPU geometry: which geometry can be
 *        morphed, the reach of its targets, and the blend itself on the CPU,
 *        the reference the GPU's morph pass computes the same as.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <assets/mesh_data.hpp>
#include <core/math/aabb.hpp>

namespace assets
{
    /**
     * @brief Byte offsets of the normal and the tangent in a record of
     *        geometry that can be morphed (@ref morphable): where
     *        @c vertex_position_uv_normal_tangent and its skinned twin keep
     *        them. The position is at offset 0.
     */
    inline constexpr uint32_t morph_normal_offset = 20;
    inline constexpr uint32_t morph_tangent_offset = 32;

    /**
     * @brief Whether @p mesh has morph targets and can be morphed: its
     *        records are @c vertex_position_uv_normal_tangent or
     *        @c vertex_position_uv_normal_tangent_skin, and every channel of
     *        every target is empty or holds one offset per vertex.
     */
    bool morphable(const mesh_data& mesh) noexcept;

    /**
     * @brief The box of position offsets the targets of @p mesh reach with
     *        every weight between 0 and 1: per axis, the sum over the targets
     *        of their most negative offset (or 0) and of their most positive
     *        one (or 0).
     *
     * Added to the geometry's bind-pose box, it holds the morphed geometry
     * for any such weights, so culling never clips it; a weight outside that
     * range (glTF allows them) can move a vertex past it.
     *
     * @return The box, or @c std::nullopt when no target moves a position.
     */
    std::optional<core::math::aabb> morph_position_extent(const mesh_data& mesh);

    /**
     * @brief Blends the targets of @p mesh into its records: each vertex's
     *        position gains @c sum(weights[t] * positions[t]), its normal
     *        and its tangent's direction gain their offsets the same way and
     *        are normalised again (the tangent keeps its handedness).
     *
     * @p vertices receives a copy of @ref mesh_data::vertex_bytes with the
     * blend applied. A weight past the end of @p weights counts as 0, and a
     * weight of 0 adds nothing. Geometry that is not @ref morphable is
     * copied unchanged.
     */
    void apply_morph_targets(const mesh_data& mesh, std::span<const float> weights, std::vector<std::byte>& vertices);
} // namespace assets
