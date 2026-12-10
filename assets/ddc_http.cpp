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
    } // namespace

    http_ddc_remote::http_ddc_remote(http_url url, std::string token, int timeout_ms)
        : m_url{std::move(url)}, m_token{std::move(token)}, m_timeout_ms{timeout_ms}
    {
    }

    std::string http_ddc_remote::describe() const
    {
        return describe_http_url(m_url);
    }

    std::optional<std::pair<int, std::string>>
    http_ddc_remote::request(std::string_view method, std::string_view key, std::span<const std::byte> body)
    {
        std::string error;
        std::optional<http_reply> reply =
            http_request(m_url, method, "/" + std::string{key}, as_text(body), m_token, m_timeout_ms, &error);
        if (!reply.has_value())
        {
            if (!m_warned.exchange(true))
            {
                LOG_WRN("derived data cache: the server %s could not be reached%s%s",
                        describe().c_str(),
                        error.empty() ? "" : ": ",
                        error.c_str());
            }
            return std::nullopt;
        }
        if (reply->status == 401 && !m_warned.exchange(true))
        {
            LOG_WRN("derived data cache: the server %s refused the token", describe().c_str());
        }
        return std::make_pair(reply->status, std::move(reply->body));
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
        const std::optional<http_message> request = read_http_message(*client, 10000, false);
        const std::optional<http_request_line> line =
            request.has_value() ? parse_http_request_line(request->head) : std::nullopt;
        if (!line.has_value())
        {
            client->send(http_response(400, "Bad Request"));
            return true;
        }
        const std::string& method = line->method;
        const std::string key = line->target.substr(line->target.rfind('/') + 1);
        if (!m_token.empty() && http_header_value(request->head, "authorization") != "Bearer " + m_token)
        {
            ++m_refused;
            client->send(http_response(401, "Unauthorized"));
            return true;
        }
        if (method == "GET")
        {
            const std::optional<std::vector<std::byte>> entry = m_store.get_entry(key);
            client->send(entry.has_value() ? http_response(200, "OK", as_text(*entry))
                                           : http_response(404, "Not Found"));
        }
        else if (method == "PUT")
        {
            if (!m_store.put_entry(key, as_bytes(request->body)))
            {
                client->send(http_response(400, "Bad Request"));
                return true;
            }
            client->send(http_response(201, "Created"));
            if (++m_puts_since_trim >= trim_interval)
            {
                m_puts_since_trim = 0;
                m_store.trim();
            }
        }
        else
        {
            client->send(http_response(405, "Method Not Allowed"));
        }
        return true;
    }
} // namespace assets
