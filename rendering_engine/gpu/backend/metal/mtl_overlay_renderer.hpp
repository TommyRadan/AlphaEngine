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
    class mtl_device;

    /**
     * @brief The overlay renderer of @p device, over ImGui's Metal backend,
     *        or null in a build that does not link ImGui.
     */
    std::unique_ptr<overlay_renderer> make_overlay_renderer(mtl_device& device);
} // namespace rendering_engine::gpu::backend::metal
