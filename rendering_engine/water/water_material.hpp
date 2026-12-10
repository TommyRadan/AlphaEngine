// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file water_material.hpp
 * @brief The material a water surface is drawn with: a grid moved by up to
 *        four Gerstner waves (water_waves.hpp) in its vertex stage, lit as
 *        the standard material lights its surfaces, its reflections those
 *        of the scene's environment, its reflection probes and its
 *        screen-space reflections, over the scene behind it, refracted,
 *        absorbed by its body and foaming over shallows.
 *
 * The template (@ref water_material_template) runs the standard material's
 * vertex stage and lighting (@c shaders/include/lit_vertex.hlsli,
 * @c lit_shading.hlsli) with @c shaders/materials/water.hlsl as its
 * stages; it declares the environment's parameter and texture slots, so
 * the material library binds the scene's environment on its instances.
 * Its instances draw in the transparent queue, after every opaque
 * surface, cast no shadow and read the opaque scene behind them, the copy
 * the scene pass makes of its colour and depth
 * (@ref material_template_descriptor::reads_scene_color).
 *
 * The vertex stage moves each vertex of the still surface by the waves at
 * the instance's clock (@ref set_water_clock), leaving out the waves
 * shorter than about four times the grid's spacing there, which the
 * vertex's texture coordinate's @c x holds; the fragment stage lights the
 * surface with the normal of every wave, and of a few ripples shorter
 * still, each faded out as it grows too short for the pixel.
 *
 * Over the scene behind it, the fragment stage shows that scene shifted by
 * the normal's tilt across the picture (@ref water_look::refraction), but
 * never to a surface in front of the water; dims it colour by colour by
 * what the water absorbs along the view's path through it
 * (@ref water_look::absorption), the body colour scattering back in its
 * place; and covers it in foam where the water above it is shallower than
 * @ref water_look::foam_width. Where no opaque surface lies behind it,
 * without the copy (a device without compute) and seen from below, the
 * surface blends over what lies behind it by how much its body hides (the
 * @c a of @ref water_look::body).
 */

#pragma once

#include <array>
#include <memory>
#include <string_view>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/water/water_waves.hpp>

namespace rendering_engine
{
    struct material;
    struct material_library;

    /** @brief The names the water template is registered under and declares its parameters and slots by. */
    namespace water_material_names
    {
        /** @brief The template's name in the material library. */
        inline constexpr std::string_view template_name = "water";

        /**
         * @brief Each wave (@c float4): its unit direction in @c xy, its
         *        wavenumber in @c z and its amplitude in @c w, a wavenumber
         *        of 0 for a wave turned off (@ref water_wave_term).
         */
        inline constexpr std::array<std::string_view, water_max_waves> wave{"wave0", "wave1", "wave2", "wave3"};

        /** @brief Each wave's horizontal amplitude (@c float4, a wave per component). */
        inline constexpr std::string_view wave_horizontal = "wave_horizontal";

        /**
         * @brief The water's body (@c float4): the linear colour it scatters
         *        back in @c rgb and how much of what lies behind it it hides,
         *        seen straight on without the scene behind, in @c a.
         */
        inline constexpr std::string_view body = "body";

        /**
         * @brief The surface (@c float4): its perceptual roughness in @c x,
         *        the slope of its ripples in @c y (0 for none), the
         *        wavelength of the longest, in metres, in @c z and the
         *        refraction, a share of the picture's height, in @c w.
         */
        inline constexpr std::string_view surface = "surface";

        /**
         * @brief The clock (@c float4): the seconds the waves have moved
         *        for, in @c x, and the render origin's X and Y in @c y and
         *        @c z, which the waves are evaluated at the world position
         *        with.
         */
        inline constexpr std::string_view clock = "clock";

        /** @brief What a metre of the water absorbs of each colour (@c float4, @c rgb). */
        inline constexpr std::string_view absorption = "absorption";

        /** @brief The shore's foam (@c float4): the water's depth it shows below in @c x, its strength in @c y. */
        inline constexpr std::string_view foam = "foam";
    } // namespace water_material_names

    /** @brief How a water surface looks, besides its waves; what @ref set_water_look writes to an instance. */
    struct water_look
    {
        /**
         * @brief The linear colour the water scatters back, and how much it
         *        hides seen straight on, in @c a, where the scene behind it
         *        is not known.
         */
        core::math::vec4 body{0.02f, 0.10f, 0.12f, 0.6f};

        /**
         * @brief What a metre of the water absorbs of each colour of what
         *        lies behind it: the light that comes through a path of
         *        @c d metres is @c exp(-absorption * d) of it.
         */
        core::math::vec3 absorption{0.45f, 0.09f, 0.06f};

        /**
         * @brief How far the waves shift what is seen through the water, a
         *        share of the picture's height at a surface turned fully
         *        across the view.
         */
        float refraction{0.02f};

        /** @brief The depth of the water, in metres, below which foam shows along a shore; 0 for none. */
        float foam_width{0.5f};

        /** @brief How white the foam is where the water is shallowest, 0 to 1. */
        float foam_strength{0.8f};

        /** @brief The surface's perceptual roughness. */
        float roughness{0.04f};

        /** @brief The slope of the ripples over the waves, 0 for none. */
        float ripple_strength{0.08f};

        /** @brief The wavelength of the longest ripple, in metres. */
        float ripple_wavelength{1.5f};

        friend bool operator==(const water_look&, const water_look&) = default;
    };

    /**
     * @brief The water material's template descriptor, drawn in the pass
     *        whose per-frame layout is @p frame_layout (see the file
     *        comment).
     *
     * Its instances are plain @ref material s, transparent, reading the
     * @c vertex_position_uv_normal records of a water grid
     * (water_mesh.hpp). Device-free, so a test can validate it.
     */
    ALPHA_API material_template_descriptor water_material_template(gpu::bind_group_layout frame_layout);

    /**
     * @brief The water template @p library holds, registered from
     *        @ref water_material_template the first time a water surface
     *        asks for it, so a game without water compiles none of its
     *        shaders; null, with the reason logged, when it cannot be
     *        registered.
     */
    ALPHA_API std::shared_ptr<material_template> water_material_template(material_library& library);

    /** @brief Writes @p waves' terms (@ref water_wave_terms) to the water instance @p mat. */
    ALPHA_API void set_water_waves(material& mat, const water_wave_set& waves);

    /** @brief Writes @p look to the water instance @p mat. */
    ALPHA_API void set_water_look(material& mat, const water_look& look);

    /**
     * @brief Sets the time the water instance @p mat draws its waves at, in
     *        seconds: what keeps time with them, as the bodies floating on
     *        them do, reads the same clock. @p render_origin is the origin
     *        the instance's draws are placed relative to
     *        (render_world::render_origin), so the waves stay where they are
     *        in the world when it moves.
     */
    ALPHA_API void set_water_clock(material& mat, double seconds, const core::math::dvec3& render_origin = {});
} // namespace rendering_engine
