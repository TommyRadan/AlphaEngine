// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_navigation.hpp
 * @brief Where the focus goes when it moves by direction among the
 *        widgets of the UI: the nearest widget that way.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <span>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/layout_rect.hpp>

namespace runtime
{
    /**
     * @brief The rect among @p rects the focus moves to from the one at
     *        @p from going @p direction (x right, y down; one axis): of
     *        those whose centre lies that way, the one whose near edge is
     *        nearest the start's far edge plus four times the gap between
     *        the two across the direction (0 where they overlap across it),
     *        so a move keeps to its row or column before it jumps to
     *        another. Nothing when none lies that way.
     */
    ALPHA_API std::optional<std::size_t>
    navigate_rects(std::span<const rendering_engine::ui::rect> rects, std::size_t from, core::math::vec2 direction);
} // namespace runtime
