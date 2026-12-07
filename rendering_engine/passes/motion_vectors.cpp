// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/motion_vectors.hpp>

namespace rendering_engine
{
    core::math::vec2 ndc_to_uv(const core::math::vec2& ndc)
    {
        return {ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f};
    }

    core::math::vec2 clip_motion(const core::math::vec4& current_clip, const core::math::vec4& previous_clip)
    {
        const core::math::vec2 current_uv =
            ndc_to_uv({current_clip.x / current_clip.w, current_clip.y / current_clip.w});
        const core::math::vec2 previous_uv =
            ndc_to_uv({previous_clip.x / previous_clip.w, previous_clip.y / previous_clip.w});
        return {current_uv.x - previous_uv.x, current_uv.y - previous_uv.y};
    }

    core::math::mat4 camera_reprojection(const core::math::mat4& view_projection,
                                         const core::math::mat4& previous_view_projection)
    {
        return previous_view_projection * core::math::inverse(view_projection);
    }

    core::math::vec2 reprojected_motion(const core::math::mat4& reprojection,
                                        const core::math::vec2& uv,
                                        float depth,
                                        const core::math::vec2& jitter)
    {
        // uv_to_ndc, then the raster jitter undone: the surface's true
        // position on the unjittered grid.
        const core::math::vec2 ndc{uv.x * 2.0f - 1.0f - jitter.x, 1.0f - uv.y * 2.0f - jitter.y};
        const core::math::vec4 previous_clip = reprojection * core::math::vec4{ndc.x, ndc.y, depth, 1.0f};
        return clip_motion({ndc.x, ndc.y, depth, 1.0f}, previous_clip);
    }

    float view_depth(const core::math::mat4& inverse_projection, float depth)
    {
        const core::math::vec4 view = inverse_projection * core::math::vec4{0.0f, 0.0f, depth, 1.0f};
        return -view.z / view.w;
    }

    bool object_fragment_visible(float fragment_depth, float scene_depth)
    {
        return fragment_depth <= scene_depth * (1.0f + object_velocity_depth_tolerance) + object_velocity_depth_bias;
    }

    bool object_point_fragment_visible(float fragment_depth, float scene_depth)
    {
        const float slack = scene_depth * object_velocity_depth_tolerance + object_velocity_depth_bias;
        return fragment_depth <= scene_depth + slack && fragment_depth >= scene_depth - slack;
    }
} // namespace rendering_engine
