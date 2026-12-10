// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_settings.hpp
 * @brief The @c ui settings section: how large UI documents are drawn and
 *        how far they keep from the edges of the display's safe area.
 */

#pragma once

namespace rendering_engine
{
    /**
     * @brief The @c ui section of the settings (@c ui.scale, @c --ui-scale,
     *        @c ALPHAENGINE_UI_SCALE; @c ui.safe_area_margin,
     *        @c --ui-safe-area-margin, @c ALPHAENGINE_UI_SAFE_AREA_MARGIN).
     *
     * A UI document's sizes are points: the runtime draws a point as the
     * display's scale (@c platform::window::display_scale) times @ref scale
     * pixels, and a widget styled @c safe-area: true keeps
     * @ref safe_area_margin points inside the display's safe area.
     */
    struct ui_settings
    {
        static constexpr float min_scale = 0.25f;
        static constexpr float max_scale = 8.0f;
        static constexpr float max_safe_area_margin = 512.0f;

        /** @brief The game's own factor on the display's scale. */
        float scale{1.0f};
        /** @brief Points a safe-area widget keeps from the safe area's edges. */
        float safe_area_margin{0.0f};
    };
} // namespace rendering_engine
