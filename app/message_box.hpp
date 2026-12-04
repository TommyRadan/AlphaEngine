// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file message_box.hpp
 * @brief Whether a run may show a failure in a modal message box.
 */

#pragma once

namespace runtime
{
    struct diagnostics_settings;
}

namespace app
{
    /**
     * @brief Whether @c app::application::run may show a failure at
     *        start-up or in the frame loop in a modal message box, from the
     *        run's resolved @p diagnostics.
     *
     * A message box blocks the process until someone dismisses it, so only
     * an interactive run shows one: not a run with a frame limit
     * (@c --frames), not one with @c --fail-on-error and not one marked
     * unattended (@c --unattended), each of which nobody is watching — a
     * smoke run under @c xvfb-run, a CI job, a tool running a project. Such
     * a run reports the failure through the log and its exit code alone.
     */
    [[nodiscard]] bool may_show_message_box(const runtime::diagnostics_settings& diagnostics) noexcept;
} // namespace app
