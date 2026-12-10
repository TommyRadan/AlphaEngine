// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ddc_http.hpp
 * @brief The derived data cache over HTTP: a client a cache reaches a
 *        team's server through (@ref http_ddc_remote) and the server itself
 *        (@ref ddc_http_server), which @c alpha_ddc_server runs.
 *
 * Built into the build tools alone (@c alpha_cook, @c alpha_ddc_server),
 * never into the engine. The protocol is plain HTTP/1.1, one request per
 * connection:
 * - @c GET @c <base>/<key> answers @c 200 with the entry file
 *   (assets/derived_data_cache.hpp) or @c 404;
 * - @c PUT @c <base>/<key> with an entry file as its body answers @c 201,
 *   or @c 400 when the body is not a whole entry;
 * - with a token set on the server, a request without
 *   @c "Authorization: Bearer <token>" answers @c 401.
 *
 * There is no TLS: the token and the entries cross the network in the
 * clear, so a server belongs on a network the team trusts. Entries carry
 * their own digest, so a client never takes a corrupt one.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/derived_data_cache.hpp>
#include <core/os/tcp_socket.hpp>

namespace assets
{
    /** @brief The parts of an @c http:// URL: host, port (80 by default) and base path (no trailing slash). */
    struct http_url
    {
        std::string host;
        std::uint16_t port{80};
        std::string base;
    };

    /** @brief @p url split into its parts, or @c std::nullopt when it is no @c http:// URL. */
    std::optional<http_url> parse_http_url(std::string_view url);

    /** @brief A shared store on a derived data cache server (see the file comment). */
    class http_ddc_remote final : public derived_data_remote
    {
    public:
        /**
         * @brief The server at @p url, sent @p token as a bearer token when
         *        it is not empty, each wait for it bounded by @p timeout_ms.
         */
        http_ddc_remote(http_url url, std::string token, int timeout_ms = 10000);

        std::optional<std::vector<std::byte>> get(std::string_view key) override;
        bool put(std::string_view key, std::span<const std::byte> entry) override;
        std::string describe() const override;

    private:
        // The status and body of one request, or nullopt when the server could not be reached.
        std::optional<std::pair<int, std::string>>
        request(std::string_view method, std::string_view key, std::span<const std::byte> body);

        http_url m_url;
        std::string m_token;
        int m_timeout_ms;
        // A failure is logged once, not once per asset, whichever of the cook's threads meets it first.
        std::atomic<bool> m_warned{false};
    };

    /** @brief A derived data cache server over a directory (see the file comment). */
    class ddc_http_server
    {
    public:
        /**
         * @brief Serves the store @p root, kept under @p limit bytes, to
         *        requests carrying @p token (any request when it is empty).
         */
        ddc_http_server(std::filesystem::path root, std::string token, std::uint64_t limit);

        /**
         * @brief Listens on @p port (0 for a free one) of every interface, or
         *        of the loopback one alone with @p loopback; false, with
         *        @p error set, when it cannot.
         */
        bool listen(std::uint16_t port, bool loopback, std::string* error = nullptr);

        /** @brief The port it listens on. */
        std::uint16_t port() const noexcept
        {
            return m_listener.port();
        }

        /**
         * @brief Waits at most @p timeout_ms for a client and answers its
         *        request; false when none came. Trims the store after every
         *        @c trim_interval stores.
         */
        bool serve_one(int timeout_ms);

        /** @brief Stores between two trims of the store. */
        static constexpr std::size_t trim_interval = 64;

        /** @brief Requests answered, and of them refused for their token. */
        std::size_t served() const noexcept
        {
            return m_served;
        }

        /** @brief Requests refused for want of the token. */
        std::size_t refused() const noexcept
        {
            return m_refused;
        }

    private:
        derived_data_cache m_store;
        std::string m_token;
        core::os::tcp_listener m_listener;
        std::size_t m_puts_since_trim{0};
        std::size_t m_served{0};
        std::size_t m_refused{0};
    };
} // namespace assets
