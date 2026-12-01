// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file debug_protocol.hpp
 * @brief The framing of the Debug Adapter Protocol, which the script
 *        debugger speaks: JSON messages, each preceded by a
 *        @c Content-Length header and a blank line.
 *
 * Separate from the debugger itself, which needs Lua, so the framing can be
 * used and tested on its own.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace runtime::scripting::dap
{
    /** @brief @p message as it goes on the wire: its header, a blank line, then its JSON. */
    std::string frame(const nlohmann::json& message);

    /**
     * @brief Cuts the messages out of a byte stream as it arrives, in
     *        whatever pieces it arrives in.
     */
    struct message_reader
    {
        /** @brief Adds @p bytes, as received, to what is waiting to be read. */
        void feed(std::string_view bytes);

        /**
         * @brief The next whole message, or @c std::nullopt when none has
         *        arrived in full yet.
         *
         * A message whose header has no @c Content-Length, or whose body is
         * not JSON, is dropped with @p error set (when given) and reading
         * goes on after it.
         */
        std::optional<nlohmann::json> next(std::string* error = nullptr);

        /** @brief The bytes received but not yet read as a message. */
        std::size_t pending() const noexcept
        {
            return m_buffer.size();
        }

    private:
        std::string m_buffer;
    };
} // namespace runtime::scripting::dap
