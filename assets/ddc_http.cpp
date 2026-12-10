// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ddc"

#include <assets/ddc_http.hpp>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <system_error>
#include <utility>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
        // The most a request's or response's head may hold, and a stored entry.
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

        // A message's head and body as read so far.
        struct message
        {
            std::string head;
            std::string body;
        };

        // The value of the header @p name (lowercase) in @p head, or empty.
        std::string header_value(std::string_view head, std::string_view name)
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

        // Reads one message from @p connection: its head, then a body of its Content-Length (or, with @p to_close,
        // up to the peer closing). False when it did not arrive whole or is too large.
        bool read_message(core::os::tcp_connection& connection, int timeout_ms, bool to_close, message& out)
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
                    return false;
                }
                head_end = data.find("\r\n\r\n");
                if (head_end == std::string::npos && data.size() > k_max_head)
                {
                    return false;
                }
                if (head_end == std::string::npos && !connection.is_open())
                {
                    return false;
                }
            }
            out.head = data.substr(0, head_end);
            out.body = data.substr(head_end + 4);
            const std::string length_text = header_value(out.head, "content-length");
            std::uint64_t length = 0;
            const bool sized =
                !length_text.empty() &&
                std::from_chars(length_text.data(), length_text.data() + length_text.size(), length).ec == std::errc{};
            if (sized && length > k_max_body)
            {
                return false;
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
                    return false;
                }
                out.body.resize(static_cast<std::size_t>(length));
            }
            return true;
        }

        std::string as_text(std::span<const std::byte> bytes)
        {
            return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
        }

        std::vector<std::byte> as_bytes(std::string_view text)
        {
            std::vector<std::byte> out(text.size());
            std::memcpy(out.data(), text.data(), text.size());
            return out;
        }

        std::string response(int status, std::string_view reason, std::string_view body = {})
        {
            return "HTTP/1.1 " + std::to_string(status) + " " + std::string{reason} +
                   "\r\nContent-Length: " + std::to_string(body.size()) +
                   "\r\nConnection: close\r\nContent-Type: application/octet-stream\r\n\r\n" + std::string{body};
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

    http_ddc_remote::http_ddc_remote(http_url url, std::string token, int timeout_ms)
        : m_url{std::move(url)}, m_token{std::move(token)}, m_timeout_ms{timeout_ms}
    {
    }

    std::string http_ddc_remote::describe() const
    {
        return "http://" + m_url.host + ":" + std::to_string(m_url.port) + m_url.base;
    }

    std::optional<std::pair<int, std::string>>
    http_ddc_remote::request(std::string_view method, std::string_view key, std::span<const std::byte> body)
    {
        std::string error;
        core::os::tcp_connection connection = core::os::tcp_connect(m_url.host, m_url.port, &error);
        std::string text = std::string{method} + " " + m_url.base + "/" + std::string{key} +
                           " HTTP/1.1\r\nHost: " + m_url.host +
                           "\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
        if (!m_token.empty())
        {
            text += "Authorization: Bearer " + m_token + "\r\n";
        }
        text += "\r\n";
        text += as_text(body);
        message reply;
        if (!connection.is_open() || !connection.send(text) || !read_message(connection, m_timeout_ms, true, reply))
        {
            if (!m_warned)
            {
                LOG_WRN("derived data cache: the server %s could not be reached%s%s",
                        describe().c_str(),
                        error.empty() ? "" : ": ",
                        error.c_str());
                m_warned = true;
            }
            return std::nullopt;
        }
        // "HTTP/1.1 200 OK"
        const std::size_t space = reply.head.find(' ');
        int status = 0;
        if (space != std::string::npos)
        {
            std::from_chars(reply.head.data() + space + 1, reply.head.data() + reply.head.size(), status);
        }
        if (status == 401 && !m_warned)
        {
            LOG_WRN("derived data cache: the server %s refused the token", describe().c_str());
            m_warned = true;
        }
        return std::make_pair(status, std::move(reply.body));
    }

    std::optional<std::vector<std::byte>> http_ddc_remote::get(std::string_view key)
    {
        const std::optional<std::pair<int, std::string>> reply = request("GET", key, {});
        if (!reply.has_value() || reply->first != 200)
        {
            return std::nullopt;
        }
        return as_bytes(reply->second);
    }

    bool http_ddc_remote::put(std::string_view key, std::span<const std::byte> entry)
    {
        const std::optional<std::pair<int, std::string>> reply = request("PUT", key, entry);
        return reply.has_value() && reply->first >= 200 && reply->first < 300;
    }

    ddc_http_server::ddc_http_server(std::filesystem::path root, std::string token, std::uint64_t limit)
        : m_store{std::move(root), {}, limit}, m_token{std::move(token)}
    {
    }

    bool ddc_http_server::listen(std::uint16_t port, bool loopback, std::string* error)
    {
        return m_listener.listen(port, error, !loopback);
    }

    bool ddc_http_server::serve_one(int timeout_ms)
    {
        std::optional<core::os::tcp_connection> client = m_listener.accept(timeout_ms);
        if (!client.has_value())
        {
            return false;
        }
        ++m_served;
        message request;
        if (!read_message(*client, 10000, false, request))
        {
            client->send(response(400, "Bad Request"));
            return true;
        }
        // "PUT /base/<key> HTTP/1.1"
        const std::size_t first = request.head.find(' ');
        const std::size_t second = first == std::string::npos ? first : request.head.find(' ', first + 1);
        if (second == std::string::npos)
        {
            client->send(response(400, "Bad Request"));
            return true;
        }
        const std::string method = request.head.substr(0, first);
        const std::string target = request.head.substr(first + 1, second - first - 1);
        const std::string key = target.substr(target.rfind('/') + 1);
        if (!m_token.empty() && header_value(request.head, "authorization") != "Bearer " + m_token)
        {
            ++m_refused;
            client->send(response(401, "Unauthorized"));
            return true;
        }
        if (method == "GET")
        {
            const std::optional<std::vector<std::byte>> entry = m_store.get_entry(key);
            client->send(entry.has_value() ? response(200, "OK", as_text(*entry)) : response(404, "Not Found"));
        }
        else if (method == "PUT")
        {
            if (!m_store.put_entry(key, as_bytes(request.body)))
            {
                client->send(response(400, "Bad Request"));
                return true;
            }
            client->send(response(201, "Created"));
            if (++m_puts_since_trim >= trim_interval)
            {
                m_puts_since_trim = 0;
                m_store.trim();
            }
        }
        else
        {
            client->send(response(405, "Method Not Allowed"));
        }
        return true;
    }
} // namespace assets
