// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/animated_instances.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace rendering_engine
{
    core::math::vec4
    make_instance_clip(const assets::animation_texture_clip& clip, float speed, float phase, bool loop) noexcept
    {
        const auto rows = static_cast<float>(std::max<uint32_t>(clip.frame_count, 1));
        const float step = clip.frame_step();
        const float rows_per_second = step > 0.0f ? speed / step : 0.0f;
        const float phase_rows = step > 0.0f ? phase / step : 0.0f;
        return core::math::vec4{static_cast<float>(clip.first_frame), loop ? rows : -rows, rows_per_second, phase_rows};
    }

    float instance_clip_row(const core::math::vec4& clip, float time) noexcept
    {
        const float last = std::abs(clip.y) - 1.0f;
        float frame = time * clip.z + clip.w;
        if (clip.y > 0.0f && last > 0.0f)
        {
            frame -= last * std::floor(frame / last);
        }
        frame = std::clamp(frame, 0.0f, std::max(last, 0.0f));
        return clip.x + frame;
    }

    instance_animation make_instance_animation(
        const assets::animation_texture& texture, std::size_t clip, float speed, float phase, bool loop) noexcept
    {
        instance_animation animation{};
        if (texture.clips.empty())
        {
            return animation;
        }
        const assets::animation_texture_clip& played = texture.clips[clip < texture.clips.size() ? clip : 0];
        animation.clip = make_instance_clip(played, speed, phase, loop);
        animation.blend_clip = animation.clip;
        animation.bounds_min = core::math::vec4{played.bounds.min, 0.0f};
        animation.bounds_max = core::math::vec4{played.bounds.max, 0.0f};
        return animation;
    }

    void blend_instance_animation(instance_animation& animation,
                                  const assets::animation_texture& texture,
                                  std::size_t clip,
                                  float speed,
                                  float phase,
                                  bool loop,
                                  float weight) noexcept
    {
        if (texture.clips.empty())
        {
            return;
        }
        const assets::animation_texture_clip& played = texture.clips[clip < texture.clips.size() ? clip : 0];
        animation.blend_clip = make_instance_clip(played, speed, phase, loop);
        animation.bounds_min = core::math::vec4{std::min(animation.bounds_min.x, played.bounds.min.x),
                                                std::min(animation.bounds_min.y, played.bounds.min.y),
                                                std::min(animation.bounds_min.z, played.bounds.min.z),
                                                std::clamp(weight, 0.0f, 1.0f)};
        animation.bounds_max = core::math::vec4{std::max(animation.bounds_max.x, played.bounds.max.x),
                                                std::max(animation.bounds_max.y, played.bounds.max.y),
                                                std::max(animation.bounds_max.z, played.bounds.max.z),
                                                animation.bounds_max.w};
    }

    void pack_animated_instances(std::span<const mesh_instance> records,
                                 std::span<const instance_animation> animations,
                                 uint32_t begin,
                                 uint32_t end,
                                 uint32_t vertex_base,
                                 std::vector<core::math::vec4>& out)
    {
        out.clear();
        end = std::min<uint32_t>(end, static_cast<uint32_t>(std::min(records.size(), animations.size())));
        if (begin >= end)
        {
            return;
        }
        constexpr std::size_t words = animated_instance_stride / sizeof(core::math::vec4);
        out.reserve(static_cast<std::size_t>(end - begin) * words);
        const float base = std::bit_cast<float>(vertex_base);
        for (uint32_t index = begin; index < end; ++index)
        {
            const mesh_instance& record = records[index];
            const instance_animation& animation = animations[index];
            for (std::size_t column = 0; column < 4; ++column)
            {
                const float* values = record.model.data() + column * 4;
                out.push_back(core::math::vec4{values[0], values[1], values[2], values[3]});
            }
            out.push_back(record.color);
            out.push_back(animation.clip);
            out.push_back(animation.blend_clip);
            out.push_back(animation.bounds_min);
            out.push_back(
                core::math::vec4{animation.bounds_max.x, animation.bounds_max.y, animation.bounds_max.z, base});
        }
    }
} // namespace rendering_engine
