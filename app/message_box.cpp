// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/message_box.hpp>

#include <runtime/engine_settings.hpp>

namespace app
{
    bool may_show_message_box(const runtime::diagnostics_settings& diagnostics) noexcept
    {
        return diagnostics.frame_limit == 0 && !diagnostics.fail_on_error && !diagnostics.unattended;
    }
} // namespace app
