// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/string_table.hpp>

#include <cstdint>
#include <cstring>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        constexpr std::string_view k_magic = "ASTR";

        bool is_ascii_letter(char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        }

        bool is_ascii_digit(char c)
        {
            return c >= '0' && c <= '9';
        }

        char to_lower(char c)
        {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }

        // Adds every string under @p value to @p out, its key prefixed by @p prefix.
        bool flatten(const nlohmann::json& value,
                     const std::string& prefix,
                     std::map<std::string, std::string>& out,
                     std::string& error)
        {
            for (const auto& [key, entry] : value.items())
            {
                if (key.empty())
                {
                    error = "an empty key";
                    if (!prefix.empty())
                    {
                        error.append(" under '").append(prefix).append("'");
                    }
                    return false;
                }
                std::string full = prefix;
                if (!full.empty())
                {
                    full += '.';
                }
                full += key;
                if (entry.is_string())
                {
                    if (!out.emplace(full, entry.get<std::string>()).second)
                    {
                        error = "the key '" + full + "' is given twice";
                        return false;
                    }
                }
                else if (entry.is_object())
                {
                    if (!flatten(entry, full, out, error))
                    {
                        return false;
                    }
                }
                else
                {
                    error = "the value of '" + full + "' is neither text nor an object";
                    return false;
                }
            }
            return true;
        }

        void put_u32(std::vector<std::byte>& out, std::uint32_t value)
        {
            for (int shift = 0; shift < 32; shift += 8)
            {
                out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
            }
        }

        void put_string(std::vector<std::byte>& out, std::string_view text)
        {
            put_u32(out, static_cast<std::uint32_t>(text.size()));
            const auto* data = reinterpret_cast<const std::byte*>(text.data());
            out.insert(out.end(), data, data + text.size());
        }

        // Reads the cooked form from a cursor over its bytes.
        struct reader
        {
            std::span<const std::byte> bytes;
            std::size_t at{0};

            bool u32(std::uint32_t& value)
            {
                if (bytes.size() - at < 4)
                {
                    return false;
                }
                value = 0;
                for (int k = 0; k < 4; ++k)
                {
                    value |= static_cast<std::uint32_t>(bytes[at + static_cast<std::size_t>(k)]) << (8 * k);
                }
                at += 4;
                return true;
            }

            bool string(std::string& value)
            {
                std::uint32_t size = 0;
                if (!u32(size) || bytes.size() - at < size)
                {
                    return false;
                }
                value.assign(reinterpret_cast<const char*>(bytes.data() + at), size);
                at += size;
                return true;
            }
        };

        std::optional<string_table> read_cooked(std::span<const std::byte> bytes, std::string& error)
        {
            reader in{bytes, k_magic.size()};
            std::uint32_t version = 0;
            string_table table;
            std::uint32_t count = 0;
            if (!in.u32(version))
            {
                error = "a cooked string table cut short";
                return std::nullopt;
            }
            if (version != string_table_version)
            {
                error = "a cooked string table of version " + std::to_string(version) + ", not " +
                        std::to_string(string_table_version);
                return std::nullopt;
            }
            if (!in.string(table.locale) || !in.u32(count))
            {
                error = "a cooked string table cut short";
                return std::nullopt;
            }
            for (std::uint32_t entry = 0; entry < count; ++entry)
            {
                std::string key;
                std::string text;
                if (!in.string(key) || !in.string(text))
                {
                    error = "a cooked string table cut short";
                    return std::nullopt;
                }
                table.strings.emplace(std::move(key), std::move(text));
            }
            if (normalize_locale(table.locale) != table.locale)
            {
                error = "a cooked string table with the invalid locale '" + table.locale + "'";
                return std::nullopt;
            }
            return table;
        }
    } // namespace

    std::string normalize_locale(std::string_view locale)
    {
        std::string out;
        std::size_t subtag_length = 0;
        bool first_subtag = true;
        const auto subtag_ok = [&]() { return subtag_length >= (first_subtag ? 2u : 1u) && subtag_length <= 8; };
        for (const char c : locale)
        {
            if (c == '-' || c == '_')
            {
                if (!subtag_ok())
                {
                    return {};
                }
                out.push_back('-');
                subtag_length = 0;
                first_subtag = false;
                continue;
            }
            if (!is_ascii_letter(c) && !(is_ascii_digit(c) && !first_subtag))
            {
                return {};
            }
            out.push_back(to_lower(c));
            ++subtag_length;
        }
        return subtag_ok() ? out : std::string{};
    }

    std::string parent_locale(std::string_view locale)
    {
        const std::size_t dash = locale.rfind('-');
        return dash == std::string_view::npos ? std::string{} : std::string{locale.substr(0, dash)};
    }

    std::optional<string_table> parse_string_table(std::string_view text, std::string& error)
    {
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            error = "not a JSON object";
            return std::nullopt;
        }
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != string_table_format)
        {
            error = "its format is not \"" + std::string{string_table_format} + "\"";
            return std::nullopt;
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_unsigned() ||
            version->get<unsigned int>() > string_table_version || version->get<unsigned int>() == 0)
        {
            error = "its version is not " + std::to_string(string_table_version);
            return std::nullopt;
        }
        string_table table;
        const auto locale = document.find("locale");
        if (locale != document.end() && locale->is_string())
        {
            table.locale = normalize_locale(locale->get<std::string>());
        }
        if (table.locale.empty())
        {
            error = "it names no valid locale";
            return std::nullopt;
        }
        const auto strings = document.find("strings");
        if (strings == document.end() || !strings->is_object())
        {
            error = "its \"strings\" is not an object";
            return std::nullopt;
        }
        if (!flatten(*strings, {}, table.strings, error))
        {
            return std::nullopt;
        }
        return table;
    }

    std::vector<std::byte> write_cooked_string_table(const string_table& table)
    {
        std::vector<std::byte> out;
        const auto* magic = reinterpret_cast<const std::byte*>(k_magic.data());
        out.insert(out.end(), magic, magic + k_magic.size());
        put_u32(out, string_table_version);
        put_string(out, table.locale);
        put_u32(out, static_cast<std::uint32_t>(table.strings.size()));
        for (const auto& [key, text] : table.strings)
        {
            put_string(out, key);
            put_string(out, text);
        }
        return out;
    }

    std::optional<string_table> read_string_table(std::span<const std::byte> bytes, std::string& error)
    {
        if (bytes.size() >= k_magic.size() && std::memcmp(bytes.data(), k_magic.data(), k_magic.size()) == 0)
        {
            return read_cooked(bytes, error);
        }
        return parse_string_table(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, error);
    }
} // namespace assets
