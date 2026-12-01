// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/scripting/debug_protocol.hpp>

#include <cctype>
#include <cstddef>
#include <string>

namespace
{
    constexpr std::string_view k_header_end = "\r\n\r\n";
    constexpr std::string_view k_length_field = "content-length:";

    // The value of the Content-Length field among @p headers, matched without regard to case; -1 when it has none.
    long long content_length(std::string_view headers)
    {
        std::size_t start = 0;
        while (start < headers.size())
        {
            std::size_t end = headers.find("\r\n", start);
            if (end == std::string_view::npos)
            {
                end = headers.size();
            }
            const std::string_view line = headers.substr(start, end - start);
            start = end + 2;
            if (line.size() < k_length_field.size())
            {
                continue;
            }
            bool matches = true;
            for (std::size_t index = 0; index < k_length_field.size(); ++index)
            {
                if (std::tolower(static_cast<unsigned char>(line[index])) != k_length_field[index])
                {
                    matches = false;
                    break;
                }
            }
            if (!matches)
            {
                continue;
            }
            long long value = 0;
            bool digits = false;
            for (std::size_t index = k_length_field.size(); index < line.size(); ++index)
            {
                const char c = line[index];
                if (c == ' ' || c == '\t')
                {
                    continue;
                }
                if (c < '0' || c > '9' || value > 1'000'000'000)
                {
                    return -1;
                }
                value = value * 10 + (c - '0');
                digits = true;
            }
            return digits ? value : -1;
        }
        return -1;
    }
} // namespace

std::string runtime::scripting::dap::frame(const nlohmann::json& message)
{
    const std::string body = message.dump();
    return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

void runtime::scripting::dap::message_reader::feed(std::string_view bytes)
{
    m_buffer.append(bytes);
}

std::optional<nlohmann::json> runtime::scripting::dap::message_reader::next(std::string* error)
{
    for (;;)
    {
        const std::size_t header_end = m_buffer.find(k_header_end);
        if (header_end == std::string::npos)
        {
            return std::nullopt;
        }
        const long long length = content_length(std::string_view{m_buffer}.substr(0, header_end));
        const std::size_t body_start = header_end + k_header_end.size();
        if (length < 0)
        {
            if (error != nullptr)
            {
                *error = "a message header has no Content-Length";
            }
            m_buffer.erase(0, body_start);
            continue;
        }
        if (m_buffer.size() - body_start < static_cast<std::size_t>(length))
        {
            return std::nullopt;
        }
        nlohmann::json message =
            nlohmann::json::parse(m_buffer.begin() + static_cast<std::ptrdiff_t>(body_start),
                                  m_buffer.begin() + static_cast<std::ptrdiff_t>(body_start + length),
                                  nullptr,
                                  false);
        m_buffer.erase(0, body_start + static_cast<std::size_t>(length));
        if (message.is_discarded() || !message.is_object())
        {
            if (error != nullptr)
            {
                *error = "a message is not a JSON object";
            }
            continue;
        }
        return message;
    }
}
