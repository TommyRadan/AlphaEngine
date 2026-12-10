// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animated_instance_material.hpp
 * @brief The material GPU-animated instances are drawn with: a skinned
 *        mesh posed in the vertex stage from an animation texture
 *        (assets/animation_texture.hpp) by each instance's clip and time,
 *        lit as the standard material lights its surfaces
 *        (shaders/materials/animated_instance.hlsl).
 *
 * Its instances are plain @ref material s drawing instanced geometry
 * (@c INSTANCED) of the skinned vertex format, as
 * @ref make_animated_instance_material sets them up: each instance of the
 * draw is placed and tinted by its record and plays what its
 * @ref instance_animation names (animated_instances.hpp), reading its pose
 * from the animation texture bound at
 * @ref animated_instance_material_names::animation_map at the animation
 * time the material carries (@ref set_animation_time), so a crowd that
 * keeps playing writes nothing a frame but that time. A palette texture
 * skins each vertex by its joints from its two nearest rows; a vertex
 * texture (@ref animated_instance_material_names::vertices) holds every
 * vertex already skinned, read by its index. Its shadow caster (the same
 * source compiled with @c AE_SHADOW_CASTER, which the shadow passes cast
 * a GPU-animated draw with) poses the caster alike.
 *
 * The texture is read texel by texel, with no filtering and in the vertex
 * stage alone, so every backend draws it.
 */

#pragma once

#include <memory>
#include <string_view>

#include <assets/animation_texture.hpp>
#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace rendering_engine
{
    struct material;
    struct material_library;
    struct texture_asset;

    /** @brief The names the animated instance template is registered under and declares its parameters and slots by. */
    namespace animated_instance_material_names
    {
        /** @brief The template's name in the material library. */
        inline constexpr std::string_view template_name = "animated_instance";
        /** @brief The surface's albedo map, sRGB. */
        inline constexpr std::string_view albedo_map = "albedo_map";
        /** @brief The animation texture the instances are posed from (RGBA32F, read texel by texel). */
        inline constexpr std::string_view animation_map = "animation_map";
        /** @brief The surface's base colour (@c float4, linear RGB and opacity), which multiplies its albedo. */
        inline constexpr std::string_view color = "color";
        /** @brief The surface (@c float4): its perceptual roughness in @c x and its metalness in @c y. */
        inline constexpr std::string_view surface = "surface";
        /** @brief The animation (@c float4): the animation time, in seconds, in @c x, which the instances' clips play
         * by. */
        inline constexpr std::string_view animation = "animation";
        /** @brief The keyword of a vertex texture's instances, which read each vertex skinned in place of the joints.
         */
        inline constexpr std::string_view vertices = "ANIMATION_VERTICES";
    } // namespace animated_instance_material_names

    /**
     * @brief The animated instance template's descriptor, its per-frame
     *        layout @p frame_layout: the standard material's draw layout and
     *        render state over the skinned vertex format, the GPU-animated
     *        instance records (@ref animated_instance_stride) and its own
     *        declarations.
     */
    ALPHA_API material_template_descriptor animated_instance_material_template(gpu::bind_group_layout frame_layout);

    /** @brief The template @p library holds under its name, registering it the first time. */
    ALPHA_API std::shared_ptr<material_template> animated_instance_material_template(material_library& library);

    /**
     * @brief A new instance of @p tmpl drawing instances of @p texture's
     *        kind, posed from @p animation_map, its GPU texture
     *        (@c asset_cache::load_animation_texture).
     */
    ALPHA_API std::unique_ptr<material> make_animated_instance_material(const std::shared_ptr<material_template>& tmpl,
                                                                        const assets::animation_texture& texture,
                                                                        std::shared_ptr<texture_asset> animation_map);

    /** @brief Sets the animation time, in seconds, @p mat's instances play their clips by. */
    ALPHA_API void set_animation_time(material& mat, float seconds);
} // namespace rendering_engine
