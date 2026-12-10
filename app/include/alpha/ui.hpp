// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui.hpp
 * @brief Screen-space UI: panels and labels, the UI material, the layout helpers, the window whose size they lay
 * out against, and UI documents with the widgets built from them, found by name.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <platform/window.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/ui_instance.hpp>

namespace alpha
{
    using platform::window;
    using rendering_engine::ui_material;
    using runtime::instantiate_ui;
    using runtime::load_ui_document;
    using runtime::ui_instance;
    using runtime::ui_instantiate_options;
    /// Panels, labels, their layout rects and anchors, and UI documents and their widgets.
    namespace ui = rendering_engine::ui;
} // namespace alpha
