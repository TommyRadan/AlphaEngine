// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file decal.hpp
 * @brief A projected box decal: its settings, the proxy the renderer reads
 *        and the box it projects through.
 *
 * A decal is a box placed in the world that projects its textures onto
 * whatever surface lies inside it, along its forward axis, the +X axis of
 * the engine convention (core/math/math.hpp): it shines like a spot light
 * does, from its -X face toward its +X face. Its image lies in the box's
 * Y-Z plane, as a camera looking along the decal's forward sees it: the
 * image's right is the decal's -Y, its up the decal's +Z. A decal's size
 * scales the unit box ([-0.5, 0.5] on each axis) before the node's world
 * matrix places it: @ref decal_settings::size x is the depth the decal
 * reaches through, y and z the width and height of its image.
 *
 * The lit materials (the standard material) blend the decals that reach a
 * fragment into its albedo, its normal and its roughness and metalness,
 * in ascending @ref decal_settings::sort_order, before they light it, so a
 * decal lights and shadows like the surface it sits on. A decal fades out
 * where the surface turns away from it (@ref decal_settings::angle_fade_start
 * to @ref decal_settings::angle_fade_end) and with the distance from the
 * view's eye (@ref decal_settings::fade_distance_start to
 * @ref decal_settings::fade_distance_end).
 */

#pragma once

#include <cstdint>
#include <memory>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <core/pool.hpp>

namespace rendering_engine
{
    struct texture_asset;

    struct decal_proxy_tag;

    /** @brief Names a @ref decal_proxy in the @ref render_world that created it. */
    using decal_proxy_handle = core::pool_handle<decal_proxy_tag>;

    /**
     * @brief What a decal projects and how it blends: everything about a
     *        decal but its pose.
     *
     * The textures are shared assets of the asset cache; a decal without
     * one uses a constant in its place (see each map). The three maps are
     * read in the decal's own image coordinates, so their sizes need not
     * match: the renderer resamples each into its decal atlas.
     */
    struct decal_settings
    {
        /** @brief Smallest extent of a decal's box along any axis. */
        static constexpr float min_size = 1e-3f;

        // The box's extent along the decal's X (the depth it projects
        // through), Y (the image's width) and Z (the image's height), in
        // the node's units, before the node's scale.
        core::math::vec3 size{1.0f, 1.0f, 1.0f};

        // The base colour and coverage (alpha) the decal projects, sampled
        // as sRGB; without one, a constant white of full coverage, so the
        // whole box takes @ref color.
        std::shared_ptr<texture_asset> albedo_map;

        // A tangent-space normal map in the decal's image (the image's
        // right is +X, its up +Y, the glTF convention); without one the
        // decal leaves the normal alone.
        std::shared_ptr<texture_asset> normal_map;

        // A packed surface map in the glTF ORM layout: G scales
        // @ref roughness, B scales @ref metalness (R is unused); without
        // one the constants apply as they are.
        std::shared_ptr<texture_asset> surface_map;

        // Linear tint of the albedo map; its alpha is the decal's opacity,
        // which scales the coverage of every channel the decal writes.
        core::math::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};

        // How much of each channel the decal writes where it covers the
        // surface, 0 (none) to 1 (replaces it): the albedo, the normal (only
        // with a normal map) and the roughness and metalness.
        float albedo_strength{1.0f};
        float normal_strength{1.0f};
        float surface_strength{1.0f};

        // The roughness and metalness the decal writes, each scaled by the
        // surface map's channel when there is one.
        float roughness{0.8f};
        float metalness{0.0f};

        // The order decals blend in: a higher order blends over a lower
        // one; equal orders blend in the order the decals were created.
        int32_t sort_order{0};

        // The angle, in degrees, between a surface's normal and the
        // direction back toward the decal at which the decal starts to
        // fade, and the angle past which it covers nothing. Surfaces facing
        // the decal take it fully; a box's sides fade it out.
        float angle_fade_start{60.0f};
        float angle_fade_end{80.0f};

        // The distance from the view's eye to the decal's centre at which
        // the decal starts to fade, and past which it is not drawn. With
        // @ref fade_distance_end at 0 or below the decal never fades with
        // distance.
        float fade_distance_start{0.0f};
        float fade_distance_end{0.0f};

        // Whether the decal is drawn.
        bool enabled{true};
    };

    /**
     * @brief Everything the renderer reads about one decal: its settings
     *        and its box in the world.
     *
     * A plain copy owned by the @ref render_world, written by whoever
     * created it (a @c runtime::decal_component, through the world's
     * extraction step) before the frame renders; the renderer only reads
     * it. Its texture assets are shared with their creator.
     */
    struct decal_proxy
    {
        decal_settings settings{};

        // The world matrix of what places the decal (its node), and the
        // matrix that maps the unit box ([-0.5, 0.5] on each axis) onto the
        // decal's box in the world: @ref world scaled by the size. Kept in
        // step by @ref place_decal.
        core::math::mat4 world{};
        core::math::mat4 box{};

        // Whether the decal's owner is active (its node's state); a decal
        // is drawn while this and @ref decal_settings::enabled are both set.
        bool active{true};
    };

    /**
     * @brief Places @p proxy at @p world: its @ref decal_proxy::world and
     *        the box matrix its settings' size gives (each extent held to
     *        at least @ref decal_settings::min_size).
     */
    ALPHA_API void place_decal(const core::math::mat4& world, decal_proxy& proxy) noexcept;

    /** @brief The world-space box enclosing @p proxy's box. */
    ALPHA_API core::math::aabb decal_world_bounds(const decal_proxy& proxy) noexcept;
} // namespace rendering_engine
