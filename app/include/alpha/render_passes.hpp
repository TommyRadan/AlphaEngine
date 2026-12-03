// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_passes.hpp
 * @brief Render passes of a game's own: the pass interface, its place in the renderer's pass list, the frame's
 * resources, and the GPU objects a pass builds (shaders, pipelines, buffers, bind groups, render targets).
 *
 * @par Stability
 * Experimental: may change or go away in any release, without deprecation (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/pass_list.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>

namespace alpha
{
    using rendering_engine::frame_context;
    using rendering_engine::fullscreen_triangle_vertices;
    using rendering_engine::pass;
    using rendering_engine::pass_io_builder;
    using rendering_engine::pass_list;
    using rendering_engine::pass_placement;
    using rendering_engine::render_stage;
    /// The renderer's own passes, by name, to place a pass before or after.
    namespace builtin_passes = rendering_engine::builtin_passes;
    /// The frame's named resources a pass reads and writes.
    namespace frame_resources = rendering_engine::frame_resources;
    /// The GPU objects a pass builds: shaders, pipelines, buffers, bind groups, render targets.
    namespace gpu = rendering_engine::gpu;
} // namespace alpha
