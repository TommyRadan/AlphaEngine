// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file view_globals.hpp
 * @brief The per-view globals block (shaders/include/per_frame.hlsli) the
 *        scene pass uploads once per frame, and the function that packs it.
 *
 * One buffer carries everything a scene shader knows about the view it
 * renders: the camera matrices and their inverses, the camera position,
 * the viewport, the frame clock, the temporal-AA jitter with the previous
 * frame's view-projection, the scene-wide fog and the scene's wind. The
 * variable-size and
 * per-producer data (the lights, each shadow pass's matrices and maps)
 * stay in their own blocks of the same per-frame group.
 */

#pragma once

#include <cstddef>

#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/wind/wind_field.hpp>

namespace rendering_engine
{
    struct frame_context;

    // std140 mirror of the @c ViewGlobals block bound at slot 0, binding
    // @c shader_bindings::per_frame. Every member is a mat4 or a vec4, so
    // each lands on a 16-byte boundary with no padding and the C++ layout
    // matches the HLSL one byte-for-byte; the asserts below pin it. The
    // HLSL side documents the same table.
    struct view_globals
    {
        // World -> view, rigid (core::math::look_at).
        core::math::mat4 view;
        // View -> clip (core::math::perspective / ortho), carrying this
        // block's temporal-AA jitter (see @ref jitter).
        core::math::mat4 projection;
        // projection * view.
        core::math::mat4 view_projection;
        core::math::mat4 inverse_view;
        core::math::mat4 inverse_projection;
        core::math::mat4 inverse_view_projection;
        // The previous frame's unjittered view-projection of the same
        // camera, or this frame's unjittered one when there is none (first
        // camera frame, camera switch), so a reprojection through it
        // yields zero motion rather than garbage.
        core::math::mat4 prev_view_projection;
        // xyz the camera's world position, w = 1.
        core::math::vec4 camera_position;
        // xy the viewport size in pixels, zw its reciprocal (0 for a zero
        // dimension).
        core::math::vec4 viewport;
        // x seconds since the engine clock started, y this frame's delta in
        // seconds; zw unused.
        core::math::vec4 time;
        // xy the NDC jitter baked into @ref projection, zw the previous
        // frame's. Zero while temporal AA is off and in the unjittered
        // overlay twin.
        core::math::vec4 jitter;
        // rgb the fog colour, a the mode (0 none, 1 linear, 2 exp2).
        core::math::vec4 fog_color;
        // x near, y far, z density, w height-fog density (0 disables it).
        core::math::vec4 fog_params;
        // x height-fog falloff, y reference height, z the view distance
        // the analytic height fog starts at (the volumetric fog's max
        // distance while it runs, else 0); w unused.
        core::math::vec4 height_fog_params;
        // The screen-space reflections' settings for the view
        // (gpu_screen_space_reflection_params, passes/screen_space_reflections.hpp):
        // the trace, the reflection history and the lens its depths were
        // linearised with; all 0, tracing nothing, on a frame the
        // screen-space reflection pass publishes no history.
        core::math::vec4 reflection_trace;
        core::math::vec4 reflection_history;
        core::math::vec4 reflection_lens;
        // x 1 while the screen-space subsurface diffusion runs for the view
        // (subsurface_diffusion_active), when the materials with a
        // scattering profile hand it their diffuse and specular light
        // apart, else 0; yzw unused.
        core::math::vec4 subsurface;
        // The scene's wind, all zero without one (wind/wind_field.hpp,
        // shaders/include/wind.hlsli).
        wind_block wind;
        // The view's aerial perspective volume (aerial_perspective_data,
        // passes/frame_resources.hpp): x where its near slices end, y where
        // its far ones do, in kilometres, z 1 for an orthographic view, else
        // 0; all 0, which leaves every surface as it is, on a frame the
        // aerial perspective pass publishes none.
        core::math::vec4 aerial_perspective;
        // The terms the reduced lit path (render_feature::full_lit_path)
        // estimates the same air with in the volume's place; zeros with it.
        aerial_perspective_estimate aerial_estimate;
    };

    static_assert(sizeof(view_globals) == 1296,
                  "ViewGlobals is seven std140 mat4s, seventeen vec4s and the wind's block");
    static_assert(offsetof(view_globals, view) == 0);
    static_assert(offsetof(view_globals, projection) == 64);
    static_assert(offsetof(view_globals, view_projection) == 128);
    static_assert(offsetof(view_globals, inverse_view) == 192);
    static_assert(offsetof(view_globals, inverse_projection) == 256);
    static_assert(offsetof(view_globals, inverse_view_projection) == 320);
    static_assert(offsetof(view_globals, prev_view_projection) == 384);
    static_assert(offsetof(view_globals, camera_position) == 448);
    static_assert(offsetof(view_globals, viewport) == 464);
    static_assert(offsetof(view_globals, time) == 480);
    static_assert(offsetof(view_globals, jitter) == 496);
    static_assert(offsetof(view_globals, fog_color) == 512);
    static_assert(offsetof(view_globals, fog_params) == 528);
    static_assert(offsetof(view_globals, height_fog_params) == 544);
    static_assert(offsetof(view_globals, reflection_trace) == 560);
    static_assert(offsetof(view_globals, reflection_history) == 576);
    static_assert(offsetof(view_globals, reflection_lens) == 592);
    static_assert(offsetof(view_globals, subsurface) == 608);
    static_assert(offsetof(view_globals, wind) == 624);
    static_assert(offsetof(view_globals, aerial_perspective) == 1200);
    static_assert(offsetof(view_globals, aerial_estimate) == 1216);

    // The block for @p ctx's active camera, which must be non-null. With
    // @p apply_jitter the projection (and everything derived from it)
    // carries @ref frame_context::jitter and the jitter lanes report it;
    // without, the block describes the same view unjittered, as the scene
    // pass's overlay twin needs.
    view_globals make_view_globals(const frame_context& ctx, bool apply_jitter);
} // namespace rendering_engine
