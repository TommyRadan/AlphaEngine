// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file string_table.hpp
 * @brief A string table: the text of one locale by key, read from its
 *        source form (@c .strings.json) or its cooked form.
 *
 * A string table is a JSON file whose name ends in @c .strings.json, which
 * the asset database lists under the @c strings importer:
 * @code{.json}
 * {
 *     "format": "alphaengine.strings",
 *     "version": 1,
 *     "locale": "de",
 *     "strings": {
 *         "menu": { "start": "Spiel starten", "quit": "Beenden" },
 *         "greeting": "Hallo, Welt!"
 *     }
 * }
 * @endcode
 * @c locale is a language tag (@c "en", @c "pt-BR"), compared as
 * @ref normalize_locale writes it; @c strings maps each key to its text,
 * UTF-8, and a nested object prefixes its keys with its own and a dot, so
 * the example holds @c menu.start, @c menu.quit and @c greeting. A game
 * may split a locale's text over several tables; the localisation service
 * (runtime/localization.hpp) merges them.
 *
 * The cook (assets/cook.hpp) writes each table in its cooked form, a
 * little-endian binary file: the magic @c "ASTR", the version (1, a
 * @c uint32), the locale and then the entry count (@c uint32) and every
 * entry in key order, each string a @c uint32 byte length followed by its
 * bytes, a key before its text. @ref read_string_table reads either form.
 */

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief The @c format a string table's source names. */
    inline constexpr std::string_view string_table_format = "alphaengine.strings";

    /** @brief The version of the source and the cooked form this engine reads and writes. */
    inline constexpr unsigned int string_table_version = 1;

    /** @brief One locale's text by key. */
    struct string_table
    {
        /** @brief The locale, as @ref normalize_locale writes it. */
        std::string locale;
        /** @brief Every key's text, in key order. */
        std::map<std::string, std::string> strings;
    };

    /**
     * @brief @p locale as the engine compares locales: lowercase, with
     *        @c '-' between its subtags (@c "pt_BR" is @c "pt-br"); an empty
     *        string when @p locale is not a language tag (subtags of 1 to 8
     *        ASCII letters or digits, the first of 2 to 8 letters).
     */
    ALPHA_API std::string normalize_locale(std::string_view locale);

    /**
     * @brief The locale @p locale falls back to before a game's default
     *        locale: @p locale without its last subtag (@c "pt-br" falls
     *        back to @c "pt"), or an empty string for a bare language.
     */
    ALPHA_API std::string parent_locale(std::string_view locale);

    /**
     * @brief Reads a table's source, the JSON text @p text (see the file
     *        comment); @c std::nullopt, with the reason in @p error, when it
     *        is not JSON, names another format or a newer version, has no
     *        valid locale, or holds a value other than text or an object of
     *        them, or an empty key.
     */
    ALPHA_API std::optional<string_table> parse_string_table(std::string_view text, std::string& error);

    /** @brief @p table in its cooked form (see the file comment). */
    ALPHA_API std::vector<std::byte> write_cooked_string_table(const string_table& table);

    /**
     * @brief Reads a table from @p bytes, in its cooked form when they start
     *        with its magic and as its source otherwise; @c std::nullopt,
     *        with the reason in @p error, when they are neither.
     */
    ALPHA_API std::optional<string_table> read_string_table(std::span<const std::byte> bytes, std::string& error);
} // namespace assets
