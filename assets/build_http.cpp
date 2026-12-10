// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/build_http.hpp>

#include <algorithm>
#include <charconv>
#include <system_error>
#include <utility>

namespace assets
{
    namespace
    {
        // The most a request's or response's head may hold, and a body.
        constexpr std::size_t k_max_head = 16 * 1024;
        constexpr std::uint64_t k_max_body = 1ull << 30;

        std::string lowercase(std::string_view text)
        {
            std::string out{text};
            std::transform(out.begin(),
                           out.end(),
                           out.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
            return out;
        }
    } // namespace

    std::optional<http_url> parse_http_url(std::string_view url)
    {
        constexpr std::string_view scheme = "http://";
        if (!url.starts_with(scheme))
        {
            return std::nullopt;
        }
        url.remove_prefix(scheme.size());
        const std::size_t slash = url.find('/');
        std::string_view authority = url.substr(0, slash);
        http_url out;
        out.base = slash == std::string_view::npos ? std::string{} : std::string{url.substr(slash)};
        while (!out.base.empty() && out.base.back() == '/')
        {
            out.base.pop_back();
        }
        const std::size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos)
        {
            unsigned port = 0;
            const std::string_view digits = authority.substr(colon + 1);
            if (std::from_chars(digits.data(), digits.data() + digits.size(), port).ec != std::errc{} || port == 0 ||
                port > 65535)
            {
                return std::nullopt;
            }
            out.port = static_cast<std::uint16_t>(port);
            authority = authority.substr(0, colon);
        }
        if (authority.empty())
        {
            return std::nullopt;
        }
        out.host = std::string{authority};
        return out;
    }

    std::string describe_http_url(const http_url& url)
    {
        return "http://" + url.host + ":" + std::to_string(url.port) + url.base;
    }

    std::string http_header_value(std::string_view head, std::string_view name)
    {
        std::size_t at = head.find("\r\n");
        while (at != std::string_view::npos && at + 2 < head.size())
        {
            const std::size_t start = at + 2;
            const std::size_t end = head.find("\r\n", start);
            const std::string_view line = head.substr(start, end == std::string_view::npos ? end : end - start);
            const std::size_t colon = line.find(':');
            if (colon != std::string_view::npos && lowercase(line.substr(0, colon)) == name)
            {
                std::string_view value = line.substr(colon + 1);
                while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
                {
                    value.remove_prefix(1);
                }
                return std::string{value};
            }
            at = end;
        }
        return {};
    }

    std::optional<http_message> read_http_message(core::os::tcp_connection& connection, int timeout_ms, bool to_close)
    {
        std::string data;
        std::size_t head_end = std::string::npos;
        while (head_end == std::string::npos)
        {
            const std::size_t before = data.size();
            const bool open = connection.receive(data, timeout_ms);
            // Nothing within the timeout: the peer stalled.
            if ((!open || data.size() == before) && data.find("\r\n\r\n") == std::string::npos)
            {
                return std::nullopt;
            }
            head_end = data.find("\r\n\r\n");
            if (head_end == std::string::npos && data.size() > k_max_head)
            {
                return std::nullopt;
            }
            if (head_end == std::string::npos && !connection.is_open())
            {
                return std::nullopt;
            }
        }
        http_message out;
        out.head = data.substr(0, head_end);
        out.body = data.substr(head_end + 4);
        const std::string length_text = http_header_value(out.head, "content-length");
        std::uint64_t length = 0;
        const bool sized =
            !length_text.empty() &&
            std::from_chars(length_text.data(), length_text.data() + length_text.size(), length).ec == std::errc{};
        if (sized && length > k_max_body)
        {
            return std::nullopt;
        }
        while ((sized && out.body.size() < length) || (!sized && to_close && connection.is_open()))
        {
            const std::size_t before = out.body.size();
            if (!connection.receive(out.body, timeout_ms) || out.body.size() == before)
            {
                break;
            }
        }
        if (sized)
        {
            if (out.body.size() < length)
            {
                return std::nullopt;
            }
            out.body.resize(static_cast<std::size_t>(length));
        }
        return out;
    }

    std::string http_response(int status, std::string_view reason, std::string_view body, std::string_view content_type)
    {
        return "HTTP/1.1 " + std::to_string(status) + " " + std::string{reason} +
               "\r\nContent-Length: " + std::to_string(body.size()) +
               "\r\nConnection: close\r\nContent-Type: " + std::string{content_type} + "\r\n\r\n" + std::string{body};
    }

    std::optional<http_request_line> parse_http_request_line(std::string_view head)
    {
        // "PUT /base/<key> HTTP/1.1"
        const std::size_t first = head.find(' ');
        const std::size_t second = first == std::string_view::npos ? first : head.find(' ', first + 1);
        if (second == std::string_view::npos)
        {
            return std::nullopt;
        }
        return http_request_line{std::string{head.substr(0, first)},
                                 std::string{head.substr(first + 1, second - first - 1)}};
    }

    std::optional<http_reply> http_request(const http_url& url,
                                           std::string_view method,
                                           std::string_view target,
                                           std::string_view body,
                                           std::string_view token,
                                           int timeout_ms,
                                           std::string* error)
    {
        std::string connect_error;
        core::os::tcp_connection connection = core::os::tcp_connect(url.host, url.port, &connect_error);
        std::string text = std::string{method} + " " + url.base + std::string{target} +
                           " HTTP/1.1\r\nHost: " + url.host +
                           "\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
        if (!token.empty())
        {
            text += "Authorization: Bearer " + std::string{token} + "\r\n";
        }
        text += "\r\n";
        text += body;
        if (!connection.is_open() || !connection.send(text))
        {
            if (error != nullptr)
            {
                *error = connect_error.empty() ? std::string{"the request could not be sent"} : connect_error;
            }
            return std::nullopt;
        }
        std::optional<http_message> reply = read_http_message(connection, timeout_ms, true);
        if (!reply.has_value())
        {
            if (error != nullptr)
            {
                *error = "no whole answer";
            }
            return std::nullopt;
        }
        // "HTTP/1.1 200 OK"
        const std::size_t space = reply->head.find(' ');
        int status = 0;
        if (space != std::string::npos)
        {
            std::from_chars(reply->head.data() + space + 1, reply->head.data() + reply->head.size(), status);
        }
        return http_reply{status, std::move(reply->body)};
    }
} // namespace assets
