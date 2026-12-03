// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui.hpp
 * @brief Screen-space UI: panels and labels, the UI material, the layout helpers, and the window whose size they lay
 * out against.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <platform/window.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/panel.hpp>

namespace alpha
{
    using platform::window;
    using rendering_engine::ui_material;
    /// Panels, labels, their layout rects and anchors.
    namespace ui = rendering_engine::ui;
} // namespace alpha
