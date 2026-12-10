// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file build_http.hpp
 * @brief The plain HTTP/1.1 the build tools talk to their servers with: the
 *        derived data cache's (assets/ddc_http.hpp) and the build
 *        coordinator's (assets/build_coordinator.hpp).
 *
 * Built into the build tools alone, never into the engine. One request per
 * connection, each message sized by its @c Content-Length, a bearer token
 * in the @c Authorization header where the server asks for one, and no
 * TLS: a server belongs on a network the team trusts.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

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

    /** @brief @p url written back as text: @c http://<host>:<port><base>. */
    std::string describe_http_url(const http_url& url);

    /** @brief A message's head (its first line and headers) and body. */
    struct http_message
    {
        std::string head;
        std::string body;
    };

    /**
     * @brief Reads one message from @p connection: its head, then a body of
     *        its @c Content-Length (or, with @p to_close, up to the peer
     *        closing), each wait bounded by @p timeout_ms. @c std::nullopt
     *        when it did not arrive whole or is too large.
     */
    std::optional<http_message> read_http_message(core::os::tcp_connection& connection, int timeout_ms, bool to_close);

    /** @brief The value of the header @p name (lowercase) in @p head, or empty. */
    std::string http_header_value(std::string_view head, std::string_view name);

    /** @brief A response of @p status with @p body, closing the connection after it. */
    std::string http_response(int status,
                              std::string_view reason,
                              std::string_view body = {},
                              std::string_view content_type = "application/octet-stream");

    /** @brief A request a server read: its method, its target (the path) and its message. */
    struct http_request_line
    {
        std::string method;
        std::string target;
    };

    /** @brief The method and target of the request whose head is @p head, or @c std::nullopt. */
    std::optional<http_request_line> parse_http_request_line(std::string_view head);

    /** @brief A server's answer to @ref http_request. */
    struct http_reply
    {
        int status{0};
        std::string body;
    };

    /**
     * @brief Sends @p method @p target (appended to @p url's base) with
     *        @p body to the server at @p url, with @p token as a bearer token
     *        when it is not empty, and reads its answer, each wait bounded
     *        by @p timeout_ms. @c std::nullopt, with @p error set, when the
     *        server could not be reached or did not answer whole.
     */
    std::optional<http_reply> http_request(const http_url& url,
                                           std::string_view method,
                                           std::string_view target,
                                           std::string_view body,
                                           std::string_view token,
                                           int timeout_ms,
                                           std::string* error = nullptr);
} // namespace assets
