// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_overlay_renderer.hpp
 * @brief The Metal device's @ref rendering_engine::gpu::overlay_renderer.
 */

#pragma once

#include <memory>

#include <rendering_engine/gpu/overlay_renderer.hpp>

namespace rendering_engine::gpu::backend::metal
{
    /**
     * @brief The overlay renderer of the Metal device, or null in a build
     *        that does not link ImGui.
     *
     * It answers ImGui's texture requests, so the context runs its frames
     * and the editor works, and records nothing: the overlay is not drawn.
     */
    std::unique_ptr<overlay_renderer> make_overlay_renderer();
} // namespace rendering_engine::gpu::backend::metal
