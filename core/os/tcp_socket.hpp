// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file tcp_socket.hpp
 * @brief A minimal TCP listener and connection for local tool protocols.
 *
 * What a tool that talks to an editor over a local port needs — the script
 * debugger's Debug Adapter Protocol server, say — and nothing more: listen
 * on a port, accept a client, send bytes and receive what has arrived,
 * each wait bounded by a timeout. POSIX sockets on Linux and macOS, Winsock
 * on Windows. Not thread-safe: one thread uses a socket at a time.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace core::os
{
    /** @brief One end of an established TCP connection; move-only, closed on destruction. */
    struct tcp_connection
    {
        tcp_connection() noexcept = default;
        ~tcp_connection();

        tcp_connection(const tcp_connection&) = delete;
        tcp_connection& operator=(const tcp_connection&) = delete;
        tcp_connection(tcp_connection&& other) noexcept;
        tcp_connection& operator=(tcp_connection&& other) noexcept;

        /** @brief Whether the connection is open (not closed here, and not found closed by the peer). */
        bool is_open() const noexcept
        {
            return m_socket != k_invalid;
        }

        /** @brief Sends all of @p bytes, blocking until they are handed to the OS; false, closing it, on failure. */
        bool send(std::string_view bytes);

        /**
         * @brief Appends to @p out what has arrived, waiting at most
         *        @p timeout_ms milliseconds for the first byte (0 does not
         *        wait); false, closing the connection, once the peer has
         *        closed it or it failed.
         */
        bool receive(std::string& out, int timeout_ms);

        /** @brief Closes the connection; a no-op when it is closed. */
        void close() noexcept;

    private:
        friend struct tcp_listener;
        friend tcp_connection tcp_connect(std::string_view host, std::uint16_t port, std::string* error);

        static constexpr std::intptr_t k_invalid = -1;
        explicit tcp_connection(std::intptr_t socket) noexcept : m_socket{socket} {}

        std::intptr_t m_socket{k_invalid};
    };

    /** @brief A listening TCP socket; move-only, closed on destruction. */
    struct tcp_listener
    {
        tcp_listener() noexcept = default;
        ~tcp_listener();

        tcp_listener(const tcp_listener&) = delete;
        tcp_listener& operator=(const tcp_listener&) = delete;
        tcp_listener(tcp_listener&& other) noexcept;
        tcp_listener& operator=(tcp_listener&& other) noexcept;

        /**
         * @brief Listens on @p port (0 picks a free one, see @ref port) of
         *        the loopback interface only, so nothing off the machine can
         *        connect, or with @p every_interface of every interface, for
         *        a server other machines reach (the derived data cache's);
         *        false, with @p error set, when it cannot.
         */
        bool listen(std::uint16_t port, std::string* error = nullptr, bool every_interface = false);

        /** @brief Whether it is listening. */
        bool is_listening() const noexcept
        {
            return m_socket != k_invalid;
        }

        /** @brief The port it listens on; 0 when it is not listening. */
        std::uint16_t port() const noexcept
        {
            return m_port;
        }

        /**
         * @brief The next client, waiting at most @p timeout_ms milliseconds
         *        for one (0 does not wait); @c std::nullopt when none came.
         */
        std::optional<tcp_connection> accept(int timeout_ms);

        /** @brief Stops listening; a no-op when it is not. */
        void close() noexcept;

    private:
        static constexpr std::intptr_t k_invalid = -1;
        std::intptr_t m_socket{k_invalid};
        std::uint16_t m_port{0};
    };

    /**
     * @brief Connects to @p host (a numeric IPv4 address, such as
     *        @c "127.0.0.1", or a name that resolves to one) on @p port; a
     *        closed connection, with @p error set, when it cannot.
     */
    tcp_connection tcp_connect(std::string_view host, std::uint16_t port, std::string* error = nullptr);
} // namespace core::os
