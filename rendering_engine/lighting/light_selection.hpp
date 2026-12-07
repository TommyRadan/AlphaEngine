// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file light_selection.hpp
 * @brief The lights one view shades with: culled against its frustum, held
 *        to a budget by relevance, and the order its shadow casters are
 *        picked in.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/frustum.hpp>
#include <core/math/sphere.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    /** @brief The most directional lights a view shades with; the rest are dropped in enable order. */
    inline constexpr uint32_t max_directional_lights = 4;

    /** @brief A shadow-casting point or spot light a view shades with, and where it was packed. */
    struct local_shadow_caster
    {
        const light_proxy* light{nullptr};

        // The light's index among the view's lights of its kind
        // (@ref view_lights::point, @ref view_lights::spot or
        // @ref view_lights::area), which is its index in the packed point,
        // spot or area range the lit shaders loop over.
        uint32_t index{0};

        // Its @ref light_relevance from the view's eye.
        float relevance{0.0f};

        // Names the light from one frame to the next (its proxy handle, see
        // @ref render_world::collect_enabled_lights), so a shadow pass can
        // keep what it gave the light the frame before.
        uint64_t key{0};
    };

    /**
     * @brief The lights one view shades with, chosen once per frame by
     *        @ref select_view_lights.
     *
     * Everything a view decides about its lights lives here, so a view
     * owns one and every pass that shades or shadows that view reads the
     * same selection: the scene pass packs it, the shadow passes pick
     * their casters from it.
     *
     * The ambient lights sum into @ref ambient. Directional lights light
     * everything, so they are not culled: the first
     * @ref max_directional_lights in enable order are kept. Point and spot
     * lights and the area lights (rect, disc and tube), the local lights, whose influence lies wholly outside the
     * view frustum are culled (@ref local_light_in_view); the rest are
     * kept in enable order while they fit the budget, so under budget a
     * camera move changes which lights are lit only by moving them in or
     * out of view. Over budget the least relevant are dropped
     * (@ref light_relevance), and the ones kept stay in enable order.
     */
    struct ALPHA_API view_lights
    {
        // The summed colour times intensity of every ambient light.
        core::math::vec3 ambient{0.0f, 0.0f, 0.0f};

        // The directional lights, in enable order, at most
        // @ref max_directional_lights.
        std::vector<const light_proxy*> directional;

        // The kept point and spot lights and area lights (rect, disc and
        // tube), each in enable order.
        std::vector<const light_proxy*> point;
        std::vector<const light_proxy*> spot;
        std::vector<const light_proxy*> area;

        // The index in @ref directional of the first shadow-casting
        // directional light, or -1 for none.
        int32_t directional_shadow_caster{-1};

        // The shadow-casting lights among @ref point, @ref spot and @ref area, the
        // most relevant first (enable order between equals): the order a
        // shadow pass picks its casters in.
        std::vector<local_shadow_caster> shadow_casters;

        // Copies of the directional lights with the atmosphere's
        // transmittance applied to their colour, which @ref directional
        // points at while an atmosphere is drawn
        // (@ref attenuate_directional_lights); empty otherwise.
        std::vector<light_proxy> attenuated;

        // Local lights enabled this frame, culled as out of view, and
        // dropped as over budget; kept = enabled - culled - dropped.
        uint32_t local_enabled{0};
        uint32_t local_culled{0};
        uint32_t local_dropped{0};

        /** @brief Empties the selection, keeping its allocations. */
        void clear() noexcept;

        /** @brief The kept local lights, point, spot and area. */
        uint32_t local_count() const noexcept
        {
            return static_cast<uint32_t>(point.size() + spot.size() + area.size());
        }

        /** @brief The first of @ref shadow_casters of kind @p type, or null. */
        const local_shadow_caster* first_shadow_caster(light_type type) const noexcept;

        // Scratch for the ranking, reused across frames.
        struct candidate
        {
            const light_proxy* light{nullptr};
            uint32_t order{0};
            float relevance{0.0f};
            uint64_t key{0};
        };
        std::vector<candidate> candidates;
    };

    /**
     * @brief A sphere bounding everything a local light can reach, or no
     *        bound for one whose reach is unbounded.
     *
     * A point light, and an area light from its centre, reach the sphere of
     * their range. A spot light reaches
     * the part of that sphere inside its outer cone, bounded by the
     * smallest of two spheres: the one through the apex and the cone's rim
     * (narrow cones), or the one on the rim (cones wider than 45 degrees).
     * A light with no range (0) is unbounded, and @p out is left alone.
     *
     * @return Whether the light is bounded.
     */
    ALPHA_API bool local_light_bounds(const light_proxy& light, core::math::sphere& out) noexcept;

    /** @brief Whether anything @p light reaches can lie inside @p view: an unbounded light always can. */
    ALPHA_API bool local_light_in_view(const light_proxy& light, const core::math::frustum& view) noexcept;

    /**
     * @brief How much @p light matters to a view whose eye is at @p eye:
     *        its power, weighed down by its distance relative to its range.
     *
     * The power is the light's luminance (Rec. 709 weights of its colour)
     * times its intensity, and for an area light, whose colour is the
     * radiance of its surface, times the area it shows: a rect's or a
     * disc's face, a tube's outline seen across its axis. A bounded light of range @c r at distance @c d
     * from the eye scores @c power * r² / (r² + d²): its full power from
     * inside its range, falling with the inverse square of the distance
     * beyond it, so a bright, wide light far away can outrank a dim one
     * close by. An unbounded light (no range) scores its full power.
     */
    ALPHA_API float light_relevance(const light_proxy& light, const core::math::vec3& eye) noexcept;

    /**
     * @brief The area an area light shows: a rect's or a disc's face, a
     *        tube's outline seen across its axis (its diameter times its
     *        length, and its caps); 0 for any other light.
     */
    ALPHA_API float area_light_shown_area(const light_proxy& light) noexcept;

    /**
     * @brief An area light's size for its shadow's penumbra: the square
     *        root of the area it shows (@ref area_light_shown_area), the side
     *        of a square of that area.
     */
    ALPHA_API float area_light_size(const light_proxy& light) noexcept;

    /**
     * @brief The cube faces an area light's shadow renders: five for a
     *        one-sided rect or disc, which lights nothing behind its face,
     *        and six for a two-sided one or a tube.
     */
    ALPHA_API uint32_t area_shadow_face_count(const light_proxy& light) noexcept;

    /**
     * @brief Selects the lights a view shades with (see @ref view_lights).
     *
     * @param lights The enabled lights, in enable order.
     * @param frustum The view's frustum, or null for no culling.
     * @param eye The view's eye position, the point relevance is measured from.
     * @param local_light_budget The most point, spot and area lights kept, together.
     * @param out Overwritten with the selection.
     * @param keys Each light's key (@ref local_shadow_caster::key), at the
     *        light's index in @p lights; empty to key each light by that
     *        index, one-based.
     */
    ALPHA_API void select_view_lights(std::span<const light_proxy* const> lights,
                                      const core::math::frustum* frustum,
                                      const core::math::vec3& eye,
                                      uint32_t local_light_budget,
                                      view_lights& out,
                                      std::span<const uint64_t> keys = {});
} // namespace rendering_engine
