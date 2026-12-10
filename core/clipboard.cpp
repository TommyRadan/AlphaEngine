// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/clipboard.hpp>

#include <utility>

namespace core
{
    namespace
    {
        // The one clipboard of the process: the installed backend, and the text kept without one.
        struct clipboard_state
        {
            clipboard_backend backend;
            std::string text;
        };

        clipboard_state& state()
        {
            static clipboard_state instance;
            return instance;
        }
    } // namespace

    void set_clipboard_backend(clipboard_backend backend)
    {
        state().backend = std::move(backend);
    }

    std::string clipboard_text()
    {
        const clipboard_state& clipboard = state();
        return clipboard.backend.get ? clipboard.backend.get() : clipboard.text;
    }

    void set_clipboard_text(const std::string& text)
    {
        clipboard_state& clipboard = state();
        if (clipboard.backend.set)
        {
            clipboard.backend.set(text);
            return;
        }
        clipboard.text = text;
    }
} // namespace core
