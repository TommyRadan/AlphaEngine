// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animated_instances.hpp
 * @brief The instance records of a GPU-animated instanced draw: what each
 *        instance plays of an animation texture (assets/animation_texture.hpp),
 *        and how its records are laid out on the GPU.
 *
 * An instance of such a draw plays a clip by an animation time, which its
 * material carries (materials/animated_instance_material.hpp): its clip's
 * time is the animation time times its speed plus its phase, looping or
 * holding its last frame, and it may blend toward a second clip.
 * Its @ref instance_animation names both clips as rows of the texture
 * (@ref make_instance_clip) and the box every pose of them keeps within,
 * which the scene pass's GPU culling tests the instance by.
 * @ref instance_clip_row is the CPU twin of the vertex stage's row lookup
 * (shaders/materials/animated_instance.hlsl).
 *
 * On the GPU each instance is one 144-byte record
 * (@ref animated_instance_stride): its @ref mesh_instance, then its
 * animation, with the draw's vertex base in the last word, which a vertex
 * texture is read by (@ref pack_animated_instances).
 *
 * Device-free.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <assets/animation_texture.hpp>
#include <core/export.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/mesh_proxy.hpp>

namespace rendering_engine
{
    /**
     * @brief A clip of an animation texture as an instance record carries it:
     *        at the material's animation time @c t its own time is
     *        <tt>t * speed + phase</tt> seconds, looping or, without @p loop,
     *        held within the clip, so an instance of speed 0 holds the frame
     *        @p phase names.
     */
    ALPHA_API core::math::vec4
    make_instance_clip(const assets::animation_texture_clip& clip, float speed, float phase, bool loop) noexcept;

    /**
     * @brief The row of the animation texture @p clip, an instance record's
     *        clip, is at when the animation time is @p time: its first row
     *        plus its frame position, wrapped into the clip or clamped to it.
     *        The CPU twin of the vertex stage's lookup.
     */
    ALPHA_API float instance_clip_row(const core::math::vec4& clip, float time) noexcept;

    /**
     * @brief The animation of an instance playing clip @p clip of @p texture
     *        (see @ref make_instance_clip), its box the clip's bounds.
     *        An out-of-range clip plays the texture's first.
     */
    ALPHA_API instance_animation make_instance_animation(
        const assets::animation_texture& texture, std::size_t clip, float speed, float phase, bool loop) noexcept;

    /**
     * @brief Blends @p animation by @p weight, from 0 (its own clip alone) to
     *        1 (the second alone), toward clip @p clip of @p texture played as
     *        @ref make_instance_clip plays it, its box grown to hold both.
     */
    ALPHA_API void blend_instance_animation(instance_animation& animation,
                                            const assets::animation_texture& texture,
                                            std::size_t clip,
                                            float speed,
                                            float phase,
                                            bool loop,
                                            float weight) noexcept;

    /**
     * @brief Writes the GPU records of instances [@p begin, @p end) into
     *        @p out, replacing what it held: each instance's
     *        @ref mesh_instance, then its animation with @p vertex_base, the
     *        draw's vertex base where the device's vertex index counts it, in
     *        the last word, nine vec4s an instance.
     */
    ALPHA_API void pack_animated_instances(std::span<const mesh_instance> records,
                                           std::span<const instance_animation> animations,
                                           uint32_t begin,
                                           uint32_t end,
                                           uint32_t vertex_base,
                                           std::vector<core::math::vec4>& out);
} // namespace rendering_engine
