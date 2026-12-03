// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file debug_draw.hpp
 * @brief Immediate-mode debug geometry: lines, boxes, spheres and labels drawn into a render world for a frame or a
 * duration; nothing outside Debug builds.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <rendering_engine/debug_draw/debug_draw.hpp>

namespace alpha
{
    /// Immediate-mode debug geometry: lines, boxes, spheres, axes, grids, frusta, arrows and text.
    namespace debug_draw = rendering_engine::debug_draw;
} // namespace alpha
