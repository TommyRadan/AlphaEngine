// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui.hpp
 * @brief Screen-space UI: panels and labels, the UI material, the layout helpers, the window whose size they lay
 * out against, and UI documents with the widgets built from them, found by name.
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
#include <runtime/ui_instance.hpp>
