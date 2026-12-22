// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file foliage_material.hpp
 * @brief The material foliage is drawn with: a plant's albedo map cut out
 *        by its alpha, lit as the standard material lights its surfaces,
 *        and swaying in the wind (shaders/materials/foliage.hlsl).
 *
 * Its instances are plain @ref material s drawing instanced geometry
 * (@c INSTANCED) cut out by the albedo map's alpha (@c ALPHA_TEST) from
 * both sides, as @ref make_foliage_material sets them up: each plant of a
 * foliage layer's cell is an instance of one draw, placed and tinted by its
 * record. It moves its vertices in the vertex stage, as the wind blows
 * them, so its shadow caster (the same source compiled with
 * @c AE_SHADOW_CASTER, which the shadow passes cast an alpha-tested,
 * instanced draw of it with) sways with it; being cut out, it stays out of
 * the depth pre-pass.
 *
 * A billboard instance (@ref foliage_material_names::billboard, the
 * impostor of a plant's far level) draws a card standing in its mesh's X-Z
 * plane, turned about the plant's up to face the camera, where the plant
 * stands at the scale it has, its yaw ignored; it sways in the wind as the
 * plant's other levels do.
 */

#pragma once

#include <memory>
#include <string_view>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace rendering_engine
{
    struct material;
    struct material_library;

    /** @brief The names the foliage template is registered under and declares its parameters and slots by. */
    namespace foliage_material_names
    {
        /**
         * @brief The template's name in the material library, which keeps
         *        clear of a game's own material graph called "foliage".
         */
        inline constexpr std::string_view template_name = "foliage_layer";

        /** @brief The plant's albedo map, sRGB, cut out where its alpha falls below the cutoff. */
        inline constexpr std::string_view albedo_map = "albedo_map";

        /** @brief The plant's tint (@c float4, linear RGB), which multiplies its albedo. */
        inline constexpr std::string_view color = "color";

        /**
         * @brief The wind (@c float4): its direction across the ground in
         *        @c xy (a unit vector), how far it leans a plant's top, in
         *        metres, in @c z, and its sways a second in @c w. A scene's
         *        wind takes the direction's place (@ref foliage_wind).
         */
        inline constexpr std::string_view wind = "wind";

        /**
         * @brief The plant (@c float4): the height up its mesh, in metres,
         *        at which it sways the full lean in @c x, the flutter across
         *        the wind at that height, in metres, in @c y, the alpha
         *        cutoff in @c z and the perceptual roughness in @c w.
         */
        inline constexpr std::string_view foliage = "foliage";

        /** @brief The template's keyword that turns an instance's card to face the camera (see the file comment). */
        inline constexpr std::string_view billboard = "FOLIAGE_BILLBOARD";
    } // namespace foliage_material_names

    /**
     * @brief The wind a foliage material sways in.
     *
     * While the scene has a wind (rendering_engine/wind/wind_field.hpp) the
     * plants sway in that one instead: along it where each stands, leaning
     * by @ref strength at 5 metres per second and in proportion below and
     * above, up to three times as far.
     */
    struct foliage_wind
    {
        /** @brief The direction it blows across the ground (X, Y); normalised when set. */
        core::math::vec2 direction{1.0f, 0.0f};

        /** @brief How far it leans a plant's top, in metres, at a plant's own scale; 0 for plants that stand still. */
        float strength{0.15f};

        /** @brief The sways a second. */
        float frequency{0.4f};
    };

    /**
     * @brief The foliage material's template descriptor, drawn in the pass
     *        whose per-frame layout is @p frame_layout (see the file
     *        comment): the standard material's vertex input, instance
     *        stream and render state, with the foliage's declarations.
     *        Device-free, so a test can validate it.
     */
    ALPHA_API material_template_descriptor foliage_material_template(gpu::bind_group_layout frame_layout);

    /**
     * @brief The foliage template @p library holds, registered from
     *        @ref foliage_material_template the first time foliage asks for
     *        it, so a game without foliage compiles none of its shaders;
     *        null, with the reason logged, when it cannot be registered.
     */
    ALPHA_API std::shared_ptr<material_template> foliage_material_template(material_library& library);

    /**
     * @brief A new instance of @p tmpl, the foliage template, set up to draw
     *        foliage: instanced, alpha-tested and double-sided, and, with
     *        @p billboard, its cards turned to face the camera.
     */
    ALPHA_API std::unique_ptr<material> make_foliage_material(const std::shared_ptr<material_template>& tmpl,
                                                              bool billboard = false);

    /** @brief Writes @p wind into @p mat, an instance of the foliage template. */
    ALPHA_API void set_foliage_wind(material& mat, const foliage_wind& wind);
} // namespace rendering_engine
