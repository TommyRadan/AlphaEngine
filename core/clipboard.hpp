// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file clipboard.hpp
 * @brief The system clipboard's text, through a hook the platform fills.
 *
 * Core has no SDL, so the clipboard is a pair of functions the engine
 * installs from the platform (@c platform::install_clipboard) as it starts;
 * without them, as in the unit tests, the text lives in the process alone.
 */

#pragma once

#include <functional>
#include <string>

#include <core/export.hpp>

namespace core
{
    /** @brief How the clipboard's text is read and written. */
    struct clipboard_backend
    {
        std::function<std::string()> get;
        std::function<void(const std::string&)> set;
    };

    /** @brief Installs @p backend as the clipboard; one with an empty function goes back to the process's own text. */
    ALPHA_API void set_clipboard_backend(clipboard_backend backend);

    /** @brief The clipboard's text, UTF-8; empty when it holds none. */
    ALPHA_API std::string clipboard_text();

    /** @brief Puts @p text, UTF-8, on the clipboard. */
    ALPHA_API void set_clipboard_text(const std::string& text);
} // namespace core
